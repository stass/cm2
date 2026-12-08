# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The console driver: talks to a guest's serial console through the run
# directory's console socket, which QEMU serves as a plain byte stream.
#
# Everything the guest prints is untrusted. The driver only matches it
# against patterns; it never executes it or uses it as a path, and shows it
# in a diagnostic only with every byte outside printable ASCII escaped.
#
# Reading. Every byte read goes to the transcript, up to a limit (64 MiB by
# default, far more than any scenario prints). The read that crosses the
# limit logs what fits, then one line saying the limit was reached; nothing
# more is logged, the console goes on working so the caller can still halt
# the guest, and transcript_full? stays true so the scenario fails
# (Console.open's block form raises TranscriptFull when its block ends).
#
# Matching. Before matching, the driver removes ANSI escape sequences
# (SunOS's vt100 setup sends them, research survey section 12) and carriage
# returns. The cleaned text not yet consumed is the match window; only its
# last 1 MiB is kept. expect waits until a pattern matches the window,
# returns the text before the match and the match, and consumes both. Every
# expectation has a host-time timeout, which also bounds each regular
# expression match, so a pattern that backtracks badly on hostile output
# cannot stall the driver.
#
# Typing. Every send, of a line or of keys, first discards all output,
# the window and whatever is still queued on the socket (logging it), so
# nothing the guest printed before a send can match after it: an echo
# matches only what the guest prints after the line is typed, and
# run_command knows its output starts after the echo. It sends the line in chunks of CHUNK_BYTES
# and waits for the guest to echo each chunk before sending the next, so
# the guest's input buffers never overflow, then sends the terminator. The
# terminal's state sets the longest line and the terminator: the firmware
# cuts lines at about 80 characters and SunOS's tty takes 256 (research
# survey section 10), and the terminator is a carriage return except in
# SunOS after suninstall has exited, when the tty no longer maps it to a
# line feed (research-methods section 6.1). send_keys sends keys alone,
# with no wait for an echo, for a form that takes single keys; settle
# waits until the guest has stopped printing and discards its output, so
# that keys sent next reach a form that has finished drawing.
#
# Shell commands. run_command sends a command followed by
# `; echo @@cm2:""N:$?`, where N counts the console's commands. The shell
# prints "@@cm2:N:STATUS" when the command ends; the echoed command line
# holds `@@cm2:""N:` instead, so it cannot match (research survey section
# 12). Root's login shell is csh, so a session's first command is
# exec_shell, which replaces it with /bin/sh (research-methods section 6.4).
#
# A command is typed only at a prompt the console has seen. The tty
# echoes what is typed at once, but the shell prints its prompt only when
# it is ready for the next line, which on a loaded host can be well after
# the line before has ended; a line typed in between has the prompt
# printed into the middle of its echo, which then never matches. So the
# console remembers whether it has seen the shell's prompt and sent
# nothing since: seeing the prompt sets that, and the send that every
# byte goes through clears it, together with the output received before
# it, so a prompt seen before a send never counts after it. run_command
# refuses to type a command without it. run_command and exec_shell end
# by waiting for the prompt that follows, so a sequence of them never
# types early; a caller that types a line itself calls wait_for_prompt
# before its next run_command.

require "socket"
require_relative "shown"

module Cm2fe
  class Console
    # Every failure of the console: a timeout, a closed console, a
    # transcript that cannot be written, a line that cannot be typed.
    class Error < StandardError
    end

    # No match within an expectation's timeout.
    class Timeout < Error
    end

    # The guest's side of the console has closed.
    class Closed < Error
    end

    # The guest printed more than the transcript limit during the session.
    class TranscriptFull < Error
    end

    # A state of the guest's terminal: the longest line it takes and the
    # byte that ends a line.
    Terminal = Data.define(:name, :max_line_bytes, :terminator)
    FIRMWARE = Terminal.new("the firmware", 79, "\r")
    SUNOS_INSTALL = Terminal.new("SunOS before suninstall exits", 200, "\r")
    SUNOS = Terminal.new("SunOS", 200, "\n")

    # What expect found: the window's text before the match, and the match.
    Match = Data.define(:before, :match_data)

    # What run_command returns: the command's output (without the newline
    # that ends the echoed command line) and its exit status.
    CommandResult = Data.define(:output, :status)

    MIB = 1 << 20
    TRANSCRIPT_LIMIT = 64 * MIB
    WINDOW_LIMIT = MIB
    # Bytes typed before waiting for their echo: cm2's choice, not a
    # measured limit, small enough for any input buffer the firmware or a
    # tty has.
    CHUNK_BYTES = 16
    READ_BYTES = 65_536
    SHOWN_BYTES = 2000 # bytes of the window shown when a timeout is reported

    # ANSI escape sequences: a control sequence (ESC [ parameters,
    # intermediates, final byte), a character-set choice (ESC ( or ESC )
    # and one byte), or ESC and one byte. The lengths are bounded so that
    # a partial sequence held back between reads stays short.
    ESCAPE_SEQUENCE = /\e(?:\[[0-?]{0,32}[ -\/]{0,8}[@-~]|[()][ -~]|[0-~])/
    # The start of an escape sequence at the end of the bytes read so far,
    # held back until the next read completes it.
    PARTIAL_ESCAPE = /\e(?:\[[0-?]{0,32}[ -\/]{0,8}|[()])?\z/

    # A line or key that can be typed: printable ASCII.
    TYPABLE = /\A[ -~]*\z/

    # The Bourne shell's prompt for root, "# ", at the start of a line:
    # at the start of the window, as just after the marker line
    # run_command consumes, or after a line feed. After a line the
    # console typed, the shell's first such text is its prompt, which a
    # console message may follow in the same read; a caller that waits
    # with nothing typed, as at the end of a boot, needs the prompt to be
    # the last thing printed (PROMPT_LAST), so that boot output cannot
    # stand in for it.
    PROMPT_AFTER_LINE = /(?:\A|\n)# /
    PROMPT_LAST = /(?:\A|\n)# \z/

    attr_accessor :terminal

    # Connect to the console socket at socket_path. With a block, yield the
    # console, close it when the block ends, and raise TranscriptFull if
    # the guest printed past the transcript's limit; the block's value is
    # returned. Without one, return the console.
    def self.open(socket_path, transcript:, terminal:, **limits)
      begin
        socket = UNIXSocket.new(socket_path)
      rescue SystemCallError => e
        raise Error, "#{socket_path}: #{SystemCallError.new(nil, e.errno).message}"
      rescue ArgumentError => e # a path too long for a socket address
        raise Error, "#{socket_path}: #{e.message}"
      end
      console = new(socket, transcript:, terminal:, **limits)
      return console unless block_given?

      result = begin
        yield console
      ensure
        console.close
      end
      console.check_transcript
      result
    end

    # A console on io, a connected stream to the guest's console, logging
    # to transcript, an IO open for writing. The console owns io and closes
    # it in close; the transcript stays the caller's, who opened it and
    # closes it.
    def initialize(io, transcript:, terminal:,
                   transcript_limit: TRANSCRIPT_LIMIT, window_limit: WINDOW_LIMIT)
      @io = io
      @transcript = transcript
      @transcript_limit = transcript_limit
      @transcript_bytes = 0
      @transcript_full = false
      @window_limit = window_limit
      @window = String.new(encoding: Encoding::BINARY)
      @held_back = String.new(encoding: Encoding::BINARY)
      @terminal = terminal
      @command_count = 0
      @at_prompt = false
    end

    def close
      @io.close unless @io.closed?
    end

    def transcript_full?
      @transcript_full
    end

    # Raise TranscriptFull if the guest printed past the transcript limit.
    def check_transcript
      return unless @transcript_full

      raise TranscriptFull, "the console printed more than the transcript " \
                            "limit of #{@transcript_limit} bytes"
    end

    # Wait until pattern, an ASCII Regexp, matches the window, and
    # return the Match, consuming the window through the match. Raises
    # Timeout after timeout seconds of host time, Closed at end of file.
    def expect(pattern, timeout:)
      # A pattern fixed to a text encoding, as one holding a non-ASCII
      # character is, cannot be matched against raw console bytes.
      if pattern.fixed_encoding? && pattern.encoding != Encoding::BINARY
        raise ArgumentError, "pattern #{pattern.inspect} is not ASCII"
      end

      deadline = now + timeout
      loop do
        remaining = deadline - now
        if remaining <= 0
          raise Timeout, "no match for #{pattern.inspect} within " \
                         "#{format('%.1f', timeout)} s; the console's last " \
                         "output: #{Cm2fe.shown(window_tail)}"
        end
        found = consume_match(pattern, remaining)
        return found if found

        # The match itself took time; past the deadline, the check above
        # reports the timeout on the next turn.
        remaining = deadline - now
        receive(remaining) if remaining.positive?
      end
    end

    # Type line at the terminal: each chunk, then its echo, then the
    # terminator. Each send discards all output first (send_bytes), so
    # whatever the guest printed before is gone. Raises Error for a line that is too long or not printable
    # ASCII, before anything is sent.
    def type_line(line, timeout:)
      check_typable(line)
      if line.bytesize > @terminal.max_line_bytes
        raise Error, "a line of #{line.bytesize} bytes; #{@terminal.name} " \
                     "takes at most #{@terminal.max_line_bytes}"
      end

      deadline = now + timeout
      (0...line.bytesize).step(CHUNK_BYTES) do |chunk_offset|
        chunk = line.b.byteslice(chunk_offset, CHUNK_BYTES)
        send_bytes(chunk, deadline)
        expect(Regexp.new(Regexp.escape(chunk)), timeout: deadline - now)
      end
      send_bytes(@terminal.terminator, deadline)
    end

    # Send keys, printable ASCII, with no terminator and no wait for an
    # echo, as a menu that takes single keys expects. Discards all output
    # first, as every send does.
    def send_keys(keys, timeout:)
      check_typable(keys)
      send_bytes(keys.b, now + timeout)
    end

    # Wait until the guest has printed nothing for quiet_s seconds, then
    # discard all output, logged, as type_line does. A prompt is often
    # matched before the rest of its screen is drawn, and a form drawn
    # with curses may drop keys typed while it draws; after settle, keys
    # reach a guest that waits for them, and the next expect sees only
    # what the guest prints after them. A guest that is not quiet for
    # quiet_s before timeout seconds have passed is a Timeout.
    def settle(quiet_s, timeout:)
      deadline = now + timeout
      loop do
        if deadline - now < quiet_s
          raise Timeout, "the console was not quiet for #{quiet_s} s " \
                         "within #{format('%.1f', timeout)} s"
        end
        break unless @io.wait_readable(quiet_s)

        bytes = @io.read_nonblock(READ_BYTES, exception: false)
        next if bytes == :wait_readable
        raise Closed, "the console closed" if bytes.nil?

        log(bytes)
      end
      discard_output(now + quiet_s)
    rescue Errno::ECONNRESET
      raise Closed, "the console closed"
    end

    # Wait for the Bourne shell's prompt, as expect does, and remember
    # that it has been seen, so that run_command may type. The prompt
    # must be the last thing the guest has printed (PROMPT_LAST).
    def wait_for_prompt(timeout:)
      await_prompt(PROMPT_LAST, timeout)
    end

    # Run command in the guest's Bourne shell, at the prompt the console
    # has seen, and return its output and exit status as a CommandResult
    # once the shell's next prompt has come. Raises Error, before anything
    # is typed, when the console has not seen the prompt or has sent
    # anything since.
    def run_command(command, timeout:)
      unless @at_prompt
        raise Error, "a command typed before the console saw the shell's " \
                     "prompt for it"
      end

      deadline = now + timeout
      @command_count += 1
      number = @command_count
      type_line("#{command}; echo @@cm2:\"\"#{number}:$?", timeout:)
      found = expect(/@@cm2:#{number}:(\d{1,3})\n/, timeout: deadline - now)
      await_prompt(PROMPT_AFTER_LINE, deadline - now)
      CommandResult.new(output: found.before.delete_prefix("\n"),
                        status: Integer(found.match_data[1], 10))
    end

    # Replace root's login shell, csh, with /bin/sh, typed at the csh
    # prompt the caller has waited for, and wait until the Bourne shell
    # has printed its prompt and run a command.
    def exec_shell(timeout:)
      deadline = now + timeout
      type_line("exec /bin/sh", timeout:)
      await_prompt(PROMPT_AFTER_LINE, deadline - now)
      result = run_command(":", timeout: deadline - now)
      return if result.status.zero?

      raise Error, "the shell's first command exited with #{result.status}"
    end

    private

    # Wait for the shell's prompt, matched by pattern, and remember that
    # it has been seen.
    def await_prompt(pattern, timeout)
      expect(pattern, timeout:)
      @at_prompt = true
    end

    def now
      Process.clock_gettime(Process::CLOCK_MONOTONIC)
    end

    def check_typable(text)
      return if text.b.match?(TYPABLE)

      raise Error, "#{Cm2fe.shown(text)} is not printable ASCII"
    end

    # The last SHOWN_BYTES of the window, for a diagnostic.
    def window_tail
      @window.byteslice([@window.bytesize - SHOWN_BYTES, 0].max..)
    end

    # The first match of pattern in the window, consumed with the text
    # before it, or nil. The match may take at most timeout seconds:
    # backtracking over output the guest controls could otherwise run for
    # any time at all.
    def consume_match(pattern, timeout)
      bounded = Regexp.new(pattern, timeout:)
      match_data =
        begin
          bounded.match(@window)
        rescue Regexp::TimeoutError
          raise Timeout, "matching #{pattern.inspect} took longer than " \
                         "the time allowed"
        end
      return nil unless match_data

      before = @window.byteslice(0, match_data.begin(0))
      @window = @window.byteslice(match_data.end(0)..)
      Match.new(before:, match_data:)
    end

    # Log and drop all output: the window, an escape sequence held back,
    # and whatever is queued on the socket now, read until it would block.
    # A guest that never stops printing is a Timeout at deadline.
    def discard_output(deadline)
      loop do
        raise Timeout, "the console's output did not stop" if now >= deadline

        bytes = @io.read_nonblock(READ_BYTES, exception: false)
        break if bytes == :wait_readable
        raise Closed, "the console closed" if bytes.nil?

        log(bytes)
      end
      @window = String.new(encoding: Encoding::BINARY)
      @held_back = String.new(encoding: Encoding::BINARY)
    rescue Errno::ECONNRESET
      raise Closed, "the console closed"
    end

    # Wait up to timeout seconds for output, and log and absorb what comes.
    def receive(timeout)
      return unless @io.wait_readable(timeout)

      bytes = @io.read_nonblock(READ_BYTES, exception: false)
      return if bytes == :wait_readable
      raise Closed, "the console closed" if bytes.nil?

      log(bytes)
      absorb(bytes)
    rescue Errno::ECONNRESET
      raise Closed, "the console closed"
    end

    # Append bytes to the transcript, within its limit.
    def log(bytes)
      return if @transcript_full

      room = @transcript_limit - @transcript_bytes
      if bytes.bytesize <= room
        @transcript.write(bytes)
        @transcript_bytes += bytes.bytesize
      else
        @transcript.write(bytes.byteslice(0, room))
        @transcript.write("\n[cm2fe console: the transcript limit of " \
                          "#{@transcript_limit} bytes was reached; nothing " \
                          "more is logged]\n")
        @transcript_bytes = @transcript_limit
        @transcript_full = true
      end
    rescue SystemCallError, IOError => e
      raise Error, "the transcript: #{e.message}"
    end

    # Clean bytes and append them to the window, keeping its last
    # window_limit bytes. An escape sequence split between reads is held
    # back until it is complete.
    def absorb(bytes)
      text = @held_back + bytes.b
      partial = PARTIAL_ESCAPE.match(text)
      if partial
        @held_back = text.byteslice(partial.begin(0)..)
        text = text.byteslice(0, partial.begin(0))
      else
        @held_back = String.new(encoding: Encoding::BINARY)
      end

      @window << text.gsub(ESCAPE_SEQUENCE, "").delete("\r")
      excess = @window.bytesize - @window_limit
      @window = @window.byteslice(excess..) if excess.positive?
    end

    # Write bytes to the console by deadline, as the guest accepts them.
    # The deadline is checked before every write, so a guest that takes a
    # byte at a time cannot stretch the send past it. Every byte sent goes
    # through here, so here the output received so far is discarded and
    # the prompt seen stops counting: once anything is typed, the shell's
    # next prompt has yet to come, and only what the guest prints after
    # the send can show it.
    def send_bytes(bytes, deadline)
      discard_output(deadline)
      @at_prompt = false
      pending = bytes
      until pending.empty?
        remaining = deadline - now
        if remaining <= 0
          raise Timeout, "the console took no input for the time allowed"
        end

        written = @io.write_nonblock(pending, exception: false)
        if written == :wait_writable
          @io.wait_writable(remaining)
          next
        end
        pending = pending.byteslice(written..)
      end
    rescue Errno::EPIPE, Errno::ECONNRESET
      raise Closed, "the console closed"
    end
  end
end

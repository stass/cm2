# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The viewer's serving loop, once its start has read HELLO and reported
# its URL.
#
# Three kinds of thread share one mutex and one condition variable:
#
# - The channel loop, on the caller's thread, reads one message at a time
#   and stores it, rendered as an event, as the latest frame, the latest
#   statistics sample, its sequencer's latest glimpse or the latest
#   state, then wakes every event stream;
#   a message the reader set aside is logged in one line. It keeps
#   nothing older, so a stream that falls behind gets the latest frame,
#   never a backlog.
# - The acceptor admits at most the connections limit at once and closes
#   any beyond it unread and unanswered; each admitted connection gets a
#   thread that reads one request head and answers it.
# - An event stream's thread repeats one step: copy the latest frame and
#   state under the mutex, write the frame if this stream has not written
#   it, then the statistics sample, then each glimpse, then the state,
#   each if it has not written it, and wait for the next wake. Messages
#   are told apart by their sequence numbers. So a stream always writes a
#   frame before the sample and the state stored with it; cm2-emu sends
#   the final frame before the final state, so every stream writes the
#   final frame first, and the page, which closes its stream on the final
#   state, draws the held lights.
#
# At the channel's end of file the server keeps accepting streams for the
# linger time, each of which receives the latest frame and state, and
# then returns; the caller exits, which closes every connection. A
# connection that fails, stalls or misbehaves ends only itself: request
# failures are counted, never logged, so no client can fill the log.

require "json"
require_relative "channel"
require_relative "failure"
require_relative "http"

module Cm2panel
  class Server
    # An event ready to write, and the sequence number of the message it
    # renders.
    Event = Struct.new(:sequence, :text)

    KEEPALIVE = ": keepalive\n\n"

    # listener is the bound socket, reader the channel's Reader after
    # HELLO, responses the frozen table of Http.responses, limits the
    # table of Limits.parse; port and token are those of the URL. pending
    # holds what the start read past the CATALOGUE's place and did not
    # use, a message or nil for end of file, relayed before the reader's
    # next.
    def initialize(listener:, reader:, responses:, limits:, port:, token:,
                   pending: [])
      @listener = listener
      @reader = reader
      @responses = responses
      @limits = limits
      @port = port
      @token = token
      @pending = pending.dup
      @mutex = Mutex.new
      @changed = ConditionVariable.new
      @generation = 0
      @latest_frame = nil
      @latest_stats = nil
      # The latest glimpse of each sequencer, by its number: replaced
      # whole, never changed in place, so a stream can use the table it
      # copied after it leaves the mutex.
      @latest_glimpses = {}
      @latest_state = nil
      @open = { "connections" => 0, "event-streams" => 0 }
      @refused = 0
      @ignored_rules = {}
    end

    # Serve until the channel's end and the linger time after it. Raises
    # Channel::Invalid or Channel::Ended when the channel breaks its
    # format. Returns the number of requests refused.
    def serve
      acceptor = Thread.new { accept_connections }
      acceptor.report_on_exception = false
      relay_channel
      sleep(@limits.fetch("linger-ms") / 1000.0)
      @mutex.synchronize { @refused }
    end

    private

    def relay_channel
      loop do
        message = @pending.empty? ? @reader.read : @pending.shift
        break if message.nil?

        # One line per rule, the first message that breaks it: an ignored
        # CATALOGUE would otherwise log each STATS after it, four a
        # second for the rest of the run.
        if message.is_a?(Channel::Ignored)
          unless @ignored_rules.key?(message.rule)
            warn "cm2-panel: #{message.reason}"
            @ignored_rules[message.rule] = true
          end
          next
        end

        event = Event.new(message.sequence, render_event(message))
        @mutex.synchronize do
          case message
          when Channel::Frame then @latest_frame = event
          when Channel::Stats then @latest_stats = event
          when Channel::Microcode
            @latest_glimpses =
              @latest_glimpses.merge(message.sequencer => event)
          else @latest_state = event
          end
          @generation += 1
          @changed.broadcast
        end
      end
    end

    # A frame, a statistics sample, a glimpse or a state as a server-sent
    # event of one line of JSON. The 64-bit counters are decimal strings,
    # since a JavaScript number holds integers exactly only below 2^53. A
    # glimpse's strings are printable ASCII the reader has checked, and
    # JSON.generate escapes their quotes and backslashes.
    def render_event(message)
      if message.is_a?(Channel::Frame)
        data = { seq: message.sequence, cycle: message.cycle.to_s,
                 cycles: message.cycles.to_s, time_ns: message.time_ns.to_s,
                 held: message.held, running: message.running,
                 dropped: message.dropped,
                 duty: [message.duty].pack("m0") }
        "event: frame\ndata: #{JSON.generate(data)}\n\n"
      elsif message.is_a?(Channel::Stats)
        data = { seq: message.sequence, host_ns: message.host_ns.to_s,
                 time_ns: message.time_ns.to_s, cycle: message.cycle.to_s,
                 dropped: message.dropped,
                 values: message.values.map(&:to_s) }
        "event: stats\ndata: #{JSON.generate(data)}\n\n"
      elsif message.is_a?(Channel::Microcode)
        "event: microcode\ndata: #{JSON.generate(microcode_event(message))}\n\n"
      else
        data = { state: message.state, reason: message.reason }
        "event: state\ndata: #{JSON.generate(data)}\n\n"
      end
    end

    # A glimpse's event object: its 64-bit counters as decimal strings,
    # and its feed as objects holding a name or a code.
    def microcode_event(message)
      fields = message.fields
      { seq: message.sequence, time_ns: fields[:time_ns].to_s,
        sequencer: message.sequencer }
        .merge(fields.slice(:state, :address, :identified, :known,
                            :other_layout, :named, :other_build, :digest,
                            :image, :version, :dispatch_cycle, :model,
                            :layout, :release, :routine, :word))
        .merge(macros: fields[:macros].to_s, feed: fields[:feed])
    end

    def accept_connections
      accept_failure_logged = false
      loop do
        begin
          socket = @listener.accept
        rescue SystemCallError => e
          # A client that gave up before the accept, or a moment without
          # descriptors, ends neither the acceptor nor the run. The first
          # such failure is logged; later ones would only repeat it.
          warn "cm2-panel: accept failed: #{e.message}" unless
            accept_failure_logged
          accept_failure_logged = true
          sleep(0.05)
          next
        end
        start_connection(socket)
      end
    rescue StandardError => e
      # Anything else is a bug of the viewer's own. Without its acceptor
      # the viewer could serve no one, so it ends, with one line.
      Thread.main.raise(Failure, "internal error in the acceptor: #{e.class}")
    end

    # Give an accepted connection a thread of its own, or close it at
    # once, unread and unanswered, when the connections limit is reached.
    def start_connection(socket)
      unless admit("connections")
        socket.close
        return
      end
      begin
        thread = Thread.new(socket) { |client| serve_connection(client) }
      rescue StandardError
        socket.close
        release("connections")
        raise
      end
      thread.report_on_exception = false
    end

    # Count one more open connection or event stream, by the name of its
    # limit, unless the limit is reached; true when admitted.
    def admit(kind)
      @mutex.synchronize do
        return false if @open.fetch(kind) >= @limits.fetch(kind)

        @open[kind] += 1
        true
      end
    end

    def release(kind)
      @mutex.synchronize { @open[kind] -= 1 }
    end

    # One connection: one request head, one answer. A failed write or
    # read, a client's reset among them, ends the connection quietly.
    def serve_connection(socket)
      deadline = monotonic_now + (@limits.fetch("head-ms") / 1000.0)
      head = Http.read_head(socket, @limits.fetch("head-bytes"), deadline)
      case head
      when :timeout, :closed
        nil # nothing to answer
      when :too_large
        refuse(socket, 400)
      else
        answer(socket, Http.check_request(head, @port, @token,
                                          @limits.fetch("head-lines")))
      end
    rescue IOError, SystemCallError
      nil
    rescue StandardError => e
      warn "cm2-panel: internal error in a connection: #{e.class}"
    ensure
      socket.close
      release("connections")
    end

    # Answer a checked request, whose outcome is the status of a refusal
    # or the name it asks for.
    def answer(socket, outcome)
      case outcome
      when Integer then refuse(socket, outcome)
      when Http::EVENTS then serve_event_stream(socket)
      else write_all(socket, @responses.fetch(outcome))
      end
    end

    def refuse(socket, status)
      @mutex.synchronize { @refused += 1 }
      write_all(socket, Http::ERROR_RESPONSES.fetch(status))
    end

    def serve_event_stream(socket)
      unless admit("event-streams")
        refuse(socket, 503)
        return
      end

      begin
        stream_events(socket)
      ensure
        release("event-streams")
      end
    end

    def stream_events(socket)
      return unless write_all(socket, Http::EVENT_STREAM_HEAD)

      written_frame = nil
      written_stats = nil
      written_glimpses = {}
      written_state = nil
      seen_generation = -1
      loop do
        generation, frame, stats, glimpses, state =
          wait_for_change(seen_generation)
        if generation == seen_generation
          return unless write_all(socket, KEEPALIVE)

          next
        end
        seen_generation = generation

        if frame && frame.sequence != written_frame
          return unless write_all(socket, frame.text)

          written_frame = frame.sequence
        end
        if stats && stats.sequence != written_stats
          return unless write_all(socket, stats.text)

          written_stats = stats.sequence
        end
        glimpses.each do |sequencer, glimpse|
          next if written_glimpses[sequencer] == glimpse.sequence
          return unless write_all(socket, glimpse.text)

          written_glimpses[sequencer] = glimpse.sequence
        end
        if state && state.sequence != written_state
          return unless write_all(socket, state.text)

          written_state = state.sequence
        end
      end
    end

    # Wait until the channel stores something after seen_generation, or
    # the keepalive time passes; return the generation and the latest
    # frame, statistics sample, glimpses and state, copied together under
    # the mutex
    # so a frame is never paired with another frame's state.
    def wait_for_change(seen_generation)
      deadline = monotonic_now + (@limits.fetch("keepalive-ms") / 1000.0)
      @mutex.synchronize do
        while @generation == seen_generation
          remaining = deadline - monotonic_now
          break if remaining <= 0

          @changed.wait(@mutex, remaining)
        end
        [@generation, @latest_frame, @latest_stats, @latest_glimpses,
         @latest_state]
      end
    end

    # Write bytes whole within the write limit; false when the client
    # does not take them in time. Raises on a failed write. The deadline
    # is checked on every turn, before success is reported, not only when
    # a write would block: a client that takes a few bytes at a time
    # without a pause is dropped at the limit all the same.
    def write_all(socket, bytes)
      deadline = monotonic_now + (@limits.fetch("write-ms") / 1000.0)
      offset = 0
      loop do
        remaining = deadline - monotonic_now
        return false if remaining <= 0
        return true if offset == bytes.bytesize

        written = socket.write_nonblock(bytes.byteslice(offset..),
                                        exception: false)
        if written == :wait_writable
          return false if IO.select(nil, [socket], nil, remaining).nil?
        else
          offset += written
        end
      end
    end

    def monotonic_now
      Process.clock_gettime(Process::CLOCK_MONOTONIC)
    end
  end
end

#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the console driver (tools/frontend/lib/cm2fe/console.rb),
# against a stand-in for the guest on the other end of a socket pair: the
# cleaning of what the guest prints, expectations and their timeouts,
# typing with echo, shell commands with their status marker, typed only
# at a prompt the console has seen, the match window's bound and the
# transcript's cap.
#
#     ruby tests/frontend-tools/test-console.rb

require_relative "support"
require "cm2fe/console"
require "socket"
require "stringio"
require "tmpdir"

Console = Cm2fe::Console

# A stand-in for the guest's side of the console, on two threads. One
# reads what the host sends, echoes printable bytes after echo_delay
# seconds as a terminal does (not at all when echo is false), echoes a CR
# or LF as "\r\n", and then prints what the block returns for the line it
# ended. The other writes everything printed, in order, so a large print
# cannot block the test while the console is not reading. received holds
# every byte read and read_sizes the size of each read.
class FakeGuest
  attr_reader :received, :read_sizes

  def initialize(io, echo: true, echo_delay: 0.0, &answer)
    @io = io
    @echo = echo
    @echo_delay = echo_delay
    @answer = answer
    @received = String.new(encoding: Encoding::BINARY)
    @read_sizes = []
    @line = String.new(encoding: Encoding::BINARY)
    @output = Queue.new
    @writer = Thread.new { write_output }
    @reader = Thread.new { serve }
  end

  # Print bytes as the guest.
  def print(bytes)
    @output << bytes.b
  end

  # Close the guest's end once everything printed has been written.
  def close
    @output << :close
    @writer.join
    @reader.join
  end

  # Wait up to time_bound(timeout) seconds for the guest to have read
  # count bytes.
  def wait_for_bytes(count, timeout: 2)
    deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) +
               time_bound(timeout)
    sleep 0.01 while @received.bytesize < count &&
                     Process.clock_gettime(Process::CLOCK_MONOTONIC) < deadline
    @received.bytesize >= count
  end

  private

  def write_output
    while (bytes = @output.pop) != :close
      @io.write(bytes)
    end
  rescue IOError, Errno::EPIPE, Errno::ECONNRESET
    nil
  ensure
    @io.close unless @io.closed?
  end

  def serve
    loop do
      bytes = @io.readpartial(4096)
      @received << bytes
      @read_sizes << bytes.bytesize
      bytes.each_char { |c| take(c) }
    end
  rescue EOFError, IOError, Errno::ECONNRESET, Errno::EPIPE
    nil
  end

  def take(char)
    if char == "\r" || char == "\n"
      print("\r\n") if @echo
      reply = @answer&.call(@line.dup)
      print(reply) if reply
      @line.clear
    else
      sleep @echo_delay if @echo_delay.positive?
      print(char) if @echo
      @line << char
    end
  end
end

# A stand-in for the console's stream that delivers fixed chunks, one per
# read, so a test decides exactly where reads split the guest's output;
# a socket may join two writes into one read. Writes are taken whole, or
# with trickle_pause one byte at a time, each after that pause.
class ScriptedIO
  def initialize(chunks, trickle_pause: nil)
    @chunks = chunks.map(&:b)
    @trickle_pause = trickle_pause
    @closed = false
  end

  def wait_readable(timeout)
    return self unless @chunks.empty?

    sleep [timeout, 0].max
    nil
  end

  def read_nonblock(_max_bytes, exception: true)
    return @chunks.shift unless @chunks.empty?
    raise IO::EAGAINWaitReadable if exception

    :wait_readable
  end

  def write_nonblock(bytes, exception: true)
    return bytes.bytesize unless @trickle_pause

    sleep @trickle_pause
    1
  end

  def wait_writable(_timeout)
    self
  end

  def close
    @closed = true
  end

  def closed?
    @closed
  end
end

# A console reading chunks through a ScriptedIO.
def scripted_console(chunks, transcript: StringIO.new)
  Console.new(ScriptedIO.new(chunks), transcript:, terminal: Console::SUNOS)
end

# A console and its guest on a fresh socket pair, the guest answering lines
# with answer (a callable, or nil); yields both and the transcript, and
# closes them afterwards.
def with_console(terminal: Console::SUNOS, guest_options: {},
                 console_options: {}, answer: nil)
  host_io, guest_io = UNIXSocket.pair
  transcript = StringIO.new(String.new(encoding: Encoding::BINARY))
  guest = FakeGuest.new(guest_io, **guest_options, &answer)
  console = Console.new(host_io, transcript:, terminal:, **console_options)
  yield console, guest, transcript
ensure
  console&.close
  guest&.close
end

def monotonic_now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# ---- Cleaning and matching ----------------------------------------------

# SunOS's vt100 setup, with the escape sequence split between two reads.
transcript = StringIO.new(String.new(encoding: Encoding::BINARY))
console = scripted_console(["\e[1;2", "4r\e7\e(Bcmfe login: "], transcript:)
found = console.expect(/login: /, timeout: time_bound(2))
check("escape sequences are removed, also when split between reads",
      found.before == "cmfe ", found.before.inspect)
check("the transcript keeps the raw bytes",
      transcript.string == "\e[1;24r\e7\e(Bcmfe login: ", transcript.string.inspect)

with_console do |console, guest, _transcript|
  guest.print("one\r\ntwo\r\n")
  first = console.expect(/one\n/, timeout: time_bound(2))
  second = console.expect(/two\n/, timeout: time_bound(2))
  check("carriage returns are removed and each match consumes the window",
        first.before == "" && second.before == "", [first, second].inspect)

  started = monotonic_now
  error = raised(Console::Timeout) { console.expect(/one/, timeout: 0.3) }
  elapsed = monotonic_now - started
  check("consumed text does not match again; the timeout is host time",
        !error.nil? && elapsed >= 0.3 && elapsed < time_bound(2),
        [error, elapsed].inspect)

  guest.print("\x01\xff\e]")
  error = raised(Console::Timeout) { console.expect(/never/, timeout: 0.2) }
  check("a timeout shows the guest's output with unprintable bytes escaped",
        error&.message&.ascii_only? && error.message.include?("\\x01\\xff") &&
        !error.message.include?("\x01"), error&.message.inspect)

  error = raised(ArgumentError) { console.expect(/caf\u00e9/, timeout: 0.1) }
  check("a pattern that is not ASCII is refused", !error.nil?)
end

with_console do |console, guest, _transcript|
  guest.close
  error = raised(Console::Closed) do
    console.expect(/x/, timeout: time_bound(2))
  end
  check("end of file raises Closed", !error.nil?)
end

# A lone ESC at the end of a read is held back until the next read shows
# which sequence it starts.
console = scripted_console(["\e", "[1mbold> ", "\e", "7saved> "])
first = console.expect(/bold> /, timeout: time_bound(2))
second = console.expect(/saved> /, timeout: time_bound(2))
check("a lone ESC is held back and its sequence removed",
      first.before == "" && second.before == "",
      [first.before, second.before].inspect)

# Every match is bounded by the expectation's deadline: a pattern that
# backtracks exponentially on the guest's output is a Timeout, not a
# stall. (A back-reference keeps Ruby from memoizing this pattern.) An
# unbounded match takes about 0.22 s on 24 a's on the primary host and
# doubles with each a more, so 30 a's would take about 15 s, within the
# check's scaled bound, and 40 take hours.
console = scripted_console([("a" * 40) + "!"])
started = monotonic_now
error = raised(Console::Timeout) do
  console.expect(/\A(a+)+\1b\z/, timeout: 0.3)
end
elapsed = monotonic_now - started
check("a pathological pattern times out at the deadline",
      !error.nil? && elapsed < time_bound(2), [error&.message, elapsed].inspect)

# A partial escape sequence longer than the hold-back bound is not held
# back, so hostile output cannot grow the held-back bytes.
with_console do |console, guest, _transcript|
  guest.print("\e[" + ("1" * 100_000) + "END")
  found = raised(Console::Error) do
    console.expect(/END/, timeout: time_bound(5))
  end
  check("a long unfinished escape sequence does not stop matching",
        found.nil?, found&.message)
end

# The match window keeps only its last window_limit bytes.
with_console(console_options: {window_limit: 4096}) do |console, guest, _t|
  guest.print(("x" * 10_000) + "END")
  error = raised(Console::Timeout) { console.expect(/x{5000}END/, timeout: 0.5) }
  check("a match longer than the window is never found", !error.nil?)
  found = nil
  raised(Console::Timeout) do
    found = console.expect(/END/, timeout: time_bound(1))
  end
  check("the match window keeps its last window_limit bytes",
        found&.before == "x" * 4093, found&.before&.bytesize)
end

# ---- Typing -------------------------------------------------------------

line = "boot sd(0,3,0) -s with enough text to need several chunks"
with_console(terminal: Console::FIRMWARE,
             guest_options: {echo_delay: 0.002}) do |console, guest, _t|
  console.type_line(line, timeout: time_bound(10))
  guest.wait_for_bytes(line.bytesize + 1)
  check("type_line sends the line, then a carriage return at the firmware",
        guest.received == "#{line}\r", guest.received.inspect)
  check("type_line waits for each chunk's echo: no read of more than " \
        "#{Console::CHUNK_BYTES} bytes",
        guest.read_sizes.max <= Console::CHUNK_BYTES, guest.read_sizes.inspect)
end

[[Console::SUNOS_INSTALL, "\r"], [Console::SUNOS, "\n"]].each do |terminal, ending|
  with_console(terminal:) do |console, guest, _t|
    console.type_line("ls", timeout: time_bound(5))
    guest.wait_for_bytes(3)
    check("type_line ends a line with #{ending.inspect} in #{terminal.name}",
          guest.received == "ls#{ending}", guest.received.inspect)
  end
end

with_console(terminal: Console::FIRMWARE) do |console, guest, _t|
  console.terminal = Console::SUNOS
  console.type_line("", timeout: time_bound(5))
  guest.wait_for_bytes(1)
  check("an empty line is the terminator alone; the terminal can change",
        guest.received == "\n", guest.received.inspect)
end

limits = [
  [Console::FIRMWARE, "a" * 79, true],
  [Console::FIRMWARE, "a" * 80, false],
  [Console::SUNOS, "a" * 200, true],
  [Console::SUNOS, "a" * 201, false],
  [Console::SUNOS, "tab\there", false],
  [Console::SUNOS, "new\nline", false],
  [Console::SUNOS, "caf\u00e9", false]
]
limits.each do |terminal, text, accepted|
  with_console(terminal:) do |console, guest, _t|
    error = raised(Console::Error) do
      console.type_line(text, timeout: time_bound(5))
    end
    if accepted
      check("#{terminal.name} takes a line of #{text.bytesize} bytes",
            error.nil?, error&.message)
    else
      sleep 0.05
      check("#{terminal.name} refuses #{text.inspect[0, 40]} before sending",
            !error.nil? && guest.received.empty?, error&.message)
    end
  end
end

with_console(guest_options: {echo: false}) do |console, guest, _t|
  error = raised(Console::Timeout) { console.type_line("ls -l", timeout: 0.3) }
  sleep 0.05
  check("without an echo, type_line times out and sends no terminator",
        !error.nil? && !guest.received.include?("\n"), guest.received.inspect)
end

# Output already in the window that happens to equal the line must not
# pass for its echo.
with_console(guest_options: {echo: false}) do |console, guest, _t|
  guest.print("ls -l\r\n# ")
  console.expect(/# /, timeout: time_bound(2))
  guest.print("ls -l\r\n")
  raised(Console::Timeout) { console.expect(/never/, timeout: 0.2) }
  error = raised(Console::Timeout) { console.type_line("ls -l", timeout: 0.3) }
  check("a stale copy of the line in the window is not its echo",
        !error.nil?, error&.message)
end

# The same with the stale copy still queued on the socket, never read
# into the window: typing drains it (into the transcript) first.
with_console(guest_options: {echo: false}) do |console, guest, transcript|
  guest.print("ls -l\r\n")
  sleep 0.1 # in the socket now; the console has not read it
  error = raised(Console::Timeout) { console.type_line("ls -l", timeout: 0.3) }
  check("a stale copy of the line queued on the socket is not its echo",
        !error.nil? && transcript.string == "ls -l\r\n",
        [error&.message, transcript.string].inspect)
end

# A guest that takes one byte at a time: every write makes progress, and
# the send still ends at its deadline. The guest is given as many keys
# as it would take three times trickle_bound to accept, so a send that
# ignored its deadline would outlast the check's bound.
trickle_pause = 0.01
trickle_bound = time_bound(1)
trickle_keys = "k" * (3 * trickle_bound / trickle_pause).ceil
trickle = Console.new(ScriptedIO.new([], trickle_pause: trickle_pause),
                      transcript: StringIO.new, terminal: Console::SUNOS)
started = monotonic_now
error = raised(Console::Timeout) do
  trickle.send_keys(trickle_keys, timeout: 0.2)
end
elapsed = monotonic_now - started
check("a guest taking one byte at a time cannot stretch a send",
      !error.nil? && elapsed < trickle_bound,
      [error&.message, elapsed].inspect)

# A guest that reads nothing: the console's writes block, and the send
# gives up at its deadline instead of hanging.
host_io, guest_io = UNIXSocket.pair
console = Console.new(host_io, transcript: StringIO.new,
                               terminal: Console::SUNOS)
started = monotonic_now
error = raised(Console::Timeout) do
  console.send_keys("k" * 1_000_000, timeout: 0.3)
end
elapsed = monotonic_now - started
check("sending to a guest that reads nothing times out",
      !error.nil? && elapsed < time_bound(2), [error, elapsed].inspect)
console.close
guest_io.close

with_console(guest_options: {echo: false}) do |console, guest, _t|
  console.send_keys("x", timeout: time_bound(1))
  guest.wait_for_bytes(1)
  sleep 0.05
  check("send_keys sends keys alone, without waiting for an echo",
        guest.received == "x", guest.received.inspect)
end

# settle: the guest draws a screen in pieces, with pauses shorter than the
# quiet time between them; settle returns only once it has stopped, and
# what it drew is logged but no longer matched.
with_console do |console, guest, transcript|
  pieces = ["Prompt => ", "[?] = Help", " footer\n"]
  drawing = Thread.new do
    pieces.each do |piece|
      guest.print(piece)
      sleep 0.1
    end
  end
  started = monotonic_now
  console.settle(0.4, timeout: time_bound(5))
  elapsed = monotonic_now - started
  drawing.join
  check("settle returns only after the guest has stopped printing",
        elapsed >= 0.2 + 0.4 && transcript.string == pieces.join,
        [elapsed, transcript.string].inspect)
  guest.print("next screen\n")
  found = console.expect(/Help|next screen/, timeout: time_bound(1))
  check("after settle, expect sees only what the guest prints next",
        found.match_data[0] == "next screen", found.inspect)
end

with_console do |console, guest, _transcript|
  printing = Thread.new do
    20.times do
      guest.print(".")
      sleep 0.05
    end
  end
  error = raised(Console::Timeout) { console.settle(0.3, timeout: 0.6) }
  printing.join
  check("settle times out on a guest that never stops printing",
        error&.message&.include?("not quiet for 0.3 s"), error.inspect)
end

# ---- Shell commands -----------------------------------------------------

# A Bourne shell stand-in: it answers a line "COMMAND; echo @@cm2:""N:$?"
# after a pause, with COMMAND's output and the marker line the real shell
# prints, then a prompt. The pause gives a wrong pattern every chance to
# match the echoed command line instead.
SHELL_COMMANDS = {
  ":" => ["", 0],
  "ls /" => ["bin\r\netc\r\n", 0],
  "false" => ["", 1],
  "grep x /nonexistent" => ["grep: /nonexistent: No such file\r\n", 2]
}.freeze
shell = lambda do |typed|
  command, number = typed.match(/\A(.*); echo @@cm2:""(\d+):\$\?\z/)&.captures
  next nil unless command

  sleep 0.1
  output, status = SHELL_COMMANDS.fetch(command, ["sh: #{command}: not found\r\n", 1])
  "#{output}@@cm2:#{number}:#{status}\r\n# "
end

host_io, guest_io = UNIXSocket.pair
csh_done = false
guest = FakeGuest.new(guest_io) do |typed|
  if !csh_done && typed == "exec /bin/sh"
    csh_done = true
    "# "
  else
    shell.call(typed)
  end
end
console = Console.new(host_io, transcript: StringIO.new, terminal: Console::SUNOS)
error = raised(Console::Error) { console.exec_shell(timeout: time_bound(5)) }
check("exec_shell replaces csh and checks the shell runs a command",
      error.nil? && guest.received.start_with?("exec /bin/sh\n:; echo @@cm2:\"\"1:$?\n"),
      error&.message || guest.received.inspect)
result = console.run_command("ls /", timeout: time_bound(5))
check("run_command returns the output and the status",
      result.output == "bin\netc\n" && result.status.zero?, result.inspect)
result = console.run_command("grep x /nonexistent", timeout: time_bound(5))
check("run_command returns a nonzero status",
      result.output == "grep: /nonexistent: No such file\n" && result.status == 2,
      result.inspect)
check("each command has its own number",
      guest.received.include?("grep x /nonexistent; echo @@cm2:\"\"3:$?\n"))
error = raised(Console::Error) do
  console.run_command("x" * 190, timeout: time_bound(5))
end
check("run_command refuses a command whose line would be too long",
      error&.message&.include?("at most 200"), error&.message)
console.close
guest.close

# ---- Typing only at the shell's prompt ------------------------------------

# A stand-in for SunOS's tty and the shell behind it, each on a thread of
# its own. The tty echoes every byte as it arrives, echo_delay apart, as
# a terminal does whatever the shell is doing. The shell takes each line,
# prints its reply at once and its prompt "# " prompt_delay later, as a
# loaded guest does. A byte that arrives after a line has ended and
# before the shell's next prompt is typed ahead of the prompt, and goes
# to typed_early; its echo can come out on either side of the prompt.
class TtyGuest
  def initialize(io, echo_delay:, prompt_delay:, &reply)
    @io = io
    @echo_delay = echo_delay
    @prompt_delay = prompt_delay
    @reply = reply
    @lock = Mutex.new
    @at_prompt = true
    @typed_early = String.new(encoding: Encoding::BINARY)
    @lines = Queue.new
    @tty = Thread.new { serve_tty }
    @shell = Thread.new { serve_shell }
  end

  def typed_early
    @lock.synchronize { @typed_early.dup }
  end

  def close
    @lines << :close
    @shell.join
    @io.close unless @io.closed?
    @tty.join
  end

  private

  def write(bytes)
    @lock.synchronize { @io.write(bytes) }
  rescue IOError, Errno::EPIPE, Errno::ECONNRESET
    nil
  end

  def serve_tty
    line = String.new(encoding: Encoding::BINARY)
    loop do
      @io.readpartial(4096).each_char do |char|
        @lock.synchronize { @typed_early << char unless @at_prompt }
        sleep @echo_delay
        if char == "\n"
          write("\r\n")
          @lock.synchronize { @at_prompt = false }
          @lines << line.dup
          line.clear
        else
          write(char)
          line << char
        end
      end
    end
  rescue EOFError, IOError, Errno::ECONNRESET
    nil
  end

  # The shell is ready for its next line before its prompt goes out, so
  # a host that types only after the prompt is never early.
  def serve_shell
    while (line = @lines.pop) != :close
      reply = @reply.call(line)
      write(reply) if reply
      sleep @prompt_delay
      @lock.synchronize { @at_prompt = true }
      write("# ")
    end
  end
end

# The shell's reply to a line of run_command's form, without its prompt;
# nothing for exec /bin/sh.
def tty_shell_reply(line)
  command, number = line.match(/\A(.*); echo @@cm2:""(\d+):\$\?\z/)&.captures
  return nil unless command

  output, status = SHELL_COMMANDS.fetch(command, ["sh: #{command}: not found\r\n", 1])
  "#{output}@@cm2:#{number}:#{status}\r\n"
end

# The prompt comes 0.05 s after a line ends and each echo takes 0.01 s,
# so a line typed at once is still echoing when the prompt comes out, as
# the console showed under load: "\n:; e# cho @@cm2:...".
host_io, guest_io = UNIXSocket.pair
guest = TtyGuest.new(guest_io, echo_delay: 0.01, prompt_delay: 0.05) do |line|
  tty_shell_reply(line)
end
console = Console.new(host_io, transcript: StringIO.new, terminal: Console::SUNOS)
results = []
error = raised(Console::Error) do
  console.exec_shell(timeout: time_bound(5))
  2.times { results << console.run_command("ls /", timeout: time_bound(5)) }
end
check("with a late prompt, exec_shell and run_command type each command " \
      "only after the shell's prompt for it",
      error.nil? && guest.typed_early.empty? &&
        results.map(&:output) == ["bin\netc\n"] * 2,
      error&.message || "typed early: #{guest.typed_early.inspect}")
console.close
guest.close

# A command typed anywhere but at a prompt the console has seen is
# refused before a byte is sent: on a new console, and after a line the
# caller typed itself, until the caller has waited for the prompt.
prompting_shell = lambda do |line|
  line == "exec /bin/sh" ? "# " : "#{tty_shell_reply(line)}# "
end
with_console(answer: prompting_shell) do |console, guest, _transcript|
  error = raised(Console::Error) { console.run_command("ls /", timeout: time_bound(2)) }
  check("run_command on a new console is refused, with nothing typed",
        error&.message&.include?("prompt") && guest.received.empty?,
        error&.message)
  console.exec_shell(timeout: time_bound(5))
  console.type_line("cd /", timeout: time_bound(5))
  sent = guest.received.bytesize
  error = raised(Console::Error) { console.run_command("ls /", timeout: time_bound(2)) }
  check("run_command after a line the caller typed is refused, with " \
        "nothing typed", error&.message&.include?("prompt") &&
                         guest.received.bytesize == sent, error&.message)
  console.wait_for_prompt(timeout: time_bound(5))
  result = console.run_command("ls /", timeout: time_bound(5))
  check("run_command once the caller has waited for the prompt runs",
        result.output == "bin\netc\n" && result.status.zero?, result.inspect)
end

# A prompt the console received before a send does not count after it:
# here "# " is in the window, unconsumed, when a key goes out.
with_console do |console, guest, _transcript|
  guest.print("ready\n# ")
  console.expect(/ready/, timeout: time_bound(2))
  console.send_keys("q", timeout: time_bound(2))
  error = raised(Console::Timeout) { console.wait_for_prompt(timeout: 0.3) }
  check("a prompt received before a send is not taken for the next one",
        !error.nil?, "the old prompt was matched")
end

# A console message in the same read as the prompt that follows a command
# (a kernel's "le0: No carrier", say) does not hide the prompt.
noisy_shell = lambda do |line|
  late = "# \r\nle0: No carrier - transceiver cable problem?\r\n"
  line == "exec /bin/sh" ? late : "#{tty_shell_reply(line)}#{late}"
end
with_console(answer: noisy_shell) do |console, _guest, _transcript|
  error = raised(Console::Error) do
    console.exec_shell(timeout: time_bound(5))
    result = console.run_command("ls /", timeout: time_bound(5))
    raise Console::Error, result.inspect unless result.output == "bin\netc\n"
  end
  check("a console message right after the prompt does not hide it",
        error.nil?, error&.message)
end

# ---- The transcript's cap -----------------------------------------------

with_console(console_options: {transcript_limit: 100}) do |console, guest, transcript|
  guest.print("e" * 100)
  console.expect(/e{100}/, timeout: time_bound(2))
  at_limit = transcript.string.dup
  full_at_limit = console.transcript_full?
  guest.print("f")
  console.expect(/f/, timeout: time_bound(2))
  check("exactly at the limit nothing is lost; one byte more fills it",
        at_limit == "e" * 100 && !full_at_limit && console.transcript_full? &&
        transcript.string.start_with?(("e" * 100) + "\n["),
        transcript.string.inspect)
end

with_console(console_options: {transcript_limit: 1000}) do |console, guest, transcript|
  guest.print("a" * 700)
  console.expect(/a{700}/, timeout: time_bound(2))
  check("below the cap the transcript is complete",
        transcript.string == "a" * 700 && !console.transcript_full?)

  guest.print(("b" * 700) + "END")
  found = raised(Console::Error) do
    console.expect(/END/, timeout: time_bound(2))
  end
  logged = transcript.string
  check("past the cap: the bytes that fit, then one line, then nothing",
        found.nil? && logged.start_with?(("a" * 700) + ("b" * 300) + "\n[") &&
        logged.lines.size == 2 && logged.include?("1000 bytes") &&
        console.transcript_full?, logged.byteslice(990..).inspect)

  guest.print("more output")
  console.expect(/more output/, timeout: time_bound(2))
  check("past the cap the console still works and logs nothing more",
        transcript.string == logged)

  error = raised(Console::TranscriptFull) { console.check_transcript }
  check("check_transcript fails the scenario, naming the limit",
        error&.message&.include?("1000 bytes"), error&.message)
end

# Console.open's block form, through a real socket: the cap fails the
# block's scenario when the block ends; otherwise the block's value is
# returned.
Dir.mktmpdir("console-") do |dir|
  socket_path = File.join(dir, "console.sock")
  server = UNIXServer.new(socket_path)
  [[2000, :none], [100, :full]].each do |limit, expected|
    guest_thread = Thread.new do
      peer = server.accept
      peer.write("x" * 500 + "# ")
      peer.read # until the console closes
      peer.close
    end
    error = nil
    value = nil
    begin
      value = Console.open(socket_path, transcript: StringIO.new,
                                        terminal: Console::SUNOS,
                                        transcript_limit: limit) do |c|
        c.expect(/# /, timeout: time_bound(2))
        :done
      end
    rescue Console::TranscriptFull => e
      error = e
    end
    guest_thread.join
    if expected == :none
      check("Console.open returns the block's value", value == :done && error.nil?)
    else
      check("Console.open raises TranscriptFull after a block that went " \
            "past the cap", !error.nil? && value.nil?, value.inspect)
    end
  end
  server.close

  error = raised(Console::Error) do
    Console.open(File.join(dir, "missing.sock"), transcript: StringIO.new,
                                                 terminal: Console::SUNOS)
  end
  check("Console.open names a socket it cannot reach",
        error&.message&.include?("missing.sock: No such file"), error&.message)
end

finish("test-console")

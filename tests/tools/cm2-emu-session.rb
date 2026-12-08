#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Sessions of "cm2-emu serve", end to end: this script is both the front
# end on descriptor 3 and the program on descriptor 4, speaking felink
# and the control channel from a script (design-frontend.md 5.9, 6.5,
# 7.1), and then replays the recordings serve wrote with "cm2-emu
# replay". Run by tests/tools/cm2-emu.sh as
#
#     ruby tests/tools/cm2-emu-session.rb CM2_EMU CONFIG SCRATCH_DIR
#
# The machine is the one CONFIG describes, a CM-2 with one FEBI unit at
# VME 0x800000 answering modifier 0x3d, whose window and quantum are
# read from "cm2-emu config", so the HELLO here is the one serve accepts.
# The instruction time is the front end's own, not the machine's: this
# synthetic client reports INSTRUCTION_NS, a sample rate of 64 ns, which
# serve takes as it is. Every read waits at most READ_TIMEOUT seconds,
# and the script kills the serve it started if it has not exited by
# then, so no case can hang the suite.
#
# Prints nothing and exits 0 when every check passes; otherwise names
# each failed check and exits 1.

require "socket"
require "timeout"
require_relative "../time-bounds"

READ_TIMEOUT = time_bound(20)
BUS_TIMEOUT_NS = 204_800
INSTRUCTION_NS = 64
START_NS = 5000

# Where a recording's header keeps the cost-model version and the front
# end's instruction time, each a little-endian u32.
HEADER_COST_MODEL = 48
HEADER_INSTRUCTION = 60

# The first cost-model version reserved for research builds, which no
# build of cm2's tree contains.
RESEARCH_VERSION_MIN = 1000

HELLO = 0x01
ACCESS = 0x02
YIELD = 0x03
BYE = 0x05
WRITE = 2
RESET = 4
REPLY = 0x82
DISCONNECT = 4
AM = 0x3d

if ARGV.size != 3
  warn "usage: ruby #{$PROGRAM_NAME} cm2-emu config scratch-dir"
  exit 1
end
TOOL, CONFIG, SCRATCH = ARGV

$failures = []

def check(condition, what)
  $failures << what unless condition
end

# Run a command without a shell; its standard output and exit status.
def run(*arguments)
  reader, writer = IO.pipe
  pid = Process.spawn([TOOL, "cm2-emu"], *arguments, out: writer,
                      err: writer, in: File::NULL)
  writer.close
  output = reader.read
  reader.close
  Process.wait(pid)
  [output, $?.exitstatus]
end

# The facts serve checks HELLO against, from "cm2-emu config".
def machine_facts
  output, status = run("config", "-c", CONFIG)
  abort "cm2-emu config failed: #{output}" unless status.zero?
  facts = {}
  output.each_line do |line|
    words = line.split
    case words[0]
    when "config-sha256" then facts[:hash] = words[1]
    when "felink-window"
      facts[:base] = Integer(words[1])
      facts[:size] = Integer(words[2])
      facts[:am_mask] = Integer(words[3])
    when "quantum-ns" then facts[:quantum] = Integer(words[1])
    end
  end
  facts
end

FACTS = machine_facts

# One serve process with its two sockets, the front end's and the
# program's ends of which this script holds.
class Serve
  attr_reader :felink, :control, :stderr_path

  # fds maps further descriptors serve inherits, such as -P's, to the IO
  # it gets on each; config is the configuration file serve builds from.
  def initialize(name, *options, fds: {}, config: CONFIG)
    @felink, felink_child = UNIXSocket.pair(:STREAM)
    @control, control_child = UNIXSocket.pair(:STREAM)
    @stderr_path = File.join(SCRATCH, "#{name}.err")
    @seq = 0
    @pid = Process.spawn([TOOL, "cm2-emu"], "serve", "-E",
                         BUS_TIMEOUT_NS.to_s, "-c", config, *options,
                         { 3 => felink_child, 4 => control_child,
                           in: File::NULL, out: File::NULL,
                           err: @stderr_path, close_others: true }.merge(fds))
    felink_child.close
    control_child.close
    @lines = +""
  end

  def frame(type, flags, payload)
    @seq += 1
    @felink.write(["VMER", type, flags, 16 + payload.bytesize, @seq].
      pack("a4CCvQ<") + payload)
  end

  def hello(quantum: FACTS[:quantum], start: START_NS)
    frame(HELLO, 0, [1, 1, INSTRUCTION_NS, FACTS[:am_mask], FACTS[:base],
                     FACTS[:size], BUS_TIMEOUT_NS, quantum,
                     start, "cm2-emu session test"].
      pack("vvVQ<VVQ<Q<Q<a48"))
  end

  def reset(stamp)
    frame(ACCESS, 0, [stamp, RESET, 0, 0, 0, 0, 0, 0].pack("Q<CCCCVVV"))
  end

  # A 32-bit write at offset in the window's first unit.
  def write(stamp, offset, data)
    frame(ACCESS, 0, [stamp, WRITE, 4, AM, 0, FACTS[:base] + offset, data,
                      0].pack("Q<CCCCVVV"))
  end

  def yield_at(stamp)
    frame(YIELD, 0, [stamp].pack("Q<"))
  end

  def bye(final)
    frame(BYE, 0, [final].pack("Q<"))
  end

  # The machine's next frame: its type, sequence number and payload;
  # :end_of_file when felink ends before a frame begins, nil when no
  # whole frame arrives within READ_TIMEOUT seconds.
  def read_frame
    header = read_exactly(@felink, 16)
    return header unless header.is_a?(String)

    magic, type, _flags, length, seq = header.unpack("a4CCvQ<")
    return nil unless magic == "VMER" && length >= 16

    payload = read_exactly(@felink, length - 16)
    payload && [type, seq, payload]
  end

  # The control channel's next line, without its line feed.
  def read_line
    Timeout.timeout(READ_TIMEOUT) do
      until (newline = @lines.index("\n"))
        chunk = @control.readpartial(4096)
        @lines << chunk
      end
      @lines.slice!(0..newline).chomp
    end
  rescue EOFError, Timeout::Error, SystemCallError
    nil
  end

  # Every line until the channel closes.
  def read_lines
    lines = []
    while (line = read_line)
      lines << line
    end
    lines
  end

  def send_request(line)
    @control.write("#{line}\n")
  end

  # The exit status, after closing this script's ends; serve is killed
  # if it has not exited within READ_TIMEOUT seconds.
  def finish
    Timeout.timeout(READ_TIMEOUT) { Process.wait(@pid) }
    status = $?.exitstatus
    [@felink, @control].each { |io| io.close unless io.closed? }
    status
  rescue Timeout::Error
    Process.kill("KILL", @pid)
    Process.wait(@pid)
    nil
  end

  private

  # count bytes, :end_of_file if io ends before the first, nil otherwise.
  def read_exactly(io, count)
    data = +"".b
    Timeout.timeout(READ_TIMEOUT) do
      data << io.readpartial(count - data.bytesize) while data.bytesize < count
      data
    end
  rescue EOFError
    data.empty? ? :end_of_file : nil
  rescue Timeout::Error, SystemCallError
    nil
  end
end

# "ended"'s STORE: each sequencer's digest, joined by commas, one to four.
STORE_WORD = /[0-9a-f]{64}(?:,[0-9a-f]{64}){0,3}/.freeze
STORE_LIST = /\A#{STORE_WORD}\z/.freeze

# A REPLY payload's completion time and status (design-frontend.md 5.2).
def reply_fields(payload)
  completion, status = payload.unpack("Q<C")
  [completion, status]
end

# A whole session: HELLO, the RESET, BYE. The reports come in their
# order: the version, ready with the configuration hash, ended exit with
# no code, the store digest and no text, any warnings, end with BYE's
# clock and a clean clock; serve exits 0, and the recording replays,
# alone, with the configuration given as a cross-check, and with no fast
# paths. The recording is the only file serve leaves in its directory,
# only its owner may read or write it (mode 0600), and its header holds
# the instruction time the client's HELLO reported.
def exit_session
  directory = File.join(SCRATCH, "exit")
  Dir.mkdir(directory)
  recording = File.join(directory, "exit.rec")
  serve = Serve.new("exit", "-o", recording)
  check(serve.read_line == "cm2-control 1", "exit: the version line")
  check(serve.read_line == "ready #{FACTS[:hash]} none", "exit: ready")
  serve.hello
  type, seq, payload = serve.read_frame
  check(type == 0x81 && seq == 1 && payload&.getbyte(4)&.zero?,
        "exit: HELLO accepted")
  serve.reset(START_NS)
  type, seq, = serve.read_frame
  check(type == REPLY && seq == 2, "exit: the RESET answered")
  serve.bye(START_NS)
  lines = serve.read_lines
  ended = lines.shift.to_s.split
  check(ended.size == 5 && ended[0..2] == %w[ended exit none] &&
        ended[3].match?(STORE_LIST) && ended[4] == "none",
        "exit: ended, #{ended.inspect}")
  check(lines.last == "end #{START_NS} clean", "exit: end, #{lines.inspect}")
  check(lines[0...-1].all? { |line| line.start_with?("warning ") },
        "exit: only warnings between ended and end, #{lines.inspect}")
  check(serve.finish.zero?, "exit: serve's exit status")
  check(Dir.children(directory) == ["exit.rec"],
        "exit: the directory holds #{Dir.children(directory).inspect}")
  mode = File.stat(recording).mode & 0o777
  check(mode == 0o600, format("exit: the recording's mode is %o", mode))
  instruction_ns = File.binread(recording, 4, HEADER_INSTRUCTION)&.unpack1("V")
  check(instruction_ns == INSTRUCTION_NS,
        "exit: the recording's header holds the client's instruction time, " \
        "#{instruction_ns.inspect}")

  output, status = run("replay", recording)
  check(status.zero? && output.empty?, "exit: replay, #{output}")
  output, status = run("replay", "-c", CONFIG, recording)
  check(status.zero? && output.empty?, "exit: replay -c, #{output}")
  output, status = run("replay", "-F", recording)
  check(status.zero? && output.empty?, "exit: replay -F, #{output}")
  output, status = run("replay", "-n", "array-packed", "-n", "fe-posting",
                       recording)
  check(status.zero? && output.empty?, "exit: replay -n, #{output}")
  # A header naming cost model 0, which is no version, a version this
  # build lacks, or a research version, which no build of cm2's tree
  # contains, is refused before anything is replayed, naming it.
  [[0, "cost model 0 is no version"], [99, "99"],
   [RESEARCH_VERSION_MIN, RESEARCH_VERSION_MIN.to_s]].each do |version, text|
    patched = File.join(directory, "cost-model-#{version}.rec")
    bytes = File.binread(recording)
    bytes[HEADER_COST_MODEL, 4] = [version].pack("V")
    File.binwrite(patched, bytes)
    output, status = run("replay", patched)
    check(status == 1 && output.include?(text),
          "exit: replay of cost model #{version}, #{output}")
  end
  other = File.join(SCRATCH, "other.conf")
  File.write(other, File.read(CONFIG).sub(/^processors\s+\d+/, "processors 16384").
    sub(/^sequencers\s+\d+/, "sequencers 2"))
  output, status = run("replay", "-c", other, recording)
  check(status == 1 && output.include?("the recording was made with " \
                                       "configuration hash #{FACTS[:hash]}"),
        "exit: replay with another configuration, #{output}")
end

# "end" before HELLO: no stream, felink shut down without an answer,
# ended not-begun, end with no clock, exit status 1. serve writes the
# recording under a name of its own until a session begins, so nothing
# is at the -o path after "ready"; a file another program puts there is
# not serve's and stays, and serve removes its own file, which holds no
# stream, leaving nothing else in the directory.
def end_before_hello
  directory = File.join(SCRATCH, "not-begun")
  Dir.mkdir(directory)
  recording = File.join(directory, "not-begun.rec")
  serve = Serve.new("not-begun", "-o", recording)
  serve.read_line
  serve.read_line
  check(!File.exist?(recording), "not-begun: a file at -o after ready")
  File.write(recording, "another program's\n")
  serve.send_request("end")
  check(serve.read_frame == :end_of_file, "not-begun: felink answered")
  lines = serve.read_lines
  check(lines.first&.match?(/\Aended not-begun none (?:none|#{STORE_WORD}) none\z/),
        "not-begun: ended, #{lines.inspect}")
  check(lines.last == "end none unclean", "not-begun: end, #{lines.inspect}")
  check(serve.finish == 1, "not-begun: serve's exit status")
  check(Dir.children(directory) == ["not-begun.rec"] &&
        File.read(recording) == "another program's\n",
        "not-begun: the directory holds #{Dir.children(directory).inspect}")
end

# A file put at the -o path before the session begins: the session runs,
# but the recording cannot take a name that is not free, so it keeps
# serve's own name beside it, which standard error gives whole; the other file
# is left as it was, and the recording replays.
def recording_name_taken
  directory = File.join(SCRATCH, "taken")
  Dir.mkdir(directory)
  recording = File.join(directory, "taken.rec")
  serve = Serve.new("taken", "-o", recording)
  serve.read_line
  serve.read_line
  File.write(recording, "another program's\n")
  serve.hello
  serve.read_frame
  serve.reset(START_NS)
  serve.read_frame
  serve.bye(START_NS)
  serve.read_lines
  check(serve.finish&.zero?, "taken: serve's exit status")
  kept = Dir.children(directory) - ["taken.rec"]
  check(File.read(recording) == "another program's\n" && kept.size == 1 &&
        kept[0].start_with?("taken.rec."),
        "taken: the directory holds #{Dir.children(directory).inspect}")
  return unless kept.size == 1

  kept_path = File.join(directory, kept[0])
  check(File.file?(kept_path) &&
        File.read(serve.stderr_path).include?("the recording keeps the " \
                                              "name '#{kept_path}'"),
        "taken: standard error, #{File.read(serve.stderr_path)}")

  output, status = run("replay", File.join(directory, kept[0]))
  check(status&.zero? && output.empty?, "taken: replay, #{output}")
end

# An -o path that is taken when serve starts is refused before "ready",
# and the file there is left as it was.
def recording_exists
  recording = File.join(SCRATCH, "exists.rec")
  File.write(recording, "another program's\n")
  serve = Serve.new("exists", "-o", recording)
  lines = serve.read_lines
  check(lines == ["cm2-control 1"], "exists: the reports, #{lines.inspect}")
  check(serve.finish == 1, "exists: serve's exit status")
  check(File.read(recording) == "another program's\n" &&
        File.read(serve.stderr_path).include?("File exists"),
        "exists: #{File.read(serve.stderr_path)}")
end

# A HELLO with another quantum: refused with status 2 naming field 48
# (cm2-qemu docs/interop/vme-remote.rst, HELLO_REPLY), the field and both values in ended,
# exit status 1.
def refused_hello
  serve = Serve.new("refused")
  serve.read_line
  serve.read_line
  serve.hello(quantum: FACTS[:quantum] + 1)
  type, _seq, payload = serve.read_frame
  check(type == 0x81 && payload&.getbyte(4) == 2 && payload&.getbyte(5) == 48,
        "refused: status 2, field 48")
  lines = serve.read_lines
  text = "HELLO refused with status 2, field 48: quantum_ns: front end " \
         "#{FACTS[:quantum] + 1}, machine #{FACTS[:quantum]}"
  check(lines.first.to_s.end_with?(" #{text.gsub(' ', '\x20')}"),
        "refused: ended, #{lines.inspect}")
  check(serve.finish == 1, "refused: serve's exit status")
end

# A misplaced request once the stream has begun ("pause", which a serve
# without -O cannot honor): its first bytes on standard error, the run
# ended as interrupted with that cause, the next frame answered
# DISCONNECT, and BYE still sets a clean clock.
def misplaced_request
  serve = Serve.new("misplaced")
  serve.read_line
  serve.read_line
  serve.hello
  serve.read_frame
  serve.send_request("pause")
  ended = serve.read_line.to_s
  check(ended.match?(/\Aended interrupted none \S+ malformed\\x20control\\x20request\z/),
        "misplaced: ended, #{ended}")
  serve.reset(START_NS)
  type, seq, payload = serve.read_frame
  check(type == REPLY && seq == 2 && payload &&
        reply_fields(payload)[1] == DISCONNECT,
        "misplaced: the RESET answered DISCONNECT")
  serve.bye(START_NS)
  lines = serve.read_lines
  check(lines.last == "end #{START_NS} clean", "misplaced: end, #{lines.inspect}")
  check(File.read(serve.stderr_path).include?("malformed control request: pause"),
        "misplaced: standard error names the request")
  check(serve.finish == 1, "misplaced: serve's exit status")
end

# The FEBI's registers (design-febi.md 6.1) and the words the loader
# writes to them (src/core/boot.c): the CSR's set-up word, R0's routing
# of every core to host 0, the reset pulse, the halted state and RUN.
FEBI_CSR = 0x0000
FEBI_NEXUS_R0 = 0x1000
FEBI_UCSR0 = 0x1800
FEBI_UCCSA = 0x2400
FEBI_UCCSD = 0x2800
CSR_SETUP = 0x001a00b2
RESET_PULSE = [0x1ce, 0x1cf, 0x1ce].freeze
UCSR0_HALTED = 0x1c8
UCSR0_RUN = 0x1c1
UNKNOWN_MICROWORD = [0x0bad0001, 0x0bad0002, 0x0bad0003, 0x0bad0004].freeze

# Through serve's felink, after HELLO, from time last: set up the board,
# halt the core, write microword, which no image holds, at the store's
# last address, 65,535, and start the core, each write stamped at the
# last completion. The core runs from address 0, whose word stays zero,
# so the run goes on: a yield after it is answered OK. Returns the last
# completion.
def start_core(serve, name, last: START_NS, microword: UNKNOWN_MICROWORD)
  ucsr0 = ->(words) { words.map { |word| [FEBI_UCSR0, word] } }
  writes = [[FEBI_CSR, CSR_SETUP], [FEBI_NEXUS_R0, 0]] +
           ucsr0.call(RESET_PULSE + [UCSR0_HALTED]) + [[FEBI_UCCSA, 0xffff]] +
           microword.map { |word| [FEBI_UCCSD, word] } +
           ucsr0.call(RESET_PULSE + [UCSR0_RUN])
  writes.each do |offset, data|
    serve.write(last, offset, data)
    _type, _seq, payload = serve.read_frame
    completion, status = payload.is_a?(String) ? reply_fields(payload) : [last, nil]
    check(status&.zero?, format("%s: the write of 0x%08x to 0x%04x, " \
                                "status %p", name, data, offset, status))
    last = completion
  end
  last
end

# A sequencer started on a control store the known-contents table lacks
# draws a warning, which reaches the program as a "warning" report after
# "ended" and before "end" (design-frontend.md 5.9, 11.2): a yield after
# start_core() lets the core run its first slot, which identifies the
# store.
def warning_report
  serve = Serve.new("warning")
  serve.read_line
  serve.read_line
  serve.hello
  serve.read_frame
  last = start_core(serve, "warning")
  serve.yield_at(last + FACTS[:quantum])
  _type, _seq, payload = serve.read_frame
  last = reply_fields(payload)[0] if payload.is_a?(String)
  serve.bye(last)
  lines = serve.read_lines
  warnings = lines.select { |line| line.start_with?("warning ") }
  check(lines.first.to_s.start_with?("ended ") &&
        lines.last.to_s.start_with?("end ") &&
        warnings.any? { |line| line.include?('known-contents\x20table') },
        "warning: the reports, #{lines.inspect}")
  serve.finish
end

# More warnings than the log keeps: 66 stores, each started and run for
# a quantum, draw 66 warnings; the 64 kept become reports, and one more
# report says that 2 were not kept (design-frontend.md 5.9).
def warnings_not_kept
  serve = Serve.new("not-kept")
  serve.read_line
  serve.read_line
  serve.hello
  serve.read_frame
  last = START_NS
  66.times do |i|
    last = start_core(serve, "not-kept", last: last,
                      microword: UNKNOWN_MICROWORD.map { |word| word + (i << 16) })
    serve.yield_at(last + FACTS[:quantum])
    _type, _seq, payload = serve.read_frame
    completion, status = payload.is_a?(String) ? reply_fields(payload) : [last, nil]
    check(status&.zero?, "not-kept: yield #{i} answered #{status.inspect}")
    last = completion
    break unless status&.zero?
  end
  serve.bye(last)
  lines = serve.read_lines
  warnings = lines.select { |line| line.start_with?("warning ") }
  check(warnings.size == 65 && warnings.last == 'warning 2\x20more\x20warnings\x20not\x20kept',
        "not-kept: #{warnings.size} warning reports, the last #{warnings.last.inspect}")
  check(serve.finish&.zero?, "not-kept: serve's exit status")
end

# A run that -M microcycles=N stops: the core started by start_core()
# runs out of microcycles in the first yield, which is answered with
# DISCONNECT and "ended stop"; the recording carries the limit, and
# replay, which builds the machine with it, reaches the same stop.
def budget_stop_replays
  recording = File.join(SCRATCH, "budget.rec")
  serve = Serve.new("budget", "-M", "microcycles=100", "-o", recording)
  serve.read_line
  serve.read_line
  serve.hello
  serve.read_frame
  last = start_core(serve, "budget")
  serve.yield_at(last + FACTS[:quantum])
  _type, _seq, payload = serve.read_frame
  completion, status = payload.is_a?(String) ? reply_fields(payload) : [nil, nil]
  check(status == DISCONNECT, "budget: the yield answered #{status.inspect}")
  ended = serve.read_line.to_s
  check(ended.start_with?("ended stop "), "budget: ended, #{ended}")
  serve.bye(completion || last)
  serve.read_lines
  check(serve.finish == 1, "budget: serve's exit status")
  ["", "-F"].each do |flag|
    output, status = run("replay", *[flag].reject(&:empty?), recording)
    check(status&.zero? && output.empty?, "budget: replay #{flag}, #{output}")
  end
end

# The CSR's set-up word with the input-empty enable (design-febi.md 9.1).
CSR_SETUP_INPUT_EMPTY = CSR_SETUP | 0x100

# A run that serve -I stops: the set-up word with the input-empty enable
# makes the unit request level 3, which rests on an inference the record
# lacks, so collecting the levels for the write's reply is a strict stop,
# answered DISCONNECT. The recording carries the strict switch, and
# replay, which builds the machine with it, reaches the same stop.
def strict_stop_replays
  recording = File.join(SCRATCH, "strict.rec")
  serve = Serve.new("strict", "-I", "-o", recording)
  serve.read_line
  serve.read_line
  serve.hello
  serve.read_frame
  serve.reset(START_NS)
  serve.read_frame
  serve.yield_at(START_NS + FACTS[:quantum])
  _type, _seq, payload = serve.read_frame
  last = payload.is_a?(String) ? reply_fields(payload)[0] : START_NS
  serve.write(last, FEBI_CSR, CSR_SETUP_INPUT_EMPTY)
  _type, _seq, payload = serve.read_frame
  status = payload.is_a?(String) ? reply_fields(payload)[1] : nil
  check(status == DISCONNECT, "strict: the write answered #{status.inspect}")
  ended = serve.read_line.to_s
  check(ended.start_with?("ended stop "), "strict: ended, #{ended}")
  serve.bye(last)
  serve.read_lines
  check(serve.finish == 1, "strict: serve's exit status")
  ["", "-F"].each do |flag|
    output, status = run("replay", *[flag].reject(&:empty?), recording)
    check(status&.zero? && output.empty?, "strict: replay #{flag}, #{output}")
  end
end

# A trace allowance of 0 stops the run as HELLO begins its stream
# (design-frontend.md 6.5): "ended" names the stop with its code and its
# explanation, whatever ends the session after it, end of file or BYE.
def stop_inside_hello
  [:end_of_file, :bye].each do |how|
    serve = Serve.new("hello-stop-#{how}", "-M", "trace-bytes=0")
    serve.read_line
    serve.read_line
    serve.hello
    type, _seq, = serve.read_frame
    check(type == 0x81, "hello-stop (#{how}): HELLO answered")
    if how == :bye
      serve.bye(START_NS)
    else
      serve.felink.close_write
    end
    ended = serve.read_line.to_s.split
    text = ended[4].to_s
    check(ended.size == 5 && ended[0..1] == %w[ended stop] &&
          ended[2].match?(/\A\d+\z/) && text.include?("trace") &&
          !text.include?("BYE") && !text.include?("end\\x20of\\x20file"),
          "hello-stop (#{how}): ended, #{ended.inspect}")
    serve.read_lines
    check(serve.finish == 1, "hello-stop (#{how}): serve's exit status")
  end
end

# With -U 1, one "time" report comes when the front end's clock first
# reaches a whole second, and none before. Two sockets read from outside
# give no order between them, so where the report lands among the
# replies, before the reply of the frame that made it due, is pinned by
# the session's own tests, which stand between the session and its
# sockets (tests/test_felink_session.c).
def time_report
  serve = Serve.new("time", "-U", "1")
  serve.read_line
  serve.read_line
  quantum = FACTS[:quantum]
  start = 1_000_000_000 - 2 * quantum
  serve.hello(start: start)
  serve.read_frame
  serve.yield_at(start + quantum)
  serve.read_frame
  serve.yield_at(start + 2 * quantum)
  _type, _seq, payload = serve.read_frame
  check(payload.is_a?(String) && reply_fields(payload)[0] == start + 2 * quantum,
        "time: the second yield answered")
  serve.bye(start + 2 * quantum)
  lines = serve.read_lines
  check(lines[0] == "time 1000000000" &&
        lines[1].to_s.start_with?("ended exit "),
        "time: the reports, #{lines.inspect}")
  check(serve.finish&.zero?, "time: serve's exit status")
end

# Run a command without a shell, as run() does, killing it if it has not
# exited within READ_TIMEOUT seconds; its output and exit status, nil
# for one that was killed.
def run_bounded(*arguments)
  reader, writer = IO.pipe
  pid = Process.spawn([TOOL, "cm2-emu"], *arguments, out: writer,
                      err: writer, in: File::NULL)
  writer.close
  Timeout.timeout(READ_TIMEOUT) { Process.wait(pid) }
  [reader.read, $?.exitstatus]
rescue Timeout::Error
  Process.kill("KILL", pid)
  Process.wait(pid)
  [reader.read, nil]
ensure
  reader.close
end

# A FIFO given as the recording, or a symbolic link to one, is refused at
# once as not a regular file: replay never waits for a writer to open it.
def replay_refuses_fifos
  fifo = File.join(SCRATCH, "fifo.rec")
  link = File.join(SCRATCH, "fifo-link.rec")
  File.mkfifo(fifo)
  File.symlink(fifo, link)
  [fifo, link].each do |path|
    output, status = run_bounded("replay", path)
    check(status == 1 && output.include?("not a regular file"),
          "replay of #{File.basename(path)}: #{status.inspect} #{output}")
  end
end

# serve with fd3 and fd4 as its descriptors 3 and 4: its exit status and
# standard error.
def serve_on(name, fd3, fd4, *options, fds: {})
  err = File.join(SCRATCH, "#{name}.err")
  pid = Process.spawn([TOOL, "cm2-emu"], "serve", "-E", BUS_TIMEOUT_NS.to_s,
                      "-c", CONFIG, *options,
                      { 3 => fd3, 4 => fd4, in: File::NULL, out: File::NULL,
                        err: err, close_others: true }.merge(fds))
  Timeout.timeout(READ_TIMEOUT) { Process.wait(pid) }
  [$?.exitstatus, File.read(err)]
rescue Timeout::Error
  Process.kill("KILL", pid)
  Process.wait(pid)
  [nil, ""]
end

# Descriptor 4 that is not a stream socket of its own, beside a good
# descriptor 3: a file, a datagram socket, or descriptor 3's own socket.
# serve refuses before it writes anything to either.
def bad_control_descriptors
  felink, felink_child = UNIXSocket.pair(:STREAM)
  file = File.open(File.join(SCRATCH, "not-a-socket"), "w")
  datagram, datagram_child = UNIXSocket.pair(:DGRAM)
  [["file", file, "control channel: "],
   ["datagram", datagram_child, "control channel: "],
   ["same", felink_child, "descriptors 3 and 4 are the same socket"]].each do |name, fd4, text|
    status, err = serve_on("bad-#{name}", felink_child, fd4)
    check(status == 1 && err.include?(text), "bad fd 4 (#{name}): #{status} #{err}")
  end
  felink_child.close
  check(felink.read_nonblock(1, exception: false).nil?,
        "bad fd 4: felink was written")
ensure
  [felink, file, datagram, datagram_child].each { |io| io.close unless io.nil? || io.closed? }
end

# The front panel's messages, read from the viewer's end until end of file,
# each [type, sequence, payload]; :torn for a message cut short or with a
# wrong magic or version, :timeout if end of file does not come within
# READ_TIMEOUT seconds.
def panel_messages(viewer)
  messages = []
  Timeout.timeout(READ_TIMEOUT) do
    while (header = viewer.read(16))
      magic, version, type, length, sequence = header.unpack("a4vvVV")
      payload = header.bytesize == 16 ? viewer.read(length) : nil
      payload = +"" if length.zero? && header.bytesize == 16
      unless magic == "CM2P" && version == 2 && payload&.bytesize == length
        messages << :torn
        break
      end
      messages << [type, sequence, payload]
    end
  end
  messages
rescue Timeout::Error
  messages << :timeout
end

PANEL_HELLO = 1
PANEL_FRAME = 2
PANEL_STATE = 3
PANEL_CATALOGUE = 4
PANEL_STATS = 5

# A run's whole channel: HELLO naming the configuration (its model and
# chip values, its processors and hash, the paced flag, no symbol file,
# the title CM-2 and the configuration's text, which names the
# processors), the CATALOGUE, the first STATE running, consecutive
# sequence numbers from 0, and at the end a held frame of every light,
# the final STATS and the final STATE with reason.
def check_panel_channel(name, messages, paced:, state:, reason:)
  config = File.read(CONFIG)
  processors = Integer(config[/^processors\s+(\d+)/, 1])
  lights = processors / 16
  check(messages.none? { |m| m.is_a?(Symbol) } && messages.size >= 6,
        "#{name}: the channel, #{messages.map { |m| m.is_a?(Symbol) ? m : m[0] }.inspect}")
  return unless messages.none? { |m| m.is_a?(Symbol) } && messages.size >= 6

  check(messages.each_with_index.all? { |m, i| m[1] == i },
        "#{name}: sequence numbers")
  type, _seq, hello = messages[0]
  check(type == PANEL_HELLO && hello.bytesize == 1184 &&
        hello[0, 16].delete("\0") == config[/^model\s+(\S+)/, 1] &&
        hello[16, 16].delete("\0") == config[/^chip\s+(\S+)/, 1] &&
        hello[32, 4].unpack1("V") == processors &&
        hello[44, 4].unpack1("V") == lights &&
        hello[64, 4].unpack1("V") == (paced ? 1 : 0) &&
        hello[68, 32].unpack1("H*") == FACTS[:hash] &&
        hello[104, 16].delete("\0") == "CM-2" &&
        hello[120, 32].count("\0") == 32 &&
        hello[152, 1024].delete("\0").lines.include?("processors #{processors}\n"),
        "#{name}: HELLO")
  type, _seq, catalogue = messages[1]
  check(type == PANEL_CATALOGUE &&
        catalogue.bytesize == 8 + (72 * catalogue.unpack1("V")),
        "#{name}: the CATALOGUE")
  type, _seq, first = messages[2]
  check(type == PANEL_STATE && first.unpack1("V") == 1 &&
        first[8, 64].delete("\0").empty?, "#{name}: the first STATE")
  type, _seq, held = messages[-3]
  check(type == PANEL_FRAME && held.bytesize == 32 + lights &&
        held[8, 8].unpack1("Q<").zero? && held[24, 4].unpack1("V") == 1,
        "#{name}: the final frame")
  type, _seq, final = messages[-2]
  check(type == PANEL_STATS && final.bytesize == 32 + (8 * final[24, 4].unpack1("V")),
        "#{name}: the final STATS")
  type, _seq, last = messages[-1]
  check(type == PANEL_STATE && last.unpack1("V") == state &&
        last[8, 64].delete("\0") == reason,
        "#{name}: the final STATE, #{last&.unpack("Va4Z64").inspect}")
end

# A command run with a socket pair's other end on descriptor 5, the
# viewer's end read in a thread so that a full channel never holds it:
# its output, exit status and the channel's messages.
def run_with_viewer(*arguments)
  viewer, viewer_child = UNIXSocket.pair(:STREAM)
  reader = Thread.new { panel_messages(viewer) }
  output_reader, output_writer = IO.pipe
  pid = Process.spawn([TOOL, "cm2-emu"], *arguments, out: output_writer,
                      err: output_writer, in: File::NULL, 5 => viewer_child)
  output_writer.close
  viewer_child.close
  output = output_reader.read
  Process.wait(pid)
  [output, $?.exitstatus, reader.value]
ensure
  [viewer, output_reader].each { |io| io.close unless io.nil? || io.closed? }
end

# serve -P 5 -R: the channel carries HELLO and the first STATE, and once
# the session has ended, the final frame and STATE "ended exit"; serve
# exits 0 as without the panel. replay -P 5 of the recording writes the
# same channel, unpaced; with -R too it still matches.
def panel_session
  recording = File.join(SCRATCH, "panel.rec")
  viewer, viewer_child = UNIXSocket.pair(:STREAM)
  reader = Thread.new { panel_messages(viewer) }
  serve = Serve.new("panel", "-P", "5", "-R", "-o", recording,
                    fds: { 5 => viewer_child })
  viewer_child.close
  check(serve.read_line == "cm2-control 1", "panel: the version line")
  check(serve.read_line == "ready #{FACTS[:hash]} none", "panel: ready")
  serve.hello
  serve.read_frame
  serve.reset(START_NS)
  serve.read_frame
  serve.bye(START_NS)
  lines = serve.read_lines
  check(lines.last == "end #{START_NS} clean", "panel: end, #{lines.inspect}")
  check(serve.finish&.zero?, "panel: serve's exit status")
  check_panel_channel("panel: serve", reader.value, paced: true,
                      state: 3, reason: "exit")
  viewer.close

  [[], ["-R"]].each do |flags|
    output, status, messages = run_with_viewer("replay", "-P", "5", *flags,
                                               recording)
    check(status&.zero? && output.empty?, "panel: replay #{flags.inspect}, #{output}")
    check_panel_channel("panel: replay #{flags.inspect}", messages,
                        paced: !flags.empty?, state: 3, reason: "exit")
  end
end

# -P refuses descriptors below 5, and a descriptor that is not an open
# stream socket makes serve and replay refuse to start, serve before
# "ready", with the panel's diagnostic on standard error. serve refuses
# -P's descriptor when it is descriptor 3's or 4's socket under another
# number, before it writes anything.
def panel_refusals
  output, status = run("serve", "-E", BUS_TIMEOUT_NS.to_s, "-c", CONFIG,
                       "-P", "4")
  check(status == 1 && output.include?("-P fd"), "panel: -P 4, #{output}")
  file = File.open(File.join(SCRATCH, "panel-not-a-socket"), "w")
  serve = Serve.new("panel-file", "-P", "5", fds: { 5 => file })
  lines = serve.read_lines
  check(lines == ["cm2-control 1"], "panel: serve -P file, #{lines.inspect}")
  check(serve.finish == 1 && File.read(serve.stderr_path).include?("panel: -P 5"),
        "panel: serve -P file, #{File.read(serve.stderr_path)}")
  file.close
  output, status = run("replay", "-P", "5", File.join(SCRATCH, "panel.rec"))
  check(status == 1 && output.include?("panel: -P 5"),
        "panel: replay -P with no descriptor 5, #{output}")

  felink, felink_child = UNIXSocket.pair(:STREAM)
  control, control_child = UNIXSocket.pair(:STREAM)
  [[3, felink_child], [4, control_child]].each do |number, child|
    status, err = serve_on("panel-same-#{number}", felink_child,
                           control_child, "-P", "5", fds: { 5 => child })
    check(status == 1 &&
          err.include?("-P 5 is the same socket as descriptor 3 or 4") &&
          IO.select([control], nil, nil, 0).nil?,
          "panel: -P 5 on descriptor #{number}'s socket, #{status} #{err}")
  end
  [felink, felink_child, control, control_child].each(&:close)
end

# The picture of a framebuffer's monitor at power-up: the high-resolution
# size and every pixel black, as a binary PPM.
BLACK_PICTURE = "P6\n1280\n1024\n255\n".b + ("\0" * (1280 * 1024 * 3)).b

# CONFIG's machine with a framebuffer at backplane 1, number 1.
def framebuffer_config(directory)
  config = File.join(directory, "framebuffer.conf")
  text = File.read(CONFIG)
  abort "#{CONFIG} names no \"io none\"" unless text.match?(/^io\s+none$/)
  File.write(config, text.sub(/^io\s+none$/, "io\t\t\tframebuffer:1:1"))
  config
end

# -G: a session of serve on a machine with a framebuffer writes the
# picture when the run ends, before "end", into a new file of mode 0600;
# the recording's replay writes the same bytes; and both commands exit 0.
def picture_session
  directory = File.join(SCRATCH, "picture")
  Dir.mkdir(directory)
  config = framebuffer_config(directory)
  recording = File.join(directory, "picture.rec")
  picture = File.join(directory, "serve.ppm")
  serve = Serve.new("picture", "-o", recording, "-G", picture, config: config)
  check(serve.read_line == "cm2-control 1", "picture: the version line")
  check(serve.read_line.to_s.start_with?("ready "), "picture: ready")
  serve.hello
  type, = serve.read_frame
  check(type == 0x81, "picture: HELLO accepted")
  serve.reset(START_NS)
  type, = serve.read_frame
  check(type == REPLY, "picture: the RESET answered")
  serve.bye(START_NS)
  lines = []
  written_before_end = nil
  while (line = serve.read_line)
    written_before_end = File.exist?(picture) if line.start_with?("end ")
    lines << line
  end
  check(lines.last == "end #{START_NS} clean", "picture: end, #{lines.inspect}")
  check(written_before_end == true, "picture: no picture when serve reported end")
  check(serve.finish.zero?,
        "picture: serve's exit status, #{File.read(serve.stderr_path)}")
  check(File.exist?(picture) && File.binread(picture) == BLACK_PICTURE,
        "picture: serve's picture is not the black power-up picture")
  mode = File.exist?(picture) ? File.stat(picture).mode & 0o777 : 0
  check(mode == 0o600, format("picture: the picture's mode is %o", mode))

  replayed = File.join(directory, "replay.ppm")
  output, status = run("replay", "-G", replayed, recording)
  check(status.zero? && output.empty?, "picture: replay -G, #{output}")
  check(File.exist?(replayed) && File.binread(replayed) == BLACK_PICTURE,
        "picture: replay's picture is not serve's")
end

# -G is refused before anything is built: on a machine without a
# framebuffer, for a path that exists, which is left as it was, and for
# an empty path. A picture that cannot be written in full exits 1, names
# the path and the reason, and leaves no file: replay under a file-size
# limit below the picture's, with SIGXFSZ ignored so that the write fails
# with EFBIG instead of killing the process.
def picture_refusals
  directory = File.join(SCRATCH, "picture-refusals")
  Dir.mkdir(directory)
  config = framebuffer_config(directory)
  unwritten = File.join(directory, "unwritten.ppm")

  serve = Serve.new("picture-none", "-G", unwritten)
  lines = serve.read_lines
  err = File.read(serve.stderr_path)
  check(lines == ["cm2-control 1"] && serve.finish == 1 &&
        err.include?("-G: the machine has no framebuffer"),
        "picture: serve -G without a framebuffer, #{lines.inspect} #{err}")
  output, status = run("replay", "-G", unwritten,
                       File.join(SCRATCH, "exit", "exit.rec"))
  check(status == 1 && output.include?("-G: the machine has no framebuffer"),
        "picture: replay -G without a framebuffer, #{output}")

  taken = File.join(directory, "taken.ppm")
  File.write(taken, "another program's")
  serve = Serve.new("picture-taken", "-G", taken, config: config)
  lines = serve.read_lines
  err = File.read(serve.stderr_path)
  check(lines == ["cm2-control 1"] && serve.finish == 1 &&
        err.include?("File exists") &&
        File.read(taken) == "another program's",
        "picture: serve -G of a path that exists, #{lines.inspect} #{err}")

  output, status = run("replay", "-G", "", File.join(SCRATCH, "picture",
                                                       "picture.rec"))
  check(status != 0 && output.include?("the picture's path is empty"),
        "picture: replay -G with an empty path, #{output}")
  output, status = run("replay", "-G", taken, File.join(SCRATCH, "picture",
                                                          "picture.rec"))
  check(status == 1 && output.include?("File exists") &&
        File.read(taken) == "another program's",
        "picture: replay -G of a path that exists, #{output}")

  previous = trap("XFSZ", "IGNORE")
  reader, writer = IO.pipe
  pid = Process.spawn([TOOL, "cm2-emu"], "replay", "-G", unwritten,
                      File.join(SCRATCH, "picture", "picture.rec"),
                      out: writer, err: writer, in: File::NULL,
                      rlimit_fsize: 4096)
  writer.close
  output = reader.read
  reader.close
  Process.wait(pid)
  trap("XFSZ", previous)
  check($?.exitstatus == 1 && output.include?("File too large") &&
        output.include?("unwritten.ppm") && !File.exist?(unwritten),
        "picture: a picture that cannot be written, #{output}")
end

# A symbol file of two routines, written here; the known-file table
# lacks it.
SYMBOLS_TEXT = "(LOOP 0 7 0 0 256 511 0 0 256 511)\n" \
               "(EXIT 0 8 0 0 0 0 0 0 0 0)\n"

# -y gives the panel a symbol file, read and checked before "ready" or the
# first record. One that is missing or does not parse is refused, the
# message naming no path; one the table lacks draws the warning naming
# its SHA-256 and HELLO carries it as given, unknown, with its hash, and
# serve's strict switch refuses it; -y without -P is a usage error.
def panel_symbols
  require "digest"
  good = File.join(SCRATCH, "symbols-good.mis")
  File.write(good, SYMBOLS_TEXT)
  garbled = File.join(SCRATCH, "symbols-garbled.mis")
  File.write(garbled, "garbage\n")
  missing = File.join(SCRATCH, "symbols-missing.mis")
  sha256 = Digest::SHA256.hexdigest(SYMBOLS_TEXT)

  { "missing" => [missing, []], "garbled" => [garbled, []],
    "unknown under -I" => [good, ["-I"]] }.each do |name, (path, flags)|
    viewer, viewer_child = UNIXSocket.pair(:STREAM)
    serve = Serve.new("symbols-#{name.tr(' ', '-')}", *flags, "-P", "5",
                      "-y", path, fds: { 5 => viewer_child })
    viewer_child.close
    lines = serve.read_lines
    err = File.read(serve.stderr_path)
    check(lines == ["cm2-control 1"] && serve.finish == 1 &&
          err.include?("panel: -y: ") && !err.include?(File.basename(path)),
          "panel: -y #{name}: #{lines.inspect} #{err}")
    viewer.close
  end

  viewer, viewer_child = UNIXSocket.pair(:STREAM)
  serve = Serve.new("symbols-good", "-P", "5", "-y", good,
                    fds: { 5 => viewer_child })
  viewer_child.close
  check(serve.read_line == "cm2-control 1" &&
        serve.read_line == "ready #{FACTS[:hash]} none",
        "panel: -y with a file the table lacks: ready")
  header = Timeout.timeout(READ_TIMEOUT) { viewer.read(16) }
  hello = header && Timeout.timeout(READ_TIMEOUT) { viewer.read(1184) }
  check(hello && hello[64, 4].unpack1("V") & 0xc == 0x4 &&
        hello[120, 32].unpack1("H*") == sha256,
        "panel: -y's HELLO: flags #{hello && hello[64, 4].unpack1('V')}")
  serve.finish
  err = File.read(serve.stderr_path)
  check(err.include?("panel: -y: warning: not a known input file " \
                     "(sha256 #{sha256})"),
        "panel: -y's warning: #{err}")
  viewer.close

  output, status = run("serve", "-E", BUS_TIMEOUT_NS.to_s, "-c", CONFIG,
                       "-y", good)
  check(status == 1 && output.include?("-y needs -P"),
        "panel: serve -y without -P, #{output}")
  output, status = run("replay", "-y", good, File.join(SCRATCH, "panel.rec"))
  check(status == 1 && output.include?("-y needs -P"),
        "panel: replay -y without -P, #{output}")
  output, status, = run_with_viewer("replay", "-P", "5", "-y", missing,
                                    File.join(SCRATCH, "panel.rec"))
  check(status == 1 && output.include?("panel: -y: ") &&
        !output.include?(File.basename(missing)),
        "panel: replay -y missing, #{output}")
end

exit_session
picture_session
picture_refusals
panel_session
panel_refusals
panel_symbols
end_before_hello
recording_name_taken
recording_exists
refused_hello
misplaced_request
warning_report
warnings_not_kept
budget_stop_replays
strict_stop_replays
stop_inside_hello
time_report
bad_control_descriptors
replay_refuses_fifos

unless $failures.empty?
  $failures.each { |what| puts "FAIL #{what}" }
  exit 1
end

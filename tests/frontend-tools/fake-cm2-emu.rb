#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A fake cm2-emu for the launcher's tests, which name it through CM2_EMU.
# It speaks what the launcher needs of the real one, as
# design-frontend.md sections 5.2, 5.9 and 7.1 give it, and holds no
# machine:
#
#   fake-cm2-emu.rb config -s KEY=VALUE ...
#       prints "cm2-config 2" output for the settings: their hash, their
#       key lines in the order given, the window from febi-vme-base,
#       febi-units and febi-vme-am, and a quantum of FAKE_EMU_QUANTUM_NS
#       (default 1 ms); no instruction time, as the real one prints none.
#   fake-cm2-emu.rb serve -E NS -U S [-F -I -R -M X -n X -o X -P FD]
#                         -s KEY=VALUE ...
#       reports on the control channel (descriptor 4) and serves felink
#       (descriptor 3): checks HELLO against its settings and -E, taking
#       any instruction time, as the real session does; answers
#       each YIELD at its stamp, answers each ACCESS at its stamp (a bus
#       RESET with OK, an interrupt acknowledge with PASS, as no unit
#       interrupts, and any other access with BERR, as no unit decodes
#       it), reports "time" at each multiple of -U seconds the last
#       completion reaches, and ends the run at BYE, at end of file on
#       felink, or at "end" or end of file on the control channel, as the
#       real machine does, its "ended" naming one control-store digest per
#       sequencer of its settings. With -P, it writes the panel channel's
#       HELLO, from its settings, a CATALOGUE of one entry and a running
#       STATE to descriptor FD
#       after its version line, and the final STATE at its end, then
#       closes it; it writes no frames.
#
# FAKE_EMU_MODE varies the behavior, one mode per test:
#
#   normal              as above
#   bad-config          config refuses the settings
#   bad-version         the first line is "cm2-control 2"
#   bad-hash            ready names another configuration than config
#   bad-hash-then-time  the same, with "time 1000000000" in the same write
#   malformed-with-ready
#                       writes ready and a malformed report in one write
#   gated-ready         waits, reading and logging control requests and
#                       ignoring "end" and SIGTERM, until the file that
#                       FAKE_EMU_READY_GATE names exists; then reports
#                       ready and logs that it did, and goes on ignoring
#                       "end" and SIGTERM
#   flood               after HELLO reports times, each above the last,
#                       as fast as the channel takes them, until "end"
#   time-burst:N        after HELLO writes N time reports, of 1 to N
#                       seconds, in one write, then serves as normal
#   fail-before-ready   exits 1 after the version line, without ready
#                       and without the panel's HELLO
#   fail-before-ready-late
#                       the same, closing the panel channel first and
#                       exiting 0.3 s later, so the viewer fails first
#   malformed           writes a malformed report after HELLO
#   malformed-then-end  writes, in one write after HELLO, a malformed
#                       report, then "ended exit" and "end 5 clean"
#   die-after-hello     writes a line holding an escape byte to its
#                       standard error and exits 3 after HELLO, without
#                       ended or end
#   stop-at-yield:N     a modeled stop at the Nth yield
#   warnings:N          N warning reports before end
#   ignore-end          ignores "end" and SIGTERM
#   time-backwards      reports a time that is not above the last
#   panel-closes-first  at its end, writes the final STATE and closes the
#                       panel channel, then waits until the file that
#                       FAKE_EMU_PANEL_GATE names exists (at most 30 s)
#                       before it ends the control channel
#   linger              at BYE reports "ended exit" and then neither
#                       reports "end" nor exits, ignoring "end", until a
#                       signal ends it
#   store-count:N       its "ended" names N control-store digests, whatever
#                       its sequencers
#
# FAKE_EMU_LOG names a file to which it appends one line per event, for
# the tests to read: its arguments and the descriptors it inherited (each
# with its device and inode numbers), each control request, the control
# channel's end of file, and BYE.

require "digest"
require "json"
require_relative "felink-frames"

F = FelinkFrames

# "ended"'s STORE for the settings: one digest per sequencer, in sequencer
# order, joined by commas. Sequencer s's digest is 32 bytes of 0xab + s,
# so the stores differ and a list out of order shows. Mode store-count:N
# names N digests instead.
def store_word(settings)
  sequencers = Integer(settings_hash(settings).fetch("sequencers", "1"), 10)
  count = mode_number("store-count") || sequencers
  Array.new(count) { |s| format("%02x", 0xab + s) * 32 }.join(",")
end

def log_event(event)
  path = ENV.fetch("FAKE_EMU_LOG", nil)
  return if path.nil? || path.empty?

  File.open(path, "a") { |file| file.puts(JSON.generate(event)) }
end

def mode
  ENV.fetch("FAKE_EMU_MODE", "normal")
end

def mode_number(name)
  match = mode.match(/\A#{Regexp.escape(name)}:(\d+)\z/)
  match && Integer(match[1], 10)
end

# The arguments after the command: options as getopt reads them, -s
# settings in order.
def parse_options(argv)
  options = { "s" => [], "M" => [], "n" => [] }
  until argv.empty?
    letter = argv.shift.delete_prefix("-")
    if %w[F I R].include?(letter)
      options[letter] = true
    elsif %w[s M n].include?(letter)
      options[letter] << argv.shift
    else
      options[letter] = argv.shift
    end
  end
  options
end

def settings_hash(settings)
  settings.to_h { |setting| setting.split("=", 2) }
end

def config_sha256(settings)
  Digest::SHA256.hexdigest(settings.join("\n"))
end

def window(settings)
  values = settings_hash(settings)
  base = Integer(values.fetch("febi-vme-base"), 10)
  size = 65_536 * Integer(values.fetch("febi-units"), 10)
  mask = 1 << Integer(values.fetch("febi-vme-am"), 10)
  [base, size, mask]
end

def quantum_ns
  Integer(ENV.fetch("FAKE_EMU_QUANTUM_NS", "1000000"), 10)
end

def config_command(options)
  if mode == "bad-config"
    warn "cm2-emu: setting 2 (clock-hz): 7 is not a CM clock"
    exit 1
  end
  settings = options["s"]
  base, size, mask = window(settings)
  puts "cm2-config 2"
  puts "config-sha256 #{config_sha256(settings)}"
  settings.each { |setting| puts "key #{setting.sub('=', ' ')}" }
  puts format("felink-window %d %d 0x%016x", base, size, mask)
  puts "quantum-ns #{quantum_ns}"
  exit 0
end

# The panel channel's messages the fake writes, field by field, every
# integer little-endian: a 16-byte header (magic "CM2P", version 2, type,
# payload length, sequence number), then HELLO's 1,184 bytes, a
# CATALOGUE's 80 or STATE's 72. HELLO's configuration text is the
# settings, one "key value" line each.
module PanelMessages
  def self.header(type, length, sequence)
    ["CM2P", 2, type, length, sequence].pack("a4 v v V V")
  end

  # One entry: warnings, a total the emulator counts.
  def self.catalogue(sequence)
    payload = [1, 1].pack("V V") +
              ["warnings", "warnings", 1, 1, 3, 4, 0].pack("a24 a32 C5") +
              ("\0" * 3) + [0].pack("Q<")
    header(4, payload.bytesize, sequence) + payload
  end

  def self.hello(settings, paced:)
    values = settings_hash(settings)
    processors = Integer(values.fetch("processors"), 10)
    sequencers = Integer(values.fetch("sequencers"), 10)
    lights = processors / 16
    text = settings.map { |setting| "#{setting.sub('=', ' ')}\n" }.join
    payload = [values.fetch("model"), values.fetch("chip")].pack("a16 a16") +
              [processors, sequencers, 0, lights, lights / sequencers,
               Integer(values.fetch("clock-hz"), 10),
               Integer(values.fetch("memory-bits"), 10), 16_666_667,
               paced ? 1 : 0].pack("V9") +
              [config_sha256(settings)].pack("H64") + ("\0" * 4) +
              ["CM-2"].pack("a16") + ("\0" * 32) +
              [text].pack("a1024") + ("\0" * 8)
    header(1, 1184, 0) + payload
  end

  def self.state(sequence, state, reason)
    header(3, 72, sequence) + [state, 0, reason].pack("V V a64")
  end
end

# The machine's side of one run.
class FakeServe
  def initialize(options)
    @options = options
    # Unbuffered, as the real machine writes each report and frame whole.
    @felink = IO.for_fd(3)
    @felink.sync = true
    @control = IO.for_fd(4)
    @control.sync = true
    @interval_ns = Integer(options.fetch("U"), 10) * 1_000_000_000
    @next_report_ns = @interval_ns
    @last_time_ns = nil
    @state = :hello
    @ended = nil
    @store = store_word(options["s"])
    @last_completion = 0
    @yields = 0
    @control_buffer = +""
    @panel = options["P"] && IO.for_fd(Integer(options["P"], 10))
    @panel&.sync = true
  end

  def report(line)
    @control.write("#{line}\n")
  rescue SystemCallError, IOError
    nil
  end

  # Write to the panel channel, if the run has one; a viewer that has
  # gone loses the bytes, as the real machine stops writing.
  def panel_write(bytes)
    @panel&.write(bytes)
  rescue SystemCallError, IOError
    nil
  end

  # Each descriptor open in this process, with its device and inode
  # numbers, so a test can tell which file it is.
  def open_descriptors
    (0..63).filter_map do |fd|
      stat = IO.for_fd(fd, autoclose: false).stat
      [fd, stat.dev, stat.ino]
    rescue Errno::EBADF, ArgumentError
      nil
    end
  end

  def run
    log_event("args" => ARGV_COPY, "descriptors" => open_descriptors)
    Signal.trap("TERM", "IGNORE") if ignores_end?
    if mode == "bad-version"
      report("cm2-control 2")
      @control.read
      exit 1
    end
    report("cm2-control 1")
    if %w[fail-before-ready fail-before-ready-late].include?(mode)
      if mode == "fail-before-ready-late"
        @panel&.close
        sleep 0.3
      end
      warn "cm2-emu: cannot build the machine"
      exit 1
    end
    panel_write(PanelMessages.hello(@options["s"], paced: @options["R"]) +
                PanelMessages.catalogue(1) + PanelMessages.state(2, 1, ""))
    bad_hash = %w[bad-hash bad-hash-then-time].include?(mode)
    config = bad_hash ? "cd" * 32 : config_sha256(@options["s"])
    wait_at_gate if mode == "gated-ready"
    ready = "ready #{config} none"
    case mode
    when "bad-hash-then-time" then report("#{ready}\ntime 1000000000")
    when "malformed-with-ready" then report("#{ready}\nbogus report")
    else report(ready)
    end
    log_event("ready" => "sent") if mode == "gated-ready"
    serve
  end

  def ignores_end?
    %w[ignore-end gated-ready].include?(mode)
  end

  # Wait, reading and logging control requests, until the gate file
  # exists.
  def wait_at_gate
    gate = ENV.fetch("FAKE_EMU_READY_GATE")
    log_event("gate" => "waiting")
    until File.exist?(gate)
      if @control.closed?
        sleep 0.05
      elsif IO.select([@control], nil, nil, 0.05)
        read_control
      end
    end
  end

  def serve
    loop do
      watched = [@felink]
      watched << @control unless @control.closed?
      readable, = IO.select(watched)
      read_control if readable.include?(@control)
      next unless readable.include?(@felink)

      frame = F.read(@felink)
      frame ? serve_frame(frame) : felink_closed
    end
  end

  def read_control
    chunk = @control.read_nonblock(4096, exception: false)
    return if chunk == :wait_readable

    if chunk.nil?
      log_event("control" => "end of file")
      @control.close
      unless ignores_end?
        end_run("interrupted", "control\\x20channel\\x20closed")
      end
      return
    end
    @control_buffer << chunk
    while (newline = @control_buffer.index("\n"))
      line = @control_buffer.slice!(0, newline + 1).chomp
      log_event("request" => line)
      end_run("interrupted", "none") if line == "end" && !ignores_end?
    end
  end

  # The run ends: "ended" once, before any later reply. Before HELLO the
  # stream has not begun, and the machine says so.
  def end_run(reason, text, code: "none")
    return if @ended

    reason = "not-begun" if @state == :hello
    @ended = reason
    report("ended #{reason} #{code} #{@store} #{text}")
    finish(nil, "unclean") if @state == :hello
  end

  def serve_frame(frame)
    case frame.type
    when F::HELLO then serve_hello(frame)
    when F::YIELD then serve_yield(frame)
    when F::ACCESS then serve_access(frame)
    when F::BYE
      log_event("felink" => "bye")
      mode == "linger" ? linger : finish(F.stamp(frame.payload), "clean")
    else raise "fake cm2-emu: unexpected frame type #{frame.type}"
    end
  end

  def serve_hello(frame)
    hello = F.hello_fields(frame.payload)
    field = refused_field(frame.flags, hello)
    status = field ? F::HELLO_REFUSED_FIELD : F::HELLO_ACCEPTED
    @felink.write(F.hello_reply(seq: frame.seq, status: status,
                                field: field || 0))
    if field
      @state = :serving
      @ended = "not-begun"
      report("ended not-begun none #{@store} " \
             "HELLO\\x20status\\x20#{status},\\x20field\\x20#{field}")
      finish(nil, "unclean")
    end
    @state = :serving
    @last_completion = hello[:start_ns]
    after_hello
  end

  # The offset of the first HELLO field, in offset order, whose value the
  # machine does not accept, or nil when it accepts them all: the flags,
  # the window, the bus timer that -E names and the quantum. Any
  # instruction time is accepted.
  def refused_field(flags, hello)
    base, size, mask = window(@options["s"])
    expected = [[F::FIELD_FLAGS, flags, 0],
                [F::FIELD_AM_MASK, hello[:am_mask], mask],
                [F::FIELD_BASE, hello[:base], base],
                [F::FIELD_SIZE, hello[:size], size],
                [F::FIELD_BUS_TIMEOUT, hello[:bus_timeout_ns],
                 Integer(@options.fetch("E"), 10)],
                [F::FIELD_QUANTUM, hello[:quantum_ns], quantum_ns]]
    expected.find { |_field, offered, wanted| offered != wanted }&.first
  end

  def after_hello
    case mode
    when "malformed" then report("bogus report")
    when "malformed-then-end"
      report("bogus report\nended exit none #{@store} none\nend 5 clean")
    when "die-after-hello"
      warn "cm2-emu: lost the \e[1mbus"
      exit 3
    when "flood" then flood
    end
    burst = mode_number("time-burst")
    time_burst(burst) if burst
  end

  # Write count time reports in one write, which the launcher's one read
  # of a pass takes whole while it fits the launcher's buffer. Later
  # yields report nothing below the burst's last time. The burst's times
  # run ahead of the fake's clock, so a clean end's BYE time is below
  # them and rule 4 then lowers the session's mark again.
  def time_burst(count)
    times_ns = (1..count).map { |seconds| seconds * 1_000_000_000 }
    report(times_ns.map { |time_ns| "time #{time_ns}" }.join("\n"))
    @next_report_ns = [@next_report_ns, times_ns.last + @interval_ns].max
  end

  # Times, each above the last, as fast as the channel takes them, until
  # "end" or the channel's end; then the run ends unclean.
  def flood
    time_ns = @last_completion
    until @ended || @control.closed?
      100.times do
        time_ns += 1_000
        report("time #{time_ns}")
      end
      read_control if IO.select([@control], nil, nil, 0)
    end
    finish(nil, "unclean")
  end

  def reply(frame, stamp, status)
    @felink.write(F.reply(seq: frame.seq, completion_ns: stamp, status: status))
  end

  def serve_yield(frame)
    stamp = F.stamp(frame.payload)
    @yields += 1
    if @ended
      reply(frame, stamp, F::REPLY_DISCONNECT)
      return
    end
    @last_completion = stamp
    report_time_if_due
    if mode_number("stop-at-yield") == @yields
      end_run("stop", "test\\x20stop", code: "7")
      reply(frame, stamp, F::REPLY_DISCONNECT)
      return
    end
    reply(frame, stamp, F::REPLY_OK)
  end

  # The fake holds no FEBI: a bus reset completes at its stamp, a read or
  # write ends in a bus error, and an interrupt acknowledge passes, as
  # when no unit requests that level.
  ACCESS_ANSWERS = { F::ACCESS_RESET => F::REPLY_OK,
                     F::ACCESS_IACK => F::REPLY_PASS }.freeze

  def serve_access(frame)
    stamp = F.stamp(frame.payload)
    kind = frame.payload.byteslice(8, 1).unpack1("C")
    status = if @ended
               F::REPLY_DISCONNECT
             else
               ACCESS_ANSWERS.fetch(kind, F::REPLY_BERR)
             end
    @last_completion = stamp unless @ended
    report_time_if_due unless @ended
    reply(frame, stamp, status)
  end

  def report_time_if_due
    if mode == "time-backwards" && @yields <= 2
      report("time 5")
      return
    end
    return unless @last_completion >= @next_report_ns

    report("time #{@last_completion}")
    @next_report_ns = (@last_completion / @interval_ns + 1) * @interval_ns
  end

  # QEMU has gone; the machine reports how the run ended and then stays,
  # as a machine stuck before its "end" would, until a signal ends it.
  def linger
    end_run("exit", "none")
    loop { sleep 1 }
  end

  def felink_closed
    end_run("lost", "end\\x20of\\x20file\\x20without\\x20BYE")
    finish(nil, "unclean")
  end

  # The session's last facts, then exit: 0 after EXIT, 1 otherwise. The
  # panel channel ends after the control channel, or, in mode
  # panel-closes-first, before it, and the control channel only once the
  # panel gate's file exists.
  def finish(final_ns, clock)
    end_run("exit", "none") if clock == "clean" && !@ended
    if mode == "panel-closes-first"
      end_panel
      wait_for_panel_gate
    end
    (mode_number("warnings") || 0).times do |n|
      report("warning entry\\x20#{n}")
    end
    report("end #{final_ns || 'none'} #{clock}")
    @control.close unless @control.closed?
    end_panel
    exit(@ended == "exit" ? 0 : 1)
  end

  def wait_for_panel_gate
    gate = ENV.fetch("FAKE_EMU_PANEL_GATE")
    600.times do
      break if File.exist?(gate)

      sleep 0.05
    end
  end

  # The final STATE, then the panel channel's end.
  def end_panel
    return if @panel.nil? || @panel.closed?

    final_state = @ended == "stop" ? 2 : 3
    panel_write(PanelMessages.state(3, final_state, @ended.to_s))
    @panel.close
  end
end

ARGV_COPY = ARGV.dup.freeze
command = ARGV.shift
options = parse_options(ARGV)
case command
when "config" then config_command(options)
when "serve" then FakeServe.new(options).run
else
  warn "fake cm2-emu: unknown command #{command.inspect}"
  exit 1
end

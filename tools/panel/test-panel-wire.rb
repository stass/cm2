#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The front-panel viewer's wire agreement with cm2's own panel code:
# panel-feed writes the channel and the real viewer, started as the
# launcher starts it (viewer-support.rb), reads it; and panel-feed's
# duty ramp, which the page's manual checks use. Unlike the viewer's
# other tests, these run a program of the build, so make check runs them
# in every variant, the sanitizer builds among them.
#
#     ruby tools/panel/test-panel-wire.rb
#
# It runs the panel-feed that CM2_PANEL_FEED names, as make check sets
# it, or else build/default/tests/panel-feed: build it with make first.

require_relative "viewer-support"

# ---- Wire agreement ------------------------------------------------------

# panel-feed, a C program built with the tests (tests/panel-feed.c),
# writes the channel through cm2's own panel code: panel_open() writes
# HELLO, the CATALOGUE and the first STATE, and the channel's writer each
# frame, each statistics sample and the end of the run. The viewer reads
# what it writes, so cm2's encoder and the viewer's decoder are checked
# against each other rather than each against its own reading of the
# format, as Feed and the viewer are.
PANEL_FEED = if ENV.fetch("CM2_PANEL_FEED", "").empty?
               File.join(REPO_DIR, "build", "default", "tests", "panel-feed")
             else
               File.expand_path(ENV.fetch("CM2_PANEL_FEED"))
             end

# How long one message may take from panel-feed's command to the event
# that shows it, and a process to end; generous, since a loaded host can
# stall a process for seconds.
WIRE_SECONDS = 60

# One run of panel-feed, writing to a viewer's channel and taking its
# commands, one per line, on a pipe.
class PanelFeed
  include RecordedProcess

  # channel becomes the feed's descriptor 3; flags come before the
  # descriptor's operand and operands after it, as the feed's synopsis
  # orders them. The feed inherits the environment, so a sanitizer's
  # options reach it.
  def initialize(channel, flags, operands)
    @log_path = File.join(SCRATCH_DIR, "panel-feed-#{object_id}.log")
    @status = nil
    commands_end, @commands = IO.pipe
    log = File.open(@log_path, "w")
    begin
      @pid = Process.spawn([PANEL_FEED, "panel-feed"], *flags, "3",
                           *operands.map(&:to_s),
                           in: commands_end, out: log, err: log,
                           3 => channel, close_others: true)
    rescue StandardError
      @commands.close
      raise
    ensure
      # The feed has its own copies now, or there is no feed.
      log.close
      commands_end.close
    end
    $pid_mutex.synchronize { $started_pids << @pid }
  end

  # Whether the feed has exited, without waiting.
  def exited?
    !wait(0).nil?
  end

  def command(line)
    write_within(@commands, "#{line}\n", WIRE_SECONDS)
  end

  # End of input: the feed closes the panel and exits.
  def finish
    @commands.close unless @commands.closed?
  end

  def log
    File.exist?(@log_path) ? File.read(@log_path) : ""
  end
end

# The build's catalogue as panel-feed -c prints it, each entry's coded
# fields turned into model.json's words by the format's own tables, as
# the test reads them; nil when panel-feed does not print one.
UNIT_WORDS = %w[count cycles words bytes state].freeze
KIND_WORDS = %w[total level].freeze
ORIGIN_WORDS = %w[machine counted emulator].freeze
GROUP_WORDS = %w[sequencer activity emulator evidence].freeze

def build_catalogue
  output = IO.popen([[PANEL_FEED, "panel-feed"], "-c"], &:read)
  return nil unless $?.success?

  output.lines(chomp: true).map do |line|
    name, unit, kind, origin, group, scope, full_scale, title =
      line.split(" ", 8)
    { "name" => name, "title" => title,
      "unit" => UNIT_WORDS.fetch(Integer(unit) - 1),
      "kind" => KIND_WORDS.fetch(Integer(kind) - 1),
      "origin" => ORIGIN_WORDS.fetch(Integer(origin) - 1),
      "group" => GROUP_WORDS.fetch(Integer(group) - 1),
      "scope" => scope == "1" ? "sequencer" : "machine",
      "full_scale" => Integer(full_scale) }
  end
end

# A sample's values for the catalogue on a machine of sequencers: every
# value 0, or every value at its largest, 2^64 - 1 where nothing bounds
# it, a level's full scale, and 3 for a run state.
def sample_values(catalogue, sequencers, largest)
  catalogue.flat_map do |entry|
    limit = if entry["unit"] == "state" then 3
            elsif entry["full_scale"].positive? then entry["full_scale"]
            else (1 << 64) - 1
            end
    Array.new(entry["scope"] == "sequencer" ? sequencers : 1,
              largest ? limit : 0)
  end
end

# A stats event as the viewer must render it.
def stats_event(seq, host_ns:, time_ns:, cycle:, dropped:, values:)
  { "seq" => seq, "host_ns" => host_ns.to_s, "time_ns" => time_ns.to_s,
    "cycle" => cycle.to_s, "dropped" => dropped,
    "values" => values.map(&:to_s) }
end

# Send the two samples, all values 0 and all at their largest, with
# sequence numbers first and first + 1, waiting for each one's event;
# returns the events that differ from the expected, as text. The second
# leaves room for a final sample's host_ns above its own.
def send_wire_stats(feed, stream, catalogue, sequencers, first)
  differences = []
  [false, true].each_with_index do |largest, i|
    sample = { host_ns: (i.zero? ? 1 : (1 << 64) - 2),
               time_ns: (i.zero? ? 0 : (1 << 64) - 1),
               cycle: (i.zero? ? 0 : (1 << 63) - 1),
               dropped: (i.zero? ? 0 : (1 << 32) - 1),
               values: sample_values(catalogue, sequencers, largest) }
    feed.command("stats #{sample[:host_ns]} #{sample[:time_ns]} " \
                 "#{sample[:cycle]} #{sample[:dropped]} " +
                 sample[:values].join(" "))
    seq = first + i
    stream.pump(WIRE_SECONDS) do |events|
      events.any? { |e| e.type == "stats" && e.data["seq"] == seq } ||
        feed.exited?
    end
    received = stream.events.select { |e| e.type == "stats" }.last&.data
    expected = stats_event(seq, **sample)
    differences << "stats #{seq}: #{received.inspect}" unless
      received == expected
  end
  differences
end

# panel-feed's glimpse word and a known store's digest (GLIMPSE_WORD and
# GLIMPSE_DIGEST of tests/panel-feed.c).
GLIMPSE_WORD = "SEQ=0(CONT) NA_SF=0x1234"
GLIMPSE_DIGEST = "a5" * 32

# Send two glimpses with sequence numbers first and first + 1, waiting
# for each one's event: an unidentified store's of sequencer 0, unnamed,
# and a known image's of the last sequencer, named, with a feed of a
# named entry and a coded one. Returns the events that differ from the
# expected, as text. The known image's hash, version and release are the
# table's, which the test checks by form.
def send_wire_glimpses(feed, stream, sequencers, first)
  last = sequencers - 1
  glimpses = [
    ["microcode 0 0 0 65535 none -",
     { "seq" => first, "time_ns" => "0", "sequencer" => 0,
       "state" => "reset", "address" => 65_535, "identified" => false,
       "known" => false, "other_layout" => false, "named" => false,
       "other_build" => false, "digest" => "", "image" => "",
       "version" => 0, "dispatch_cycle" => 0, "model" => "",
       "layout" => "alternate", "release" => "", "routine" => "",
       "word" => GLIMPSE_WORD, "macros" => "0", "feed" => [] }],
    ["microcode #{(1 << 64) - 1} #{last} 3 4660 known wait\"\\loop",
     { "seq" => first + 1, "time_ns" => ((1 << 64) - 1).to_s,
       "sequencer" => last, "state" => "held", "address" => 0x1234,
       "identified" => true, "known" => true, "other_layout" => false,
       "named" => true, "other_build" => false,
       "digest" => GLIMPSE_DIGEST, "dispatch_cycle" => 16,
       "model" => "cm-2", "layout" => "primary",
       "routine" => "wait\"\\loop", "word" => GLIMPSE_WORD,
       "macros" => "42",
       "feed" => [{ "name" => "wait\"\\loop" }, { "code" => 77 }] }]
  ]
  glimpses.filter_map do |command, expected|
    feed.command(command)
    stream.pump(WIRE_SECONDS) do |events|
      events.any? do |e|
        e.type == "microcode" && e.data["seq"] == expected["seq"]
      end || feed.exited?
    end
    received = stream.events.select { |e| e.type == "microcode" }.last&.data
    table = received&.slice("image", "version", "release") || {}
    by_table = expected["known"] ? table_fields?(table) : true
    next if received&.slice(*expected.keys) == expected && by_table

    "microcode #{expected['seq']}: #{received.inspect}"
  end
end

# Whether a known image's table fields have their forms: a SHA-256 in
# hexadecimal, a version and a release.
def table_fields?(fields)
  fields["image"].to_s.match?(/\A[0-9a-f]{64}\z/) &&
    fields["version"].to_i.positive? && !fields["release"].to_s.empty?
end

# A frame's event as the viewer must render it from the values the test
# gave panel-feed.
def frame_event(seq, cycle:, cycles:, time_ns:, held:, running:, dropped:,
                duty:)
  { "seq" => seq, "cycle" => cycle.to_s, "cycles" => cycles.to_s,
    "time_ns" => time_ns.to_s, "held" => held, "running" => running,
    "dropped" => dropped, "duty" => [duty].pack("m0") }
end

# What differs between an expected frame event and the one received,
# naming the first light whose duty differs rather than printing them all.
def frame_difference(expected, received)
  return "no frame event" if received.nil?

  keys = expected.keys.reject { |key| expected[key] == received[key] }
  keys.map do |key|
    if key == "duty"
      want = expected[key].unpack1("m0")
      got = received[key].to_s.unpack1("m0")
      first = (0...[want.bytesize, got.bytesize].max).find do |c|
        want.getbyte(c) != got.getbyte(c)
      end
      "duty: #{got.bytesize} bytes, the first difference at light #{first}"
    else
      "#{key}: #{received[key].inspect}, not #{expected[key].inspect}"
    end
  end.join("; ")
end

# The frames every run sends, in order. The first four are a run the
# panel can write: each frame covers the cycles since the one before,
# the first from a sample at cycle 0, its modeled time follows at 7 MHz,
# and the count of dropped frames never falls. They carry a ramp through
# every duty, a full-dark and a full-lit frame, and random duties, with
# no sequencer running, only sequencer 0, every one but sequencer 0, and
# a random set. The last carries the largest values the format allows,
# on purpose beyond any run, every sequencer running: so that the held
# frame after it carries them too.
def wire_frames(lights, sequencers, random)
  ramp = Array.new(lights) { |c| c & 255 }.pack("C*")
  every = (1 << sequencers) - 1
  [{ cycle: 1, cycles: 1, time_ns: 142, running: 0, dropped: 0,
     duty: ramp },
   { cycle: 7001, cycles: 7000, time_ns: 1_000_142, running: 1, dropped: 0,
     duty: "\0".b * lights },
   { cycle: 14_001, cycles: 7000, time_ns: 2_000_142, running: every & ~1,
     dropped: 3, duty: "\xff".b * lights },
   { cycle: 21_001, cycles: 7000, time_ns: 3_000_142,
     running: random.rand(every + 1), dropped: 3,
     duty: random.bytes(lights) },
   { cycle: (1 << 63) - 1, cycles: (1 << 56) - 1, time_ns: (1 << 64) - 1,
     running: every, dropped: (1 << 32) - 1, duty: random.bytes(lights) }]
end

# The machines and the ends of the runs: 512 lights in one section, ended
# after the final frame with the longest reason, 63 characters; 2,048 lights
# in two, whose feed sends no end, so the panel's own final STATE ends
# it; and 4,096 lights in four, stopped after the final frame. The three
# memory sizes and both paced flags appear. Run three names the chip
# kind with 15 characters, the longest a name may have, so that it fills
# its HELLO field to the one NUL that ends it; it is not a name the
# configuration accepts, and the panel does not require one. The model
# cannot do the same: the viewer refuses a model its geometry table has
# no row for. final_reason is the final STATE's reason: the one the end
# command sends, or, in the run without one, the panel's own.
#
# The runs with an end send a final sample; run three's title, given with
# -t, has 15 characters, the others take panel-feed's own, CM-2.
WIRE_RUNS = [
  { model: "cm-2", chip: "beta", processors: 8192, sequencers: 1,
    memory_bits: 65_536, paced: false, held: true, end_state: "ended",
    final_reason: "end-#{'0123456789' * 5}-abcdefgh", title: nil },
  { model: "cm-2", chip: "beta", processors: 32_768, sequencers: 2,
    memory_bits: 262_144, paced: true, held: false, end_state: nil,
    final_reason: "interrupted", title: nil },
  { model: "cm-2", chip: "chip-0123456789", processors: 65_536,
    sequencers: 4, memory_bits: 1_048_576, paced: true, held: true,
    end_state: "stopped", final_reason: "stop", title: "Abcdefghij-1234" }
].freeze

# Send each frame, whose message takes the sequence number beside it in
# frame_seqs, and wait for its event before sending the next; returns
# what differed in each event from the values sent.
def send_wire_frames(feed, stream, frames, frame_seqs)
  differences = []
  frames.zip(frame_seqs) do |frame, seq|
    feed.command("frame #{frame[:cycle]} #{frame[:cycles]} " \
                 "#{frame[:time_ns]} #{frame[:dropped]} " \
                 "#{frame[:running]} #{frame[:duty].unpack1('H*')}")
    stream.pump(WIRE_SECONDS) { last_seq(stream) == seq || feed.exited? }
    expected = frame_event(seq, held: false, **frame)
    received = stream.frames.last&.data
    next if received == expected

    differences << "frame #{seq}: #{frame_difference(expected, received)}"
  end
  differences
end

# The final frame, the final sample and the final STATE of a run, as
# [type, data] pairs of events. The final frame, with latches when the
# run has one, takes first_seq, is sampled at the last frame's cycle,
# modeled time and running sequencers, gives each light 255 for a lit
# latch and 0 for a dark one, and carries the writer's count of dropped
# frames, which the last frame set. The final sample, when the run has
# one, follows it and carries the writer's count of dropped samples,
# which the last sample set.
def expected_wire_end(run, latches, last_frame, first_seq, final, dropped)
  events = []
  seq = first_seq
  if latches
    duty = latches.map { |lit| lit ? 255 : 0 }.pack("C*")
    events << ["frame", frame_event(seq, cycle: last_frame[:cycle],
                                         cycles: 0,
                                         time_ns: last_frame[:time_ns],
                                         held: true,
                                         running: last_frame[:running],
                                         dropped: last_frame[:dropped],
                                         duty: duty)]
    seq += 1
  end
  events << ["stats", stats_event(seq, dropped: dropped, **final)] if final
  events << ["state", { "state" => run[:end_state] || "ended",
                        "reason" => run[:final_reason] }]
end

# End the run: the final frame, when there are latches, the final
# sample, when given, and the end command, or, for a run without an end,
# the end of the feed's input. Returns the events that arrive until the
# final STATE.
def send_wire_end(feed, stream, run, latches, last_frame, final)
  events_before_end = stream.events.length
  if latches
    feed.command("held #{last_frame[:cycle]} #{last_frame[:time_ns]} " \
                 "#{last_frame[:running]} " +
                 latches.map { |lit| lit ? "1" : "0" }.join)
  end
  if final
    feed.command("final #{final[:host_ns]} #{final[:time_ns]} " \
                 "#{final[:cycle]} #{final[:values].join(' ')}")
  end
  if run[:end_state]
    feed.command("end #{run[:end_state]} #{run[:final_reason]}")
  else
    feed.finish
  end
  stream.pump(WIRE_SECONDS) do |events|
    events.last&.type == "state" && events.last.data["state"] != "running"
  end
  stream.events[events_before_end..].map { |event| [event.type, event.data] }
end

def check_wire_agreement
  built = File.executable?(PANEL_FEED)
  check("wire: panel-feed is built", built,
        "no program at #{PANEL_FEED}; build it with make")
  return unless built

  catalogue = build_catalogue
  check("wire: panel-feed -c prints the build's catalogue",
        !catalogue.nil? && !catalogue.empty?, catalogue.inspect)
  return if catalogue.nil? || catalogue.empty?

  concurrently(WIRE_RUNS) { |run| check_wire_run(run, catalogue) }
end

# One run: panel-feed writes HELLO, the CATALOGUE and the first STATE,
# the frames, two samples, two glimpses, the final frame, the final
# sample and the end, and the test reads each from model.json and an
# event stream. The test sends each command only once the event of the
# one before has arrived, so no frame or sample replaces another in the
# viewer before the stream has written it.
#
# The test keeps its own copy of the channel open until the final STATE
# has arrived. The viewer's end of file, when both copies are closed,
# starts its linger, after which it exits, so the end of file never
# races the final STATE to the stream. A feed that fails ends the waits
# for frames early; the waits for the end are bounded.
def check_wire_run(run, catalogue)
  lights = run[:processors] / 16
  name = "wire: #{lights} lights"
  random = Random.new(lights)
  sha256 = random.bytes(32).unpack1("H*")
  viewer = Viewer.new
  flags = run[:paced] ? ["-p"] : []
  flags += ["-t", run[:title]] if run[:title]
  feed = PanelFeed.new(viewer.channel, flags,
                       [run[:model], run[:chip], run[:processors],
                        run[:sequencers], run[:memory_bits], sha256])
  logs = -> { "viewer log #{viewer.log.inspect}, feed log #{feed.log.inspect}" }

  report = viewer.read_report(START_SECONDS)
  unless viewer.take_report(report)
    check("#{name}: the viewer reports its URL after HELLO", false,
          "report #{report.inspect}; #{logs.call}")
    return
  end

  answer = get(viewer, "model.json")
  model = answer&.status == 200 ? JSON.parse(answer.body) : {}
  machine = model["machine"]
  check("#{name}: model.json carries the HELLO panel_open() wrote",
        machine == { "model" => run[:model], "chip" => run[:chip],
                     "processors" => run[:processors],
                     "sequencers" => run[:sequencers], "first_chip" => 0,
                     "lights" => lights,
                     "lights_per_section" => lights / run[:sequencers],
                     "clock_hz" => 7_000_000,
                     "memory_bits" => run[:memory_bits],
                     "configuration_sha256" => sha256,
                     "paced" => run[:paced],
                     "frame_period_ns" => 16_666_667,
                     "title" => run[:title] || "CM-2",
                     "configuration" => [
                       ["model", run[:model]], ["chip", run[:chip]],
                       ["processors", run[:processors].to_s],
                       ["sequencers", run[:sequencers].to_s],
                       ["memory-bits", run[:memory_bits].to_s]
                     ],
                     "symbols" => { "given" => false, "known" => false,
                                    "sha256" => "" } },
        "#{machine.inspect}; #{logs.call}")
  check("#{name}: model.json lists the CATALOGUE panel_open() wrote, " \
        "the build's",
        model["statistics"] == catalogue,
        "#{model['statistics'].inspect}; #{logs.call}")

  stream = EventStream.new(viewer)
  stream.pump(WIRE_SECONDS) { |events| !events.empty? || feed.exited? }
  first = stream.events.first
  check("#{name}: the first STATE arrives as running",
        first&.type == "state" &&
        first.data == { "state" => "running", "reason" => "" },
        "#{first.inspect}; #{logs.call}")

  # HELLO, the CATALOGUE and the first STATE took sequence numbers 0 to 2.
  frames = wire_frames(lights, run[:sequencers], random)
  frame_seqs = (3...(3 + frames.length)).to_a
  differences = send_wire_frames(feed, stream, frames, frame_seqs)
  received_seqs = stream.frames.map { |event| event.data["seq"] }
  check("#{name}: every frame arrives as channel.c encoded it, " \
        "dark, lit and changing duties among them",
        differences.empty? && received_seqs == frame_seqs,
        "#{differences.join("\n")}\nframe sequence numbers " \
        "#{received_seqs.inspect}; #{logs.call}")

  differences = send_wire_stats(feed, stream, catalogue, run[:sequencers],
                                frame_seqs.last + 1)
  check("#{name}: samples of values 0 and of their largest arrive as " \
        "channel.c encoded them",
        differences.empty?, "#{differences.join("\n")}; #{logs.call}")

  differences = send_wire_glimpses(feed, stream, run[:sequencers],
                                   frame_seqs.last + 3)
  check("#{name}: glimpses of an unidentified store and of a known " \
        "image arrive as channel.c encoded them",
        differences.empty?, "#{differences.join("\n")}; #{logs.call}")

  latches = run[:held] ? Array.new(lights) { random.rand(2) == 1 } : nil
  final = if run[:end_state]
            { host_ns: (1 << 64) - 1, time_ns: 77, cycle: 99,
              values: sample_values(catalogue, run[:sequencers], false) }
          end
  expected_end = expected_wire_end(run, latches, frames.last,
                                   frame_seqs.last + 5, final, (1 << 32) - 1)
  end_events = send_wire_end(feed, stream, run, latches, frames.last, final)
  shown = end_events.map do |type, data|
    [type, data.reject { |key, _| key == "duty" }]
  end
  check("#{name}: the end arrives as " +
        (run[:held] ? "the final frame, the final sample, then the final " \
                      "STATE" : "the panel's own final STATE"),
        end_events == expected_end, "#{shown.inspect}; #{logs.call}")

  # The final STATE has arrived, or its wait ran out: the viewer's end of
  # file now comes with the feed's exit.
  viewer.end_channel
  feed.finish
  feed_status = feed.wait(WIRE_SECONDS)
  viewer_status = viewer.wait(WIRE_SECONDS)
  check("#{name}: at the channel's end panel-feed and the viewer exit 0, " \
        "the feed silent",
        feed_status&.exitstatus == 0 && feed.log.empty? &&
        viewer_status&.exitstatus == 0 &&
        viewer.log.lines.last.to_s.start_with?("cm2-panel: the channel ended"),
        "feed #{feed_status.inspect}, viewer #{viewer_status.inspect}; " \
        "#{logs.call}")
rescue StandardError => e
  check("#{name}: the run completes", false,
        "#{e.class}: #{e.message}; #{logs&.call}")
ensure
  stream&.close
  feed&.kill
  viewer&.kill
end

# The duty ramp of the manual checks, panel-feed -r: it writes one frame
# over and over, light m at duty 255 x (m mod 32) / 31 rounded, its cycle
# and modeled time advancing by a 7 MHz machine's 1/60 s, and it exits 0
# once the viewer has left the channel.
def check_duty_ramp
  return unless File.executable?(PANEL_FEED)

  lights = 512
  viewer = Viewer.new
  feed = PanelFeed.new(viewer.channel, ["-r"],
                       ["cm-2", "beta", lights * 16, 1, 65_536, "cd" * 32])
  logs = -> { "viewer log #{viewer.log.inspect}, feed log #{feed.log.inspect}" }
  unless viewer.take_report(viewer.read_report(START_SECONDS))
    check("ramp: the viewer reports its URL after HELLO", false, logs.call)
    return
  end

  stream = EventStream.new(viewer)
  stream.pump(WIRE_SECONDS) { |_| stream.frames.length >= 2 || feed.exited? }
  first, second = stream.frames.map(&:data)
  ramp = Array.new(lights) { |m| ((255 * (m % 32)) + 15) / 31 }.pack("C*")
  # The server sends a stream only the latest frame, so on a loaded host
  # the stream may skip frames: the two frames are gap frames apart, and
  # their cycle and time differ by gap periods.
  gap = second.nil? ? 0 : second["seq"] - first["seq"]
  check("ramp: panel-feed -r repeats one frame, light m at duty " \
        "255 x (m mod 32) / 31, a 7 MHz machine's 1/60 s apart",
        gap >= 1 && first["duty"] == [ramp].pack("m0") &&
        second["duty"] == first["duty"] &&
        first["cycles"] == "116666" && second["cycles"] == "116666" &&
        Integer(second["cycle"]) - Integer(first["cycle"]) == gap * 116_666 &&
        Integer(second["time_ns"]) - Integer(first["time_ns"]) ==
          gap * 16_666_667,
        "frames #{[first, second].inspect}; #{logs.call}")

  viewer.end_channel
  viewer.kill
  feed_status = feed.wait(WIRE_SECONDS)
  check("ramp: panel-feed -r exits 0 once the viewer has left",
        feed_status&.exitstatus == 0, "#{feed_status.inspect}; #{logs.call}")
ensure
  stream&.close
  feed&.kill
  viewer&.kill
end

check_wire_agreement
check_duty_ramp
finish_checks("test-panel-wire")

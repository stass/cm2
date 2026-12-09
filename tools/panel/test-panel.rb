#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The front-panel viewer's tests. They need no emulator and no browser:
# a fake producer (Feed) writes channel messages as cm2-emu's panel
# writes them, the real viewer runs as the launcher starts it, and a
# client built on Socket drives its HTTP side (viewer-support.rb). Each
# check prints one line; every run of the viewer is bounded, with its
# limits shortened through --limit where a check needs to reach one.
#
# The checks: the viewer's start and its refusals; the report; the
# channel's rules, each broken in turn; the endpoints, their headers and
# the request reader's refusals, with random heads; the connection and
# stream limits; the order of frames and states in every event stream;
# the end of a run; the layout for every machine and knob setting; the
# cabinet's parts; the room and its layout conditions, each shown to
# bite; the camera's placement, run under JavaScriptCore by
# test-orbit.js; the page's numbers, run there by test-stats.js; and the
# static content, the import map, the import graph
# and the modules' syntax. The wire agreement with cm2's own panel code,
# and panel-feed's duty ramp, are test-panel-wire.rb.
#
#     ruby tools/panel/test-panel.rb
#     ruby tools/panel/test-panel.rb --decode FILE
#
# With --decode, the script prints each message of a captured channel
# byte stream instead, for debugging the wire format.

require_relative "viewer-support"

require "digest/sha2"
require "stringio"
require "cm2panel/channel"
require "cm2panel/http"
require "cm2panel/layout"
require "cm2panel/limits"
require "cm2panel/scene"
require "cm2panel/server"

Channel = Cm2panel::Channel
Http = Cm2panel::Http
Layout = Cm2panel::Layout
Scene = Cm2panel::Scene

# ---- Start ---------------------------------------------------------------

def check_start_refusals
  cases = []

  # Descriptor 3 a datagram socket, or a regular file.
  cases << ["descriptor 3 a datagram socket",
            "descriptor 3 is not a stream socket",
            lambda do
              dgram, = UNIXSocket.pair(:DGRAM)
              read_end, write_end = IO.pipe
              [{ 3 => dgram, 4 => write_end }, read_end]
            end]
  cases << ["descriptor 3 a regular file",
            "descriptor 3 is not a stream socket",
            lambda do
              file = File.open(File.join(SCRATCH_DIR, "plain-3"), "w+")
              read_end, write_end = IO.pipe
              [{ 3 => file, 4 => write_end }, read_end]
            end]
  # Descriptor 4 a regular file, or a pipe's read end.
  cases << ["descriptor 4 a regular file",
            "descriptor 4 is not the write end of a pipe",
            lambda do
              _, theirs = UNIXSocket.pair
              file = File.open(File.join(SCRATCH_DIR, "plain-4"), "w")
              [{ 3 => theirs, 4 => file }, File.open(file.path)]
            end]
  cases << ["descriptor 4 a pipe's read end",
            "descriptor 4 is not the write end of a pipe",
            lambda do
              _, theirs = UNIXSocket.pair
              read_end, = IO.pipe
              [{ 3 => theirs, 4 => read_end }, read_end.dup]
            end]

  concurrently(cases) do |name, expected, make|
    fds, report = make.call
    viewer = Viewer.new(fds: fds)
    status = viewer.wait(START_SECONDS)
    log_lines = viewer.log.lines
    written = report.read_nonblock(4096, exception: false)
    check("start: #{name}: exit 1 with one line, nothing reported",
          status&.exitstatus == 1 && log_lines.length == 1 &&
          log_lines.first.include?(expected) &&
          [nil, :wait_readable].include?(written),
          "status #{status.inspect}, log #{log_lines.inspect}, " \
          "report #{written.inspect}")
    viewer.kill
  end

  arguments = lambda do |port: "0", threejs_dir: THREEJS_DIR, extra: []|
    list = ["--channel-fd", "3", "--report-fd", "4", "--port", port]
    list += ["--threejs-dir", threejs_dir] if threejs_dir
    list + extra
  end
  argument_cases = {
    "a port with a leading zero" => arguments.call(port: "08"),
    "a port above 65535" => arguments.call(port: "65536"),
    "a missing --threejs-dir" => arguments.call(threejs_dir: nil),
    "a limit raised above its default" =>
      arguments.call(extra: ["--limit", "head-ms=5001"]),
    "an unknown limit" => arguments.call(extra: ["--limit", "speed=1"]),
    "a flag given twice" => arguments.call(extra: ["--port", "0"]),
    "a flag without its value" => arguments.call(extra: ["--limit"]),
    "an unknown flag" => arguments.call(extra: ["--verbose", "1"])
  }
  concurrently(argument_cases.to_a) do |name, argument_list|
    _, channel_end = UNIXSocket.pair
    report, report_end = IO.pipe
    viewer = Viewer.new(fds: { 3 => channel_end, 4 => report_end },
                        arguments: argument_list)
    # A viewer that wrongly accepted its arguments would wait for HELLO
    # forever, so it is killed before the report is read.
    status = viewer.wait(START_SECONDS)
    viewer.kill
    log_lines = viewer.log.lines
    reported, = read_to_end(report, 5)
    check("start: #{name}: exit 1 with one line, nothing reported",
          status&.exitstatus == 1 && log_lines.length == 1 &&
          reported.empty?,
          "status #{status.inspect}, log #{log_lines.inspect}, " \
          "report #{reported.inspect}")
  end
end

def check_listening
  holder = TCPServer.new("127.0.0.1", 0)
  held_port = holder.addr[1]
  viewer = Viewer.new(port: held_port)
  status = viewer.wait(START_SECONDS)
  viewer.kill
  check("start: a port another socket holds: exit 1, cannot listen",
        status&.exitstatus == 1 &&
        viewer.log.include?("cannot listen on 127.0.0.1:#{held_port}: ") &&
        viewer.read_report(5) == "",
        "status #{status.inspect}, log #{viewer.log.inspect}")
  holder.close

  viewer = Viewer.new.start_serving
  answer = get(viewer, "")
  check("start: port 0 listens on a port the system chose",
        viewer.port.positive? && answer&.status == 200,
        "port #{viewer.port}, status #{answer&.status.inspect}")
  other_addresses = Socket.ip_address_list.reject(&:ipv4_loopback?)
                          .select { |a| a.ipv4? || a.ipv6_loopback? }
  reached = other_addresses.select do |address|
    Socket.tcp(address.ip_address, viewer.port, connect_timeout: 1).close
    true
  rescue SystemCallError, IOError
    false
  end
  check("start: no address but 127.0.0.1 answers " \
        "(#{other_addresses.length} tried)",
        reached.empty?, reached.map(&:ip_address).inspect)
  viewer.kill
end

# A scratch copy of the vendored three.js directory, named name.
def threejs_copy(name)
  dir = File.join(SCRATCH_DIR, name)
  FileUtils.mkdir_p(dir)
  FileUtils.cp_r(Dir[File.join(THREEJS_DIR, "*")], dir)
  dir
end

def check_content_refusals
  sums = File.read(File.join(THREEJS_DIR, "SHA256SUMS"))
  bad_dir = threejs_copy("threejs-modified")
  File.open(File.join(bad_dir, "three.core.js"), "a") { |f| f.write("\n") }
  unlisted_dir = threejs_copy("threejs-unlisted")
  File.write(File.join(unlisted_dir, "SHA256SUMS"),
             sums.lines.reject { |line| line.include?("three.module.js") }.join)
  repeated_dir = threejs_copy("threejs-repeated")
  File.write(File.join(repeated_dir, "SHA256SUMS"),
             sums + sums.lines.find { |line| line.include?("Pass.js") })
  missing_dir = threejs_copy("threejs-missing-example")
  FileUtils.rm(File.join(missing_dir, "examples/jsm/shaders/CopyShader.js"))

  cases = [["a vendored file whose hash does not match", bad_dir,
            "three.core.js has SHA-256 "],
           ["a vendored file SHA256SUMS does not list", unlisted_dir,
            "three.module.js is not listed in SHA256SUMS"],
           ["a SHA256SUMS that lists a name twice", repeated_dir,
            "is listed twice"],
           ["a missing example module", missing_dir,
            "examples/jsm/shaders/CopyShader.js"],
           ["a missing three.js directory", File.join(SCRATCH_DIR, "none"),
            "cannot read "]]
  concurrently(cases) do |name, dir, expected|
    viewer = Viewer.new(threejs_dir: dir)
    viewer.write(Feed.hello)
    status = viewer.wait(START_SECONDS)
    viewer.kill
    check("start: #{name}: exit 1, nothing reported",
          status&.exitstatus == 1 && viewer.log.include?(expected) &&
          viewer.read_report(5) == "",
          "status #{status.inspect}, log #{viewer.log.inspect}")
  end

  viewer = Viewer.new
  viewer.write(Feed.hello(model: "cm-2a") + Feed.state(1))
  status = viewer.wait(START_SECONDS)
  viewer.kill
  check("start: a model without a geometry row is refused at HELLO",
        status&.exitstatus == 1 &&
        viewer.log.include?("model cm-2a has no geometry row") &&
        viewer.read_report(5) == "",
        "status #{status.inspect}, log #{viewer.log.inspect}")
end

# ---- The report ----------------------------------------------------------

def check_report
  # The viewer has listened, and so got as far as it can without HELLO,
  # once its start line is in the log; give a viewer that wrongly
  # reported early a moment more to show it.
  viewer = Viewer.new
  listening = wait_until(START_SECONDS) { viewer.log.include?("listening on") }
  sleep(0.2)
  early = !listening || viewer.report_ready?
  viewer.write(Feed.hello + Feed.state(1))
  report = viewer.read_report(START_SECONDS)
  accepted = viewer.take_report(report)
  check("report: nothing before HELLO, then exactly one line and end of file",
        !early && accepted, report.inspect)
  return viewer.kill unless accepted

  answer = get(viewer, "")
  check("report: the server answers at the URL", answer&.status == 200,
        "status #{answer&.status.inspect}")

  second = Viewer.new.start_serving
  check("report: two starts draw different tokens",
        second.token != viewer.token, "both drew the same token")
  [viewer, second].each(&:kill)
  logged = [viewer, second].count { |v| v.log.include?(v.token) }
  check("report: the token is in no line of the viewer's standard error",
        logged.zero?, "in the log of #{logged} of 2 viewers")
end

# ---- The channel ---------------------------------------------------------

LIGHTS_8K = 512

def check_channel_content
  configuration = "model cm-2\nprocessors 16384\nsequencers 2\n" \
                  "fpu wtl3164 64\n"
  hello = Feed.hello(processors: 16_384, sequencers: 2, flags: 1 | 4 | 8,
                     title: "CM-2a", symbols_sha256: "\xc3".b * 32,
                     configuration: configuration)
  viewer = Viewer.new.start_serving(hello: hello,
                                    catalogue: Feed.catalogue(1,
                                                              sequencers: 2))
  model = JSON.parse(get(viewer, "model.json").body)
  machine = model["machine"]
  check("channel: model.json carries HELLO's identity, its title, its " \
        "configuration as pairs in order and its symbol file",
        model["format"] == "cm2-panel-model 5" &&
        machine == { "model" => "cm-2", "processors" => 16_384,
                     "sequencers" => 2, "first_chip" => 0, "lights" => 1024,
                     "lights_per_section" => 512, "clock_hz" => 7_000_000,
                     "memory_bits" => 65_536, "chip" => "beta",
                     "configuration_sha256" => "5a" * 32, "paced" => true,
                     "frame_period_ns" => 16_666_667, "title" => "CM-2a",
                     "configuration" => [["model", "cm-2"],
                                         ["processors", "16384"],
                                         ["sequencers", "2"],
                                         ["fpu", "wtl3164 64"]],
                     "symbols" => { "given" => true, "known" => true,
                                    "sha256" => "c3" * 32 } },
        machine.inspect)
  check("channel: model.json lists the CATALOGUE's entries as " \
        "statistics, each field as its word",
        model["statistics"] == [
          { "name" => "ififo-level", "title" => "input FIFO",
            "unit" => "words", "kind" => "level", "origin" => "machine",
            "group" => "sequencer", "scope" => "sequencer",
            "full_scale" => 512 },
          { "name" => "warnings", "title" => "warnings", "unit" => "count",
            "kind" => "total", "origin" => "emulator", "group" => "evidence",
            "scope" => "machine", "full_scale" => 0 }
        ],
        model["statistics"].inspect)
  chips = model["lights"].map { |l| l["chip"] }
  sections = model["lights"].map { |l| l["section"] }
  check("channel: model.json lists every light in chip order with its " \
        "section, and no other position",
        chips == (0...1024).to_a &&
        sections == Array.new(1024) { |c| c / 512 } &&
        !model.key?("dark"),
        "#{chips.length} lights, chips #{chips.minmax.inspect}, " \
        "sections #{sections.tally.inspect}, keys #{model.keys.inspect}")

  stream = EventStream.new(viewer)
  stream.pump(10) { |events| events.length >= 1 }
  duty = Array.new(1024) { |i| (i * 13) & 255 }.pack("C*")
  viewer.write(Feed.frame(3, 1024, cycle: (1 << 63) - 1,
                                   cycles: (1 << 56) - 1,
                                   time_ns: (1 << 64) - 1, running: 2,
                                   dropped: 7, duty: duty))
  stream.pump(10) { |events| events.length >= 2 }
  frame = stream.frames.last&.data
  check("channel: a frame's event carries its fields, the 64-bit ones as " \
        "decimal strings, its running sequencers as a mask, and its " \
        "duties in base64",
        stream.status == 200 && !frame.nil? &&
        frame == { "seq" => 3, "cycle" => ((1 << 63) - 1).to_s,
                   "cycles" => ((1 << 56) - 1).to_s,
                   "time_ns" => ((1 << 64) - 1).to_s, "held" => false,
                   "running" => 2, "dropped" => 7,
                   "duty" => [duty].pack("m0") },
        frame.inspect)
  check("channel: a state's event carries its name and reason",
        stream.events.first&.type == "state" &&
        stream.events.first.data == { "state" => "running", "reason" => "" },
        stream.events.first.inspect)

  # A glimpse with no STATS before it, of an unidentified store, its feed
  # codes alone.
  viewer.write(Feed.microcode(4, sequencer: 0, state: 0, address: 0xffff,
                                 flags: 0, digest: "\0" * 32,
                                 image: "\0" * 32, version: 0,
                                 dispatch_cycle: 0, model: "",
                                 layout: "alternate", release: "",
                                 routine: "", word: "SEQ=0(CONT)",
                                 macros: (1 << 64) - 1,
                                 feed: [[65_535, ""], [1, ""]]))
  stream.pump(10) { |events| events.any? { |e| e.type == "microcode" } }
  bare = stream.events.find { |e| e.type == "microcode" }&.data
  check("channel: a MICROCODE with no STATS before it is taken, its " \
        "unidentified store's fields empty and its feed as codes",
        bare == { "seq" => 4, "time_ns" => "5000", "sequencer" => 0,
                  "state" => "reset", "address" => 0xffff,
                  "identified" => false, "known" => false,
                  "other_layout" => false, "named" => false,
                  "other_build" => false, "digest" => "", "image" => "",
                  "version" => 0, "dispatch_cycle" => 0, "model" => "",
                  "layout" => "alternate", "release" => "", "routine" => "",
                  "word" => "SEQ=0(CONT)",
                  "macros" => ((1 << 64) - 1).to_s,
                  "feed" => [{ "code" => 65_535 }, { "code" => 1 }] },
        bare.inspect)

  top = (1 << 64) - 1
  viewer.write(Feed.stats(5, values: [0, 512, top], host_ns: top,
                             time_ns: 12, cycle: (1 << 63) - 1,
                             dropped: (1 << 32) - 1))
  stream.pump(10) { |events| events.any? { |e| e.type == "stats" } }
  stats = stream.events.find { |e| e.type == "stats" }&.data
  check("channel: a STATS's event carries its fields and its values in " \
        "catalogue order, the 64-bit ones as decimal strings",
        stats == { "seq" => 5, "host_ns" => top.to_s, "time_ns" => "12",
                   "cycle" => ((1 << 63) - 1).to_s,
                   "dropped" => (1 << 32) - 1,
                   "values" => ["0", "512", top.to_s] },
        stats.inspect)

  # A glimpse of a known image, named, of another build, with a feed of
  # a name and a code; its strings escaped by JSON.generate.
  viewer.write(Feed.microcode(6, sequencer: 1, flags: 1 | 2 | 4 | 8 | 16,
                                 routine: "wait\"\\loop",
                                 word: "SEQ=1(A\"B)"))
  stream.pump(10) do |events|
    events.count { |e| e.type == "microcode" } >= 2
  end
  named = stream.events.select { |e| e.type == "microcode" }.last&.data
  check("channel: a MICROCODE's event carries its fields, its flags as " \
        "booleans, its hashes in hexadecimal, its strings escaped and its " \
        "feed newest first",
        named == { "seq" => 6, "time_ns" => "5000", "sequencer" => 1,
                   "state" => "running", "address" => 0x1234,
                   "identified" => true, "known" => true,
                   "other_layout" => true, "named" => true,
                   "other_build" => true, "digest" => "11" * 32,
                   "image" => "22" * 32, "version" => 6104,
                   "dispatch_cycle" => 16, "model" => "cm-2",
                   "layout" => "primary", "release" => "CMOST 6.1.1",
                   "routine" => "wait\"\\loop", "word" => "SEQ=1(A\"B)",
                   "macros" => "5",
                   "feed" => [{ "name" => "add" }, { "code" => 77 }] },
        named.inspect)
  stream.close

  # A stream that opens late takes the frame, the sample, each
  # sequencer's glimpse, then the state.
  late = EventStream.new(viewer)
  late.pump(10) { |events| events.length >= 5 }
  check("channel: a stream that opens late takes the latest frame, then " \
        "the latest sample, then each glimpse, then the state",
        late.events.map(&:type) ==
          ["frame", "stats", "microcode", "microcode", "state"],
        late.events.map(&:type).inspect)
  late.close
  viewer.kill

  check("channel: the largest message, a frame of 4,096 lights, is " \
        "4,144 bytes",
        Feed.frame(2, 4096).bytesize == Channel::MESSAGE_MAX &&
        Channel::MESSAGE_MAX == 4144,
        "frame #{Feed.frame(2, 4096).bytesize} bytes, " \
        "MESSAGE_MAX #{Channel::MESSAGE_MAX}")
end

# Each rule of the channel broken in turn, after a valid HELLO where the
# rule is not HELLO's own. Each case gives the bytes and the field the
# viewer's line must name.
def channel_rule_cases
  hello = Feed.hello
  good_frame = ->(seq, **opts) { Feed.frame(seq, LIGHTS_8K, **opts) }
  {
    "a bad magic" => [Feed.hello(magic: "CM2Q"), "magic"],
    "a bad version" => [Feed.hello(version: 1), "version"],
    "an unknown type, 7" => [hello + Feed.header(7, 3080, 1), "type"],
    "a FRAME before HELLO" => [good_frame.call(0), "type"],
    "a STATE before HELLO" => [Feed.state(0), "type"],
    "a CATALOGUE before HELLO" => [Feed.catalogue(0), "type"],
    "a second HELLO" => [hello + Feed.hello(sequence: 1), "type"],
    "a HELLO whose length is not 1,184" =>
      [Feed.hello(length: 1183), "length"],
    "a STATS length above 4,128" =>
      [hello + Feed.header(5, 4129, 1), "length"],
    "a frame length one too large" =>
      [hello + good_frame.call(1, length: 32 + LIGHTS_8K + 1), "length"],
    "a STATE length of 73" =>
      [hello + Feed.header(3, 73, 1) + ("\0" * 73), "length"],
    "a HELLO whose sequence is not 0" => [Feed.hello(sequence: 1), "sequence"],
    "a sequence gap" => [hello + Feed.state(2), "sequence"],
    "a repeated sequence" =>
      [hello + Feed.state(1) + Feed.state(1), "sequence"],
    "a model with an uppercase letter" => [Feed.hello(model: "CM-2"), "model"],
    "an empty model" => [Feed.hello(model: ""), "model"],
    "a model of 16 characters" => [Feed.hello(model: "a" * 16), "model"],
    "a model with a byte after its padding" =>
      [Feed.hello(model: "cm-2\0\0x"), "model"],
    "a bad chip name" => [Feed.hello(chip: "eu nuch"), "chip"],
    "a processor count the configuration refuses" =>
      [Feed.hello(processors: 4096, lights: 256), "processors"],
    "a partition the configuration refuses" =>
      [Feed.hello(processors: 8192, sequencers: 2), "sequencers"],
    "a first chip other than 0" => [Feed.hello(first_chip: 1), "first_chip"],
    "a clock the configuration refuses" =>
      [Feed.hello(clock_hz: 10_000_000), "clock_hz"],
    "a memory size the configuration refuses" =>
      [Feed.hello(memory_bits: 131_072), "memory_bits"],
    "lights not processors / 16" => [Feed.hello(lights: 511), "lights"],
    "lights_per_section not lights / sequencers" =>
      [Feed.hello(lights_per_section: 256), "lights_per_section"],
    "a frame period other than 16,666,667 ns" =>
      [Feed.hello(frame_period_ns: 16_666_666), "frame_period_ns"],
    "a HELLO flag bit 1 in version 2" => [Feed.hello(flags: 2), "flags"],
    "a HELLO flag above bit 3" => [Feed.hello(flags: 1 | 16), "flags"],
    "an empty title" => [Feed.hello(title: ""), "title"],
    "a title with a space" => [Feed.hello(title: "CM 2"), "title"],
    "a title of 16 characters" => [Feed.hello(title: "A" * 16), "title"],
    "an empty configuration" =>
      [Feed.hello(configuration: ""), "configuration"],
    "a configuration with a byte above 0x7e" =>
      [Feed.hello(configuration: "model cm-2\x7f\n"), "configuration"],
    "a configuration with a tab" =>
      [Feed.hello(configuration: "model\tcm-2\n"), "configuration"],
    "a configuration of 1,024 bytes" =>
      [Feed.hello(configuration: "x" * 1024), "configuration"],
    "a frame cycle of 2^63" =>
      [hello + good_frame.call(1, cycle: 1 << 63), "cycle"],
    "a frame of 0 cycles that is not held" =>
      [hello + good_frame.call(1, cycles: 0), "cycles"],
    "a frame of 2^56 cycles" =>
      [hello + good_frame.call(1, cycles: 1 << 56), "cycles"],
    "a held frame with cycles" =>
      [hello + good_frame.call(1, held: true, cycles: 5,
                                  duty: "\0" * LIGHTS_8K), "cycles"],
    "a held frame with a duty other than 0 or 255" =>
      [hello + good_frame.call(1, held: true, cycles: 0,
                                  duty: "\xff" * 9 + "\x07" + "\0" * 502),
       "duty[9]"],
    "a frame running a sequencer the machine lacks" =>
      [hello + good_frame.call(1, running: 2), "flags"],
    "a frame flag beyond the running bits" =>
      [Feed.hello(processors: 65_536, sequencers: 4) +
       Feed.frame(1, 4096, flags: 1 << 5), "flags"],
    "a state of 4" => [hello + Feed.state(1, state: 4), "state"],
    "a nonzero reserved word in STATE" =>
      [hello + Feed.state(1, reserved: 1), "reserved"],
    "a reason with an uppercase letter" =>
      [hello + Feed.state(1, state: 2, reason: "Stop"), "reason"],
    "a reason while running" =>
      [hello + Feed.state(1, state: 1, reason: "exit"), "reason"]
  }
end

def check_channel_rules
  concurrently(channel_rule_cases.to_a, width: 12) do |name, (bytes, field)|
    viewer = Viewer.new
    viewer.write(bytes)
    status = viewer.wait(START_SECONDS)
    line = viewer.log.lines.last.to_s
    naming = /\Acm2-panel: channel message [0-9]+: #{Regexp.escape(field)} /
    check("channel: #{name}: exit 1, one line naming #{field}",
          status&.exitstatus == 1 && line.match?(naming) &&
          viewer.log.lines.count { |l| l.include?("channel message") } == 1,
          "status #{status.inspect}, log #{viewer.log.inspect}")
    viewer.kill
  end
end

# Each statistics message the viewer sets aside, after HELLO: the
# messages, from sequence number 1 on, and what its one line in the log
# must hold.
def statistics_ignored_cases
  catalogue = Feed.catalogue(1)
  {
    "a second CATALOGUE" =>
      [catalogue + Feed.catalogue(2), "not directly after HELLO"],
    "a STATS before the CATALOGUE" =>
      [Feed.stats(1), "a STATS before the CATALOGUE"],
    "three STATS before the CATALOGUE, logged once" =>
      [Feed.stats(1) + Feed.stats(2) + Feed.stats(3),
       "a STATS before the CATALOGUE"],
    "a MICROCODE for a sequencer the machine lacks" =>
      [Feed.microcode(1, sequencer: 1), "sequencer 1"],
    "a MICROCODE of the wrong length" =>
      [Feed.header(6, 3479, 1) + Feed.microcode(1).byteslice(16, 3479),
       "length 3479"],
    "a MICROCODE known but not identified" =>
      [Feed.microcode(1, flags: 2 | 8), "flags 10"],
    "a MICROCODE of another build without a known symbol file" =>
      [Feed.microcode(1, flags: 1 | 2 | 8 | 16), "flags 27"],
    "a MICROCODE with a digest but not identified" =>
      [Feed.microcode(1, flags: 0, image: "\0" * 32, version: 0,
                         dispatch_cycle: 0, model: "", release: "",
                         routine: ""), "digest"],
    "a MICROCODE with a routine but not named" =>
      [Feed.microcode(1, flags: 1 | 2), "routine"],
    "a MICROCODE with a routine of a space" =>
      [Feed.microcode(1, routine: "wait loop"), "routine"],
    "a MICROCODE with a dispatch cycle of 19" =>
      [Feed.microcode(1, dispatch_cycle: 19), "dispatch_cycle 19"],
    "a MICROCODE with a layout of its own" =>
      [Feed.microcode(1, layout: "third"), "layout"],
    "a MICROCODE with a byte above 0x7e in its word" =>
      [Feed.microcode(1, word: "SEQ=0\x7f"), "word"],
    "a MICROCODE with an empty word" =>
      [Feed.microcode(1, word: ""), "word"],
    "a MICROCODE whose feed exceeds its count" =>
      [Feed.microcode(1, macros: 1), "feed 2"],
    "a MICROCODE whose entry holds a name and a code" =>
      [Feed.microcode(1, feed: [[5, "add"]]), "entry 0 code"],
    "a MICROCODE with an entry after its feed" =>
      [Feed.microcode(1, feed_count: 1), "entry 1"],
    "a MICROCODE with a nonzero reserved word" =>
      [Feed.microcode(1, reserved: 1), "reserved 1"],
    "a STATS of the wrong length" =>
      [catalogue + Feed.header(5, 49, 2) + Feed.stats(2).byteslice(16..) +
       "\0", "length 49"],
    "an entry unit of 6" =>
      [Feed.catalogue(1, entries: [Feed.entry(unit: 6)]), "entry 0 unit"]
  }
end

# The number of whole messages in bytes, by their headers' lengths.
def message_count(bytes)
  count = 0
  offset = 0
  while offset < bytes.bytesize
    offset += 16 + bytes.byteslice(offset + 8, 4).unpack1("V")
    count += 1
  end
  count
end

# A statistics message set aside never ends the viewer: it logs one line
# and goes on to the channel's normal end.
def check_statistics_ignored
  cases = statistics_ignored_cases.to_a
  concurrently(cases, width: 12) do |name, (bytes, text)|
    viewer = Viewer.new(limits: { "linger-ms" => 100 })
    # The final STATE follows HELLO and the case's messages.
    sequence = 1 + message_count(bytes)
    viewer.write(Feed.hello + bytes + Feed.state(sequence, state: 3,
                                                           reason: "exit"))
    viewer.end_channel
    status = viewer.wait(START_SECONDS)
    ignored = viewer.log.lines.select { |l| l.include?("ignored") }
    check("statistics: #{name}: ignored with one line, and the viewer " \
          "goes on",
          status&.exitstatus == 0 && ignored.length == 1 &&
          ignored[0].start_with?("cm2-panel: channel message ") &&
          ignored[0].include?(text) &&
          viewer.log.lines.last.to_s.start_with?("cm2-panel: the channel " \
                                                 "ended"),
          "status #{status.inspect}, log #{viewer.log.inspect}")
    viewer.kill
  end
end

def check_channel_ends
  cases = {
    "end of file before HELLO" =>
      ["", 1, "cm2-panel: channel ended before HELLO"],
    "end of file inside HELLO" =>
      [Feed.hello.byteslice(0, 40), 1,
       "cm2-panel: channel ended inside a message"],
    "end of file inside a header after HELLO" =>
      [Feed.hello + Feed.state(1).byteslice(0, 7), 1,
       "cm2-panel: channel ended inside a message"],
    "end of file inside a payload after HELLO" =>
      [Feed.hello + Feed.frame(1, LIGHTS_8K).byteslice(0, 100), 1,
       "cm2-panel: channel ended inside a message"],
    "end of file between messages after HELLO" =>
      [Feed.hello + Feed.state(1) + Feed.state(2, state: 3, reason: "exit"),
       0, "cm2-panel: the channel ended"]
  }
  concurrently(cases.to_a) do |name, (bytes, expected_status, expected_line)|
    viewer = Viewer.new(limits: { "linger-ms" => 100 })
    viewer.write(bytes)
    viewer.end_channel
    status = viewer.wait(START_SECONDS)
    check("channel: #{name}: exit #{expected_status} with its line",
          status&.exitstatus == expected_status &&
          viewer.log.lines.last.to_s.start_with?(expected_line),
          "status #{status.inspect}, log #{viewer.log.inspect}")
    viewer.kill
  end
end

# The sequence wraps from 2^32 - 1 to 0; checked on the reader itself,
# since a viewer would need 2^32 messages to reach the wrap.
def check_sequence_wrap
  last = Channel::SEQUENCE_MODULUS - 1
  stream = Feed.hello(sequence: last) + Feed.state(0) + Feed.state(1)
  reader = Channel::Reader.new(StringIO.new(stream), expected_sequence: last)
  messages = [reader.read, reader.read, reader.read, reader.read]
  check("channel: the sequence wraps from 2^32 - 1 to 0",
        messages[0].is_a?(Channel::Hello) && messages[1].sequence.zero? &&
        messages[2].sequence == 1 && messages[3].nil?,
        messages.map { |m| m&.class&.name&.split("::")&.last }.inspect +
        " sequences #{messages[1..2].map { |m| m&.sequence }.inspect}")

  reader = Channel::Reader.new(StringIO.new(Feed.hello(sequence: last) +
                                            Feed.state(last)),
                               expected_sequence: last)
  reader.read
  error = begin
    reader.read
    nil
  rescue Channel::Invalid => e
    e
  end
  check("channel: no wrap to anything but 0",
        error&.message&.include?("sequence 4294967295: not 0"), error.inspect)

  # A read that fails, as on a reset, ends the channel with one line.
  failing = Object.new
  def failing.read(_count)
    raise Errno::ECONNRESET
  end
  error = begin
    Channel::Reader.new(failing).read
    nil
  rescue Channel::Ended => e
    e
  end
  check("channel: a failed read ends the channel with one line",
        error&.message&.start_with?("cannot read the channel: ") &&
        !error.message.include?("\n"),
        error.inspect)
end

# ---- Endpoints and requests ----------------------------------------------

# The served files by name, with their paths and content types, written
# out here by hand rather than taken from the viewer's tables.
JAVASCRIPT = "text/javascript; charset=utf-8"
EXAMPLE_MODULES = ["examples/jsm/postprocessing/UnrealBloomPass.js",
                   "examples/jsm/postprocessing/Pass.js",
                   "examples/jsm/shaders/CopyShader.js",
                   "examples/jsm/shaders/LuminosityHighPassShader.js"].freeze
SERVED_FILES = {
  "" => [File.join(WEB_DIR, "index.html"), "text/html; charset=utf-8"],
  "panel.css" => [File.join(WEB_DIR, "panel.css"), "text/css; charset=utf-8"],
  "panel.js" => [File.join(WEB_DIR, "panel.js"), JAVASCRIPT],
  "stats.js" => [File.join(WEB_DIR, "stats.js"), JAVASCRIPT],
  "scene.js" => [File.join(WEB_DIR, "scene.js"), JAVASCRIPT],
  "orbit.js" => [File.join(WEB_DIR, "orbit.js"), JAVASCRIPT],
  "shapes.js" => [File.join(WEB_DIR, "shapes.js"), JAVASCRIPT],
  "three.module.js" => [File.join(THREEJS_DIR, "three.module.js"), JAVASCRIPT],
  "three.core.js" => [File.join(THREEJS_DIR, "three.core.js"), JAVASCRIPT],
  **EXAMPLE_MODULES.to_h do |name|
    [name, [File.join(THREEJS_DIR, name), JAVASCRIPT]]
  end
}.freeze

def check_endpoints(viewer)
  SERVED_FILES.each do |name, (path, type)|
    response = get(viewer, name)
    check("endpoint #{name.inspect}: 200, #{type}, the file's bytes",
          response&.status == 200 &&
          response.headers.include?(["Content-Type", type]) &&
          response.headers.include?(["Connection", "close"]) &&
          response.body == File.binread(path),
          response&.raw&.byteslice(0, 300).inspect)
  end
  response = get(viewer, "model.json")
  check("endpoint model.json: 200, application/json",
        response&.status == 200 &&
        response.headers.include?(["Content-Type", "application/json"]) &&
        JSON.parse(response.body)["format"] == "cm2-panel-model 5",
        response&.raw&.byteslice(0, 300).inspect)
end

# The headers every response must carry, written out here by hand
# rather than taken from the viewer's code, so a weakened
# or missing header in the viewer fails these checks. Names compare
# without case, as HTTP's do.
REQUIRED_HEADERS = {
  "x-content-type-options" => "nosniff",
  "referrer-policy" => "no-referrer",
  "cross-origin-resource-policy" => "same-origin",
  "cross-origin-opener-policy" => "same-origin",
  "cache-control" => "no-store"
}.freeze

# The content security policy, as the set of its directives: no more and
# no fewer, so a directive loosened or added fails too.
REQUIRED_POLICY = ["default-src 'none'",
                   "script-src 'self' " \
                   "'sha256-Fcxq/EgiXIjb6eYLjJxFCcWt2wBnkAFKKiE3Dvqa/uY='",
                   "style-src 'self'", "connect-src 'self'",
                   "img-src 'none'", "base-uri 'none'",
                   "form-action 'none'", "frame-ancestors 'none'"].sort.freeze

# What is wrong with a response's security headers: one entry per header
# that is missing, repeated or not exactly its required value.
def security_header_problems(response)
  return ["no response"] if response.nil?

  values = response.headers.group_by { |name, _| name.downcase }
                   .transform_values { |pairs| pairs.map(&:last) }
  problems = REQUIRED_HEADERS.filter_map do |name, value|
    found = values.fetch(name, [])
    "#{name}: #{found.inspect}" unless found == [value]
  end
  policies = values.fetch("content-security-policy", [])
  directives = policies.first.to_s.split(";").map(&:strip)
                       .reject(&:empty?).sort
  unless policies.length == 1 && directives == REQUIRED_POLICY
    problems << "content-security-policy: #{policies.inspect}"
  end
  problems
end

def check_headers(viewer)
  responses = {
    "a page" => get(viewer, ""),
    "a 400" => get(viewer, "", host: "evil.example"),
    "a 404" => get(viewer, "nothing"),
    "a 405" => exchange(viewer.port, "POST /#{viewer.token}/ HTTP/1.1\r\n" \
                                     "Host: 127.0.0.1:#{viewer.port}\r\n\r\n")
  }
  stream = EventStream.new(viewer)
  stream.pump(10) { |events| !events.empty? }
  responses["an event stream"] = parse_response(stream.raw)
  stream.close
  responses.each do |name, response|
    problems = security_header_problems(response)
    check("headers: #{name} carries the policy and the other fixed headers",
          problems.empty?, problems.join("\n"))
  end
  event_head = stream.raw.split("\r\n\r\n", 2)
  check("headers: the event stream is text/event-stream and starts with " \
        "retry: 1000",
        event_head[0].include?("\r\nContent-Type: text/event-stream\r\n") &&
        event_head[1].to_s.start_with?("retry: 1000\n\n"),
        stream.raw.byteslice(0, 300).inspect)
end

HEAD_MS = 1000

# Header lines that fill a head up to a line count.
def filler_headers(count)
  (1..count).map { |i| "X-#{i}: y\r\n" }.join
end

def check_request_refusals(viewer)
  port = viewer.port
  token = viewer.token
  host = "Host: 127.0.0.1:#{port}\r\n"
  get_line = "GET /#{token}/ HTTP/1.1\r\n"
  other_token = token.tr("0-9a-f", "1-9a-f0")
  cases = {
    "a head over 8 KiB" =>
      ["#{get_line}#{host}X-Pad: #{'a' * 8200}\r\n\r\n", 400],
    "33 header lines" =>
      ["#{get_line}#{host}#{filler_headers(32)}\r\n", 400],
    "32 header lines" =>
      ["#{get_line}#{host}#{filler_headers(31)}\r\n", 200],
    "a bare LF" => ["GET /#{token}/ HTTP/1.1\n#{host}\r\n", 400],
    "a bare CR" => ["#{get_line}X-A: b\rc\r\n#{host}\r\n", 400],
    "a folded header" => ["#{get_line}#{host}X-A: b\r\n c\r\n\r\n", 400],
    "a header name with a separator" =>
      ["#{get_line}#{host}X(A): b\r\n\r\n", 400],
    "a space before a header's colon" =>
      ["#{get_line}#{host}X-A : b\r\n\r\n", 400],
    "a non-ASCII byte" => ["#{get_line}#{host}X-A: \xc3\xa9\r\n\r\n".b, 400],
    "a NUL byte" => ["#{get_line}#{host}X-A: \0\r\n\r\n", 400],
    "Content-Length" => ["#{get_line}#{host}Content-Length: 0\r\n\r\n", 400],
    "Transfer-Encoding" =>
      ["#{get_line}#{host}transfer-encoding: chunked\r\n\r\n", 400],
    "no Host" => ["#{get_line}\r\n", 400],
    "a foreign Host" => ["#{get_line}Host: evil.example:#{port}\r\n\r\n", 400],
    "a repeated Host" => ["#{get_line}#{host}#{host}\r\n", 400],
    "a Host without its port" => ["#{get_line}Host: 127.0.0.1\r\n\r\n", 400],
    "a Host of localhost in another case" =>
      ["#{get_line}Host: LocalHost:#{port}\r\n\r\n", 200],
    "a Host with white space around it" =>
      ["#{get_line}Host: \t127.0.0.1:#{port} \r\n\r\n", 200],
    "HTTP/1.0" => ["GET /#{token}/ HTTP/1.0\r\n#{host}\r\n", 200],
    "HTTP/2.0" => ["GET /#{token}/ HTTP/2.0\r\n#{host}\r\n", 400],
    "two spaces in the request line" =>
      ["GET  /#{token}/ HTTP/1.1\r\n#{host}\r\n", 400],
    "a lowercase method" => ["get /#{token}/ HTTP/1.1\r\n#{host}\r\n", 405],
    "POST" => ["POST /#{token}/ HTTP/1.1\r\n#{host}\r\n", 405],
    "a wrong token of the right length" =>
      ["GET /#{other_token}/ HTTP/1.1\r\n#{host}\r\n", 404],
    "an uppercase token" =>
      ["GET /#{token.upcase}/ HTTP/1.1\r\n#{host}\r\n",
       token.match?(/[a-f]/) ? 404 : 200],
    "a short token" => ["GET /#{token[0, 31]}/ HTTP/1.1\r\n#{host}\r\n", 404],
    "no token" => ["GET / HTTP/1.1\r\n#{host}\r\n", 404],
    "a path out of the token" =>
      ["GET /#{token}/../x HTTP/1.1\r\n#{host}\r\n", 404],
    "an encoded path" =>
      ["GET /#{token}/%2e%2e/x HTTP/1.1\r\n#{host}\r\n", 404],
    "an encoded name" =>
      ["GET /#{token}/panel%2ejs HTTP/1.1\r\n#{host}\r\n", 404],
    "a query" => ["GET /#{token}/panel.js?x HTTP/1.1\r\n#{host}\r\n", 404],
    "a fragment" => ["GET /#{token}/panel.js#x HTTP/1.1\r\n#{host}\r\n", 404],
    "a doubled slash" => ["GET //#{token}/ HTTP/1.1\r\n#{host}\r\n", 404],
    "an absolute target" =>
      ["GET http://127.0.0.1:#{port}/#{token}/ HTTP/1.1\r\n#{host}\r\n", 404],
    "a file of the tree by name" =>
      ["GET /#{token}/cm2-panel HTTP/1.1\r\n#{host}\r\n", 404],
    "the SHA256SUMS file" =>
      ["GET /#{token}/SHA256SUMS HTTP/1.1\r\n#{host}\r\n", 404],
    "the page by its file name" =>
      ["GET /#{token}/index.html HTTP/1.1\r\n#{host}\r\n", 404],
    "an example module's name with a step back" =>
      ["GET /#{token}/examples/jsm/../../panel.js HTTP/1.1\r\n#{host}\r\n",
       404],
    "an example module's directory" =>
      ["GET /#{token}/examples/jsm/shaders/ HTTP/1.1\r\n#{host}\r\n", 404],
    "an example module's name with an encoded slash" =>
      ["GET /#{token}/examples%2Fjsm/shaders/CopyShader.js HTTP/1.1\r\n" \
       "#{host}\r\n", 404],
    "an example module's name with a doubled slash" =>
      ["GET /#{token}/examples//jsm/shaders/CopyShader.js HTTP/1.1\r\n" \
       "#{host}\r\n", 404],
    "an example module by its name" =>
      ["GET /#{token}/examples/jsm/shaders/CopyShader.js HTTP/1.1\r\n" \
       "#{host}\r\n", 200]
  }
  cases.each do |name, (bytes, expected)|
    response = exchange(port, bytes)
    check("request: #{name}: #{expected}",
          response&.status == expected &&
          (expected == 200 ||
           response.body == "#{expected} #{Http::STATUS_TEXT[expected]}\n"),
          response&.raw&.byteslice(0, 200).inspect)
  end

  # A head sent a byte at a time, too slowly for the head deadline,
  # which the shared viewer shortens to HEAD_MS: it is closed at the
  # deadline without an answer.
  # The bound on the read only tells a closed connection from one left
  # open. The request takes about 15 s to send whole, less than the
  # scaled bound, so a viewer that missed the deadline would answer the
  # whole request instead, and the empty answer the check wants rules
  # that out.
  socket = connect_to(port)
  started = monotonic_now
  dribble = Thread.new do
    "#{get_line}#{host}\r\n".each_char do |c|
      socket.write(c)
      sleep(0.25)
    end
  rescue SystemCallError, IOError
    nil
  end
  answer, closed = read_to_end(socket, 10)
  elapsed = monotonic_now - started
  socket.close
  dribble.join
  check("request: a head sent a byte at a time gets no answer and is " \
        "closed at the deadline",
        closed && answer.empty? && elapsed > HEAD_MS / 1000.0 * 0.9,
        "closed #{closed} after #{elapsed} s: #{answer.inspect}")
end

# Random heads: random bytes, random printable lines, and random
# requests built from good and bad parts. Each gets a fixed response or a
# closed connection, never content, and the server keeps serving.
def check_random_requests(viewer)
  random = Random.new(1988)
  port = viewer.port
  token = viewer.token
  methods = ["GET", "POST", "HEAD", "PUT", "get", "G E T", "GET\t", ""]
  targets = ["/#{token}/", "/#{token}/panel.js", "/#{token}/../etc",
             "/#{token}", "/", "*", "/#{token}/panel.js?x",
             "/#{token.reverse}/", "/#{token}/%70anel.js",
             "/#{token}//", "/#{token}/model.json/"]
  versions = ["HTTP/1.1", "HTTP/1.0", "HTTP/1.2", "http/1.1", "HTTP/1.1 ", ""]
  hosts = ["127.0.0.1:#{port}", "localhost:#{port}", "127.0.0.1",
           "evil.example", "127.0.0.1:#{port + 1}", ""]
  # Half the time each part of a built request is a good one, so some
  # requests are valid and the comparison below has content to judge.
  pick = lambda do |good, all|
    (random.rand < 0.5 ? good : all).sample(random: random)
  end
  bad_responses = []
  content_responses = []
  valid_requests = 0
  150.times do |i|
    bytes = case i % 3
            when 0
              Array.new(random.rand(1..600)) { random.rand(256) }.pack("C*") +
              "\r\n\r\n"
            when 1
              Array.new(random.rand(1..12)) do
                Array.new(random.rand(0..80)) { random.rand(0x20..0x7e) }
                     .pack("C*")
              end.join("\r\n") + "\r\n\r\n"
            else
              line = "#{pick.call(['GET'], methods)} " \
                     "#{pick.call(targets.first(2), targets)} " \
                     "#{pick.call(versions.first(2), versions)}"
              header_count = random.rand < 0.5 ? 1 : random.rand(0..3)
              headers = Array.new(header_count) do
                "Host: #{pick.call(hosts.first(2), hosts)}"
              end
              "#{line}\r\n#{headers.join("\r\n")}\r\n\r\n"
            end
    response = exchange(port, bytes, seconds: 6)
    next if response.nil?

    if response.status == 200
      # Only a well-formed GET of a fixed name with the right Host and
      # token may get content.
      valid = Regexp.new("\\AGET /#{token}/(?:panel\\.js)? " \
                         "HTTP/1\\.[01]\r\n" \
                         "Host: (?:127\\.0\\.0\\.1|localhost):#{port}" \
                         "\r\n\r\n\\z")
      if bytes.match?(valid)
        valid_requests += 1
      else
        content_responses << bytes.inspect
      end
    elsif !Http::ERROR_RESPONSES.value?(response.raw)
      bad_responses << [bytes.inspect, response.raw.byteslice(0, 100)]
    end
  end
  check("request: random heads get only the fixed responses",
        bad_responses.empty?, bad_responses.first(3).inspect)
  check("request: random heads get content only for valid requests " \
        "(#{valid_requests} of them)",
        content_responses.empty? && valid_requests.positive?,
        content_responses.first(3).inspect)
  answer = get(viewer, "")
  check("request: the server keeps serving after the random heads",
        answer&.status == 200, "status #{answer&.status.inspect}")
end

# A peer that never makes the server wait: each read returns one more
# byte of its bytes and each write takes one byte, both after a pause,
# like a client that keeps up just enough. Only a deadline checked on
# every turn of the read and write loops ends an exchange with it in
# time.
class TricklingPeer
  PAUSE = 0.02

  def initialize(bytes = "")
    @bytes = bytes.b
    @offset = 0
  end

  def read_nonblock(_maximum, exception: true)
    sleep(PAUSE)
    return nil if @offset >= @bytes.bytesize

    @offset += 1
    @bytes.byteslice(@offset - 1, 1)
  end

  def write_nonblock(_bytes, exception: true)
    sleep(PAUSE)
    1
  end
end

# The trickling checks bound how long an exchange with a TricklingPeer
# takes by trickle_bound, and give the peer three times that much to
# trickle, so that an exchange that waited for all of it fails the bound.
def check_deadlines
  request = "GET / HTTP/1.1\r\nHost: 127.0.0.1:1\r\n\r\n"
  trickle_bound = time_bound(0.5)
  trickle_bytes = (3 * trickle_bound / TricklingPeer::PAUSE).ceil
  trickled_request = "GET / HTTP/1.1\r\nHost: 127.0.0.1:1\r\n" \
                     "X-Padding: #{'a' * trickle_bytes}\r\n\r\n"

  ours, theirs = UNIXSocket.pair
  theirs.write(request)
  head = Http.read_head(ours, 8192, monotonic_now + time_bound(5))
  check("deadline: a head that arrives in time is read", head == request,
        head.inspect)
  theirs.write(request)
  head = Http.read_head(ours, 8192, monotonic_now - 1)
  check("deadline: a head already buffered when the deadline has passed " \
        "is not read", head == :timeout, head.inspect)
  [ours, theirs].each(&:close)

  started = monotonic_now
  head = Http.read_head(TricklingPeer.new(trickled_request), 8192,
                        started + 0.1)
  elapsed = monotonic_now - started
  check("deadline: a head that trickles in without a pause past the " \
        "deadline is not read",
        head == :timeout && elapsed < trickle_bound,
        "#{head.inspect} after #{elapsed} s")

  limits = Cm2panel::Limits.parse(["write-ms=100"])
  server = Cm2panel::Server.new(listener: nil, reader: nil, responses: {},
                                limits: limits, port: 1, token: "")
  ours, theirs = UNIXSocket.pair
  written = server.send(:write_all, ours, "event")
  check("deadline: a write the client takes in time succeeds",
        written == true && theirs.read(5) == "event", written.inspect)
  [ours, theirs].each(&:close)

  started = monotonic_now
  written = server.send(:write_all, TricklingPeer.new, "x" * trickle_bytes)
  elapsed = monotonic_now - started
  check("deadline: a write that trickles out past the write limit fails",
        written == false && elapsed < trickle_bound,
        "#{written.inspect} after #{elapsed} s")
end

def check_host_forms
  allowed = [["127.0.0.1", 80], ["LOCALHOST", 80], ["127.0.0.1:80", 80]]
  refused = [["127.0.0.1", 8080], ["localhost", 8080], ["127.0.0.1:080", 80],
             ["127.0.0.2:80", 80], ["[::1]:80", 80]]
  wrong = allowed.reject { |host, port| Http.own_host?(host, port) } +
          refused.select { |host, port| Http.own_host?(host, port) }
  check("host: 127.0.0.1 and localhost alone are allowed only for port 80",
        wrong.empty?, "judged wrongly: #{wrong.inspect}")
end

# ---- Limits --------------------------------------------------------------

def check_connection_limit
  # The connections limit, lowered, held by event streams that have each
  # received their first event. A stream is counted until it ends and has
  # no deadline to expire, so however slowly the host runs, one more
  # connection finds every slot taken. The keepalive is shortened so a
  # stream's thread finds its client gone soon after the client closes.
  limit = 3
  viewer = Viewer.new(limits: { "connections" => limit,
                                "keepalive-ms" => 200 }).start_serving
  holders = Array.new(limit) { EventStream.new(viewer) }
  holders.each { |s| s.pump(10) { |events| !events.empty? } }
  acknowledged = holders.count { |s| s.status == 200 && !s.events.empty? }

  extra = connect_to(viewer.port)
  begin
    write_within(extra, "GET /#{viewer.token}/ HTTP/1.1\r\n" \
                        "Host: 127.0.0.1:#{viewer.port}\r\n\r\n", 5)
  rescue SystemCallError
    nil # closed before the request was written: unanswered all the same
  end
  answer, closed = read_to_end(extra, 10)
  extra.close
  check("limits: a connection beyond the connections limit is closed " \
        "unanswered",
        acknowledged == limit && closed && answer.empty?,
        "#{acknowledged} of #{limit} streams acknowledged; closed " \
        "#{closed}: #{answer.byteslice(0, 100).inspect}")

  holders.each(&:close)
  served = wait_until(10) { get(viewer, "")&.status == 200 }
  check("limits: the server serves again once connections close", served,
        "no 200 within #{time_bound(10)} s")
  viewer.kill
end

def check_stream_limit
  viewer = Viewer.new.start_serving
  streams = Array.new(8) { EventStream.new(viewer) }
  streams.each { |s| s.pump(10) { |events| !events.empty? } }
  ninth = EventStream.new(viewer)
  ninth.pump(10) { false }
  check("limits: the ninth event stream gets 503",
        streams.all? { |s| s.status == 200 } && ninth.status == 503 &&
        ninth.closed?,
        "statuses #{streams.map(&:status)}, ninth #{ninth.status}")
  problems = security_header_problems(parse_response(ninth.raw))
  check("headers: a 503 carries the policy and the other fixed headers",
        problems.empty?, problems.join("\n"))
  (streams + [ninth]).each(&:close)
  viewer.kill
end

LIGHTS_64K = 4096

def hello_64k
  Feed.hello(processors: 65_536, sequencers: 4)
end

# A client that stops reading is dropped after the write limit, while a
# client that reads keeps receiving.
#
# Each frame is sent only once the reading client has received the one
# before, so no two frames coalesce and the stalled stream's thread has
# every one to write. Frames go on until the stalled stream's slot is
# free again, which a probe stream sees as a 200 instead of a 503 with
# the event-streams limit lowered to 2; so the stalled socket fills,
# however large the host's socket buffers are, and the check waits for
# the drop instead of guessing its time.
def check_stalled_client
  viewer = Viewer.new(limits: { "write-ms" => 500, "event-streams" => 2 })
                 .start_serving(hello: hello_64k)
  stalled = EventStream.new(viewer, receive_buffer: 4096)
  reading = EventStream.new(viewer)
  [stalled, reading].each { |s| s.pump(10) { |events| !events.empty? } }

  seq = 2
  dropped = false
  kept_up = true
  deadline = monotonic_now + time_bound(120)
  until dropped || !kept_up || monotonic_now > deadline
    viewer.write(Feed.frame(seq, LIGHTS_64K))
    reading.pump(10) { last_seq(reading) == seq }
    kept_up = last_seq(reading) == seq
    seq += 1
    next unless (seq % 16).zero?

    probe = EventStream.new(viewer)
    probe.pump(10) { probe.status }
    dropped = probe.status == 200
    probe.close
  end
  frames_sent = seq - 2

  # The stalled client reads what was written before the drop, then the
  # end of the stream. The frame whose write was cut off is not whole,
  # so fewer frames arrive than were sent.
  stalled.pump(30)
  check("limits: a stream whose client stops reading is dropped after the " \
        "write limit (#{stalled.frames.length} of #{frames_sent} frames " \
        "reached it)",
        dropped && stalled.closed? && stalled.frames.length < frames_sent,
        "dropped #{dropped} after #{frames_sent} frames; stalled closed " \
        "#{stalled.closed?} with #{stalled.frames.length} frames")
  check("limits: a client that reads keeps receiving meanwhile",
        kept_up && reading.frames.length == frames_sent && !reading.closed?,
        "#{reading.frames.length} of #{frames_sent} frames, last " \
        "#{last_seq(reading).inspect}, closed #{reading.closed?}")
  [stalled, reading].each(&:close)
  viewer.kill
end

# A client that falls behind receives the latest frame, not a backlog.
# It reads nothing while the frames are sent, then reads to the newest.
# The write limit is the default 10 s, so however long the host takes,
# the pause does not get the stream dropped.
def check_paused_client
  viewer = Viewer.new.start_serving(hello: hello_64k)
  paused = EventStream.new(viewer, receive_buffer: 4096)
  paused.pump(10) { |events| !events.empty? }

  frames_sent = 600
  frames_sent.times { |i| viewer.write(Feed.frame(2 + i, LIGHTS_64K)) }
  newest = 1 + frames_sent
  paused.pump(30) { last_seq(paused) == newest }
  received = paused.frames.length
  check("limits: a stream that falls behind gets the latest frame, not " \
        "a backlog (#{received} of #{frames_sent} frames reached it)",
        last_seq(paused) == newest && received < frames_sent / 2 &&
        !paused.closed?,
        "received #{received} of #{frames_sent}, last " \
        "#{last_seq(paused).inspect}, closed #{paused.closed?}")
  paused.close
  viewer.kill
end

# ---- Order of frames and states, and the end of a run --------------------

# Every wait here polls for what the viewer has written, so a loaded host
# only makes the checks slower. The one timing that is itself the
# subject, the viewer's exit after the channel's end, runs with the
# linger shortened to 500 ms: the exit must come no earlier than the
# linger, and within time_bound(2) s.
def check_order
  latches = Array.new(LIGHTS_64K) { |i| i.odd? }
  viewer = Viewer.new.start_serving(hello: hello_64k)

  # A probe stream that has seen the frame and the state shows the viewer
  # has stored both before the late stream opens.
  probe = EventStream.new(viewer)
  probe.pump(10) { |events| events.length >= 1 }
  viewer.write(Feed.frame(2, LIGHTS_64K) + Feed.state(3, state: 1))
  probe.pump(10) { |events| events.length >= 3 }
  late = EventStream.new(viewer)
  late.pump(10) { |events| events.length >= 2 }
  check("order: a stream that opens after a frame and a state gets the " \
        "frame first",
        probe.events.length == 3 &&
        late.events.map(&:type) == ["frame", "state"] &&
        late.events.first.data["seq"] == 2,
        "probe #{probe.events.map(&:type)}, late #{late.events.map(&:type)}")
  [probe, late].each(&:close)

  # A stream held behind: its client stops reading, with a receive buffer
  # too small for one frame, while the channel delivers frames, the held
  # frame and the final STATE. Once a reading stream has the final state,
  # every message is stored, and the held stream reads again, with the
  # channel still open, so the linger after its end bounds nothing here.
  behind = EventStream.new(viewer, receive_buffer: 4096)
  behind.pump(10) { |events| events.length >= 2 }
  reading = EventStream.new(viewer)
  reading.pump(10) { |events| events.length >= 2 }
  frames_sent = 300
  seq = 4
  frames_sent.times do
    viewer.write(Feed.frame(seq, LIGHTS_64K))
    reading.pump(0.001, scaled: false)
    seq += 1
  end
  held_seq = seq
  viewer.write(Feed.held_frame(held_seq, LIGHTS_64K, latches) +
               Feed.state(held_seq + 1, state: 2, reason: "halt"))
  final_state = lambda do |events|
    events.last&.type == "state" && events.last.data["state"] == "stopped"
  end
  reading.pump(30, &final_state)
  behind.pump(30, &final_state)
  burst_frames = behind.frames.count do |frame|
    frame.data["seq"] > 2 && !frame.data["held"]
  end

  # A stream that asks after the channel's end. It connects before the
  # end, so the linger need not also cover a connect on a loaded host.
  after_end = EventStream.new(viewer, send_request: false)
  viewer.end_channel
  ended_at = monotonic_now
  after_end.request
  after_end.pump(30)
  behind.pump(30)
  status = viewer.wait(30)
  exited_after = monotonic_now - ended_at

  final_two = behind.events.last(2)
  check("order: a stream held behind gets the final frame, then the final " \
        "state, and nothing after",
        final_two.map(&:type) == ["frame", "state"] &&
        final_two[0].data["seq"] == held_seq && final_two[0].data["held"] &&
        final_two[1].data == { "state" => "stopped", "reason" => "halt" } &&
        behind.closed?,
        "closed #{behind.closed?}, last #{behind.events.last(3).inspect}")
  check("order: a stream held behind skips frames instead of queueing them",
        burst_frames < frames_sent,
        "#{burst_frames} of #{frames_sent} frames arrived")
  last_frame = reading.frames.last&.data
  duty = last_frame&.fetch("duty")&.unpack1("m0")
  check("order: the final frame gives each light its latch",
        duty == latches.map { |lit| lit ? 255 : 0 }.pack("C*"),
        "last frame #{last_frame&.reject { |key, _| key == 'duty' }}")
  check("order: a stream that asks after end of file gets the final frame, " \
        "then the final state",
        after_end.events.map(&:type) == ["frame", "state"] &&
        after_end.events.first.data["seq"] == held_seq,
        "#{after_end.events.map(&:type)}, error #{after_end.error.inspect}")
  check("end: after the channel's end the viewer serves for the linger, " \
        "then exits 0",
        status&.exitstatus == 0 && exited_after >= 0.9,
        "status #{status.inspect} after #{exited_after} s")
  [behind, reading, after_end].each(&:close)
  viewer.kill

  viewer = Viewer.new(limits: { "linger-ms" => 500 }).start_serving
  probe = EventStream.new(viewer)
  probe.pump(10) { |events| events.length >= 1 }
  viewer.write(Feed.state(2, state: 3, reason: "not-begun"))
  probe.pump(10) { |events| events.length >= 2 }
  stream = EventStream.new(viewer, send_request: false)
  viewer.end_channel
  ended_at = monotonic_now
  stream.request
  stream.pump(30)
  status = viewer.wait(30)
  exited_after = monotonic_now - ended_at
  check("order: with no final frame a stream gets the final state alone",
        stream.events.map(&:type) == ["state"] &&
        stream.events.first.data == { "state" => "ended",
                                      "reason" => "not-begun" },
        "#{stream.events.inspect}, error #{stream.error.inspect}")
  check("end: the viewer exits 0 after its 500 ms linger and within " \
        "#{time_bound(2)} s of the channel's end",
        status&.exitstatus == 0 && exited_after >= 0.45 &&
        exited_after < time_bound(2),
        "status #{status.inspect} after #{exited_after} s")
  [probe, stream].each(&:close)
  viewer.kill
end

def check_keepalive
  viewer = Viewer.new(limits: { "keepalive-ms" => 200 }).start_serving
  stream = EventStream.new(viewer)
  stream.pump(10) { stream.raw.include?(": keepalive\n\n") }
  tail = stream.raw.byteslice([stream.raw.bytesize - 100, 0].max, 100)
  check("streams: a quiet stream gets a keepalive comment",
        stream.raw.include?(": keepalive\n\n"),
        "#{stream.raw.bytesize} bytes, ending #{tail.inspect}")
  stream.close
  viewer.kill
end

# ---- Layout --------------------------------------------------------------

# The HELLO of a CM-2 of a size the configuration accepts.
def layout_hello(processors, sequencers)
  Channel::Hello.new(model: "cm-2", chip: "beta", processors: processors,
                     sequencers: sequencers, first_chip: 0,
                     lights: processors / 16,
                     lights_per_section: processors / 16 / sequencers,
                     clock_hz: 7_000_000, memory_bits: 65_536,
                     frame_period_ns: 16_666_667, paced: false,
                     configuration_sha256: "00" * 32, title: "CM-2",
                     configuration: [["model", "cm-2"]],
                     symbols_given: false, symbols_known: false,
                     symbols_sha256: "")
end

# The largest catalogue: 48 entries scoped per sequencer, each with the
# longest name and title.
def largest_catalogue(sequencers)
  entries = Array.new(48) do |i|
    { name: format("%023d", i), title: "t" * 31, unit: "words",
      kind: "level", origin: "machine", group: "sequencer",
      scope: "sequencer", full_scale: (1 << 32) - 1 }
  end
  Channel::Catalogue.new(sequence: 1, entries: entries,
                         values: 48 * sequencers)
end

def check_layout
  knob_settings = [:top_first, :bottom_first].product([false, true])
  failures = []
  Channel::MACHINES.each do |processors, sequencers|
    lights = processors / 16
    knob_settings.each do |strip_order, rear_mirrored|
      knobs = Layout::CM2_CABINET[:knobs].merge(strip_order: strip_order,
                                                rear_mirrored: rear_mirrored)
      positions = (0...Layout::CABINET_CHIPS).map do |m|
        Layout.light_position("cm-2", m, knobs)
      end
      slots = Layout::CM2_CABINET[:slots]
      unless positions.uniq.length == Layout::CABINET_CHIPS
        failures << "#{processors}/#{sequencers} #{strip_order} " \
                    "#{rear_mirrored}: positions not distinct"
      end
      outside = positions.reject do |p|
        (0...8).cover?(p[:face]) && (0...slots.length).cover?(p[:column]) &&
          (0...32).cover?(p[:row]) && !slots[p[:column]].nil?
      end
      unless outside.empty?
        failures << "#{processors}/#{sequencers}: #{outside.first} outside"
      end
      sections = (0...lights).map do |c|
        Layout.section_of(c, lights / sequencers)
      end
      unless sections.tally.values.uniq == [lights / sequencers] &&
             sections.max == sequencers - 1
        failures << "#{processors}/#{sequencers}: sections #{sections.tally}"
      end
    end
  end
  check("layout: every chip has a distinct position inside its face, never " \
        "a slot without lights, for every machine and strip knob",
        failures.empty?, failures.first(3).inspect)

  bad_order = (0...8).to_a.permutation.find do |order|
    positions = order.map do |s|
      Layout::CM2_CABINET[:knobs][:subcube_position][s]
    end
    knobs = Layout::CM2_CABINET[:knobs].merge(subcube_position: positions)
    frames = (0...8).map { |s| Layout.face_frame("cm-2", s, knobs) }
    frames.map { |f| f[:center] }.uniq.length != 8 ||
      frames.any? do |f|
        facing_front = f[:center][2].positive? && f[:right] == [1, 0, 0]
        (f[:side] == "front") != facing_front
      end
  end
  check("layout: every subcube_position permutation gives eight distinct " \
        "faces, front faces facing +z and rear faces -z", bad_order.nil?,
        "permutation #{bad_order.inspect}")

  first = Layout.light_position("cm-2", 0)
  last = Layout.light_position("cm-2", 4095)
  check("layout: chip 0 is at the top of the rightmost slot of face 0",
        first == { face: 0, column: 19, row: 0 } &&
        last == { face: 7, column: 7, row: 31 },
        "chip 0 #{first}, chip 4095 #{last}")

  Channel::MACHINES.each do |processors, sequencers|
    document = Layout.model_document(layout_hello(processors, sequencers),
                                     largest_catalogue(sequencers))
    json = JSON.generate(document)
    positions = document[:lights].map { |p| [p[:face], p[:column], p[:row]] }
    chips = document[:lights].map { |l| l[:chip] }
    format_1_fields = [:boxes, :extra_m, :dark].select { |k| document.key?(k) }
    check("layout: model.json for #{processors}/#{sequencers} is format 5 " \
          "and lists each of the machine's chips once and no other, with " \
          "the largest catalogue in " \
          "#{json.bytesize} bytes",
          document[:format] == "cm2-panel-model 5" &&
          chips == (0...processors / 16).to_a &&
          positions.uniq.length == chips.length &&
          format_1_fields.empty? && json.bytesize <= 300_000,
          "#{chips.length} lights, #{positions.uniq.length} distinct " \
          "positions, format 1 fields #{format_1_fields.inspect}")
  end

  error = begin
    Layout.geometry("cm-2a")
    nil
  rescue Layout::UnknownModel => e
    e
  end
  check("layout: a model without a row is refused", !error.nil?,
        "cm-2a has a geometry row")

  names = Layout::READINGS.map { |r| r[:name] }
  incomplete = Layout::READINGS.reject do |r|
    !r[:label].empty? && r[:statement].end_with?(".")
  end
  check("layout: the readings name each of 14 readings once, with a label " \
        "and a statement",
        names == names.uniq && names.length == 14 && incomplete.empty? &&
        (names & ["status-lamps", "cabinet-exterior", "light-look",
                  "room"]).length == 4,
        "names #{names.inspect}, incomplete " \
        "#{incomplete.map { |r| r[:name] }.inspect}")
end

# ---- The cabinet's parts -------------------------------------------------

def inside_box?(part, box)
  (0..2).all? do |k|
    part[:min][k] >= box[:min][k] - 1e-9 && part[:max][k] <= box[:max][k] + 1e-9
  end
end

# Whether two boxes share interior points.
def boxes_overlap?(a, b)
  (0..2).all? do |k|
    a[:min][k] < b[:max][k] - 1e-9 && b[:min][k] < a[:max][k] - 1e-9
  end
end

# The world axes of a prism's profile coordinates and of its span, by its
# axis, as scene.js's PRISM_AXES gives them, read from its text: u and v
# are the texture axes of a box face across the axis. Empty when scene.js
# lacks the table, which fails the cabinet's checks.
def scene_prism_axes
  text = File.read(File.join(WEB_DIR, "scene.js"))
  text.scan(/^\t([xyz]): \{ u: (\d), v: (\d), w: (\d) \},?$/)
      .to_h { |axis, *indices| [axis, indices.map(&:to_i)] }
end

PRISM_PROFILE_AXES = scene_prism_axes.freeze

# The bounding box of a cabinet part's one copy, drawn where its own
# coordinates say: a box's corners; a prism's profile's extremes on its
# two profile axes and its span on its axis; a label's rectangle, facing
# +z, of no thickness.
def base_extent(part)
  case part[:kind]
  when "box"
    { min: part[:min], max: part[:max] }
  when "prism"
    u, v, w = PRISM_PROFILE_AXES.fetch(part[:axis])
    min = []
    max = []
    min[u], max[u] = part[:profile].map(&:first).minmax
    min[v], max[v] = part[:profile].map(&:last).minmax
    min[w], max[w] = part[:span]
    { min: min, max: max }
  when "label"
    half = [part[:size_m][0] / 2, part[:size_m][1] / 2, 0.0]
    { min: part[:center].zip(half).map { |c, h| c - h },
      max: part[:center].zip(half).map { |c, h| c + h } }
  end
end

# The offsets of a part's copies, written independently of scene.js's
# repeatOffsets(): every combination of one multiple of each row's step.
def copy_offsets(part)
  rows = part[:repeat] || []
  rows.reduce([[0.0, 0.0, 0.0]]) do |offsets, row|
    (0...row[:count]).flat_map do |k|
      offsets.map { |o| o.zip(row[:step]).map { |a, s| a + (k * s) } }
    end
  end
end

# The bounding box of every copy of a part.
def copy_extents(part)
  base = base_extent(part)
  copy_offsets(part).map do |offset|
    { min: base[:min].zip(offset).map(&:sum),
      max: base[:max].zip(offset).map(&:sum) }
  end
end

# The cabinet part named name; a part renamed or gone raises, so a check
# cannot pass by finding nothing.
def part_named(parts, name)
  parts.find { |part| part[:name] == name } ||
    raise(ArgumentError, "the cabinet has no part named #{name.inspect}")
end

# The bounding boxes of every copy of the part named name.
def copies_named(parts, name)
  copy_extents(part_named(parts, name))
end

# Whether a and b are equal within the layout's rounding.
def near?(a, b)
  (a - b).abs < 1e-6
end

# Whether extent lies within box on the axes given, within rounding.
def within_on?(extent, box, axes)
  axes.all? do |k|
    extent[:min][k] >= box[:min][k] - 1e-6 &&
      extent[:max][k] <= box[:max][k] + 1e-6
  end
end

# The eight subcubes' positions and boxes.
def subcube_boxes
  Layout::CM2_CABINET[:knobs][:subcube_position].map do |where|
    [where, Layout.subcube_box("cm-2", where)]
  end
end

# The material names of solids (boxes or rings, each with a material and
# perhaps face_materials) that materials lacks, as "solid: name".
def undefined_materials(solids, materials)
  solids.flat_map do |solid|
    named = [solid[:material], *(solid[:face_materials] || {}).values]
    named.reject { |name| materials.include?(name) }.map do |name|
      "#{solid[:name]}: #{name}"
    end
  end
end

def check_cabinet_parts
  g = Layout::CM2_CABINET
  e = g[:exterior]
  parts = Layout.cabinet_parts("cm-2")
  enclosure = Layout.enclosure_box("cm-2")
  kinds = parts.map { |p| p[:kind] }.tally
  outside = parts.reject do |part|
    copy_extents(part).all? { |extent| inside_box?(extent, enclosure) }
  end
  inverted = parts.reject do |part|
    case part[:kind]
    when "box" then (0..2).all? { |k| part[:min][k] < part[:max][k] }
    when "prism" then part[:span][0] < part[:span][1] &&
                      part[:profile].length >= 3
    when "label" then part[:size_m].all?(&:positive?)
    end
  end
  bad_rows = parts.flat_map { |p| p[:repeat] || [] }.reject do |row|
    row[:count].is_a?(Integer) && row[:count].positive? &&
      row[:step].length == 3
  end
  check("cabinet: the parts are 41 boxes, 11 prisms and 10 labels, every " \
        "copy of each inside the enclosure, boxes with min below max, " \
        "prisms with a polygon and an increasing span, repeats with " \
        "positive counts",
        kinds == { "box" => 41, "prism" => 11, "label" => 10 } &&
        outside.empty? && inverted.empty? && bad_rows.empty?,
        "kinds #{kinds}, outside #{outside.map { |p| p[:name] }}, " \
        "inverted #{inverted.map { |p| p[:name] }}, rows #{bad_rows}")

  unknown = undefined_materials(parts, g[:materials].keys)
  check("cabinet: every part names a material the cabinet's table defines",
        unknown.empty?, unknown.inspect)

  # Two subcubes that differ in one place stand apart by the gap on that
  # axis: the band between the levels, a channel elsewhere.
  subcubes = g[:knobs][:subcube_position].map do |where|
    [where, Layout.subcube_box("cm-2", where)]
  end
  gap_failures = []
  subcubes.combination(2) do |(wa, a), (wb, b)|
    gap_failures << "#{wa} and #{wb} overlap" if boxes_overlap?(a, b)
    differing = [:column, :level, :side].select { |key| wa[key] != wb[key] }
    next unless differing.length == 1

    axis, gap = { column: [0, e[:channel]], level: [1, e[:band]],
                  side: [2, e[:channel]] }.fetch(differing.first)
    apart = [b[:min][axis] - a[:max][axis], a[:min][axis] - b[:max][axis]].max
    gap_failures << "#{wa} and #{wb}: #{apart} apart" unless
      (apart - gap).abs < 1e-9
  end
  check("cabinet: the eight subcubes do not overlap and leave the band or a " \
        "channel between them on every axis",
        gap_failures.empty?, gap_failures.first(3).inspect)

  # Each face's grid of slots and rows around its centre, lenses
  # included, lies inside its door's rectangle. The centre itself is
  # pinned by the check after this one.
  columns = Layout.columns_m("cm-2")
  rows = Layout.rows_m("cm-2")
  half_grid_x = ((columns.max - columns.min) / 2) + (g[:led_diameter] / 2)
  half_grid_y = ((rows.max - rows.min) / 2) + (g[:led_diameter] / 2)
  face_failures = (0...8).filter_map do |subcube|
    frame = Layout.face_frame("cm-2", subcube)
    where = g[:knobs][:subcube_position][subcube]
    door = Layout.subcube_box("cm-2", where)
    x, y, = frame[:center]
    within = x - half_grid_x >= door[:min][0] &&
             x + half_grid_x <= door[:max][0] &&
             y - half_grid_y >= door[:min][1] &&
             y + half_grid_y <= door[:max][1]
    "face #{subcube}: #{frame[:center]}" unless within
  end
  check("cabinet: each face's grid lies inside its door",
        face_failures.empty?, face_failures.inspect)

  front = Layout.face_frame("cm-2", 0)
  rear = Layout.face_frame("cm-2", 4)
  pinned = [-0.32975, 0.4615, 0.7075]
  check("cabinet: the front lower left face's centre is at " \
        "(-0.32975, 0.4615, 0.7075), and the rear face behind it mirrors it",
        front[:center].zip(pinned).all? { |a, b| (a - b).abs < 1e-4 } &&
        front[:right] == [1, 0, 0] &&
        rear[:center].zip([-0.32975, 0.4615, -0.7075]).all? do |a, b|
          (a - b).abs < 1e-4
        end && rear[:right] == [-1, 0, 0],
        [front, rear].inspect)

  # A mirror image made by a move holds only for a part symmetric across
  # its own middle; a fin's slanted profile is not, along the height.
  fin = part_named(parts, "band fins front, deep at the foot")
  refused = begin
    Layout.mirrored(fin, :y)
    false
  rescue ArgumentError
    true
  end
  check("cabinet: mirrored() refuses a prism whose profile is not " \
        "symmetric along the mirror's axis", refused)
  # Each vertex of this profile has its image among the vertices, but the
  # edges joining them differ: the polygon is not its own mirror image.
  swapped = Layout.prism_part("s", "z", [[-0.35, 0.9], [-0.15, 0.9],
                                         [-0.15, 1.1], [-0.35, 1.1],
                                         [-0.30, 1.0], [-0.20, 1.0]],
                              [0.0, 0.1], :panel)
  refused = begin
    Layout.mirrored(swapped, :x)
    false
  rescue ArgumentError
    true
  end
  check("cabinet: mirrored() refuses a prism whose vertices are symmetric " \
        "but whose edges are not", refused)
  # The same vertices joined symmetrically: the bottom edge, up the right
  # side to the top, and down the left through the two inner points.
  kept = Layout.prism_part("k", "z", [[-0.35, 0.9], [-0.15, 0.9],
                                      [-0.15, 1.1], [-0.20, 1.0],
                                      [-0.30, 1.0], [-0.35, 1.1]],
                           [0.0, 0.1], :panel)
  accepted = begin
    Layout.mirrored(kept, :x)
    true
  rescue ArgumentError
    false
  end
  check("cabinet: mirrored() accepts a prism whose profile is its own " \
        "mirror image, edge for edge", accepted)
  diagonal = Layout.moved(Layout.box_part("d", [0.0, 0.0, 0.0],
                                          [1.0, 1.0, 1.0], :panel),
                          2, [1.0, 1.0, 0.0])
  refused = begin
    Layout.mirrored(diagonal, :x)
    false
  rescue ArgumentError
    true
  end
  check("cabinet: mirrored() refuses a part with a repeat row that moves " \
        "along the mirror's axis and across it at once", refused)

  check_door_windows(parts)
  check_door_bezels(parts)
  check_top_frames(parts)
  check_band_frame(parts)
  check_vents(parts)
  check_band_fins(parts)
  check_slats(parts)
  check_status_panel(parts)
  check_status_lamps(parts)
  check_emergency_stop(parts)
  check_labels(parts)
end

# The project owner's estimate of the CM-2 doors' bezel, 1/32 to 1/16
# inch, in metres.
BEZEL_RANGE = (0.0254 / 32)..(0.0254 / 16)

# Each door's glass runs edge to edge inside a thin bezel, door by door.
# The bezel layer is the space over the door's rectangle from the
# window's face to the enclosure's face. In it stand four bezel strips,
# each bezel_width across, from the window's face to the enclosure's:
# two along x, on the door's top and foot, running between the other
# two, and two along y, on its left and right edges, running its full
# height. Nothing else reaches into the bezel layer, so no lock, slot or
# other fixture is drawn on a door.
def check_door_bezels(parts)
  width = Layout::CM2_CABINET[:exterior][:door][:bezel_width]
  check("cabinet: the doors' bezel is #{width} m wide, within the owner's " \
        "1/32 to 1/16 inch", BEZEL_RANGE.cover?(width), width.inspect)

  strips = { x: copies_named(parts, "doors' bezels along x"),
             y: copies_named(parts, "doors' bezels along y") }
  check("cabinet: the doors' bezel strips along x and along y have 16 " \
        "copies each, two per door",
        strips.values.all? { |copies| copies.length == 16 },
        strips.transform_values(&:length).inspect)

  others = parts.reject { |part| part[:name].start_with?("doors' bezels") }
                .flat_map { |part| copy_extents(part) }
  failures = subcube_boxes.filter_map do |where, door|
    front = where[:side] == :front
    window_face = Layout.window_z("cm-2", where)
    face = front ? door[:max][2] : door[:min][2]
    bezel_layer = { min: [door[:min][0], door[:min][1],
                          [window_face, face].min],
                    max: [door[:max][0], door[:max][1],
                          [window_face, face].max] }
    mine = strips.transform_values do |copies|
      copies.select { |strip| within_on?(strip, bezel_layer, [0, 1, 2]) }
    end
    next "#{where}: bezel strips #{mine.transform_values(&:length)}" unless
      mine[:x].length == 2 && mine[:y].length == 2

    through_layer = mine.values.flatten.all? do |strip|
      near?(strip[:min][2], bezel_layer[:min][2]) &&
        near?(strip[:max][2], bezel_layer[:max][2])
    end
    # Each pair: across, one strip on the door's low edge and one on its
    # high edge, each width thick; along, each strip spans its edge.
    pairs = { x: { across: 1, along: 0,
                   span: [door[:min][0] + width, door[:max][0] - width] },
              y: { across: 0, along: 1,
                   span: [door[:min][1], door[:max][1]] } }
    on_edges = pairs.all? do |kind, pair|
      across = pair[:across]
      along = pair[:along]
      low, high = mine[kind].sort_by { |strip| strip[:min][across] }
      each_placed = [low, high].all? do |strip|
        near?(strip[:max][across] - strip[:min][across], width) &&
          near?(strip[:min][along], pair[:span][0]) &&
          near?(strip[:max][along], pair[:span][1])
      end
      each_placed && near?(low[:min][across], door[:min][across]) &&
        near?(high[:max][across], door[:max][across])
    end
    fixtures = others.count { |extent| boxes_overlap?(extent, bezel_layer) }
    next if through_layer && on_edges && fixtures.zero?

    "#{where}: through the bezel layer #{through_layer}, on the edges " \
      "#{on_edges}, #{fixtures} other parts in the bezel layer"
  end
  check("cabinet: each door has four bezel strips, bezel_width wide, one " \
        "on each of its edges from the window's face to the enclosure's, " \
        "and nothing else in front of its window",
        failures.empty?, failures.first(3).inspect)
end

# The frames of the upper subcubes' tops: on each upper subcube, two rails
# along x and two along z, within the subcube's footprint, from the
# grating, the top's recess down, to the enclosure's top.
def check_top_frames(parts)
  e = Layout::CM2_CABINET[:exterior]
  height = Layout::CM2_CABINET[:enclosure][2]
  along_x = copies_named(parts, "tops' frames along x")
  along_z = copies_named(parts, "tops' frames along z")
  at_top = (along_x + along_z).all? do |x|
    near?(x[:min][1], height - e[:top][:recess]) && near?(x[:max][1], height)
  end
  per_subcube = subcube_boxes.select { |where, _| where[:level] == 1 }
                             .map do |_, box|
    [along_x, along_z].map do |copies|
      copies.count { |x| within_on?(x, box, [0, 2]) }
    end
  end
  check("cabinet: each upper subcube's top has two frame rails along x and " \
        "two along z, within its footprint, from the grating to the " \
        "enclosure's top",
        at_top && per_subcube == [[2, 2]] * 4 &&
        along_x.length == 8 && along_z.length == 8,
        "at the top #{at_top}, per subcube #{per_subcube}")
end

# The band's rails and posts: on each face, four rails, along the fins'
# foot and head as many of each, on the band's mesh; and a post at each of
# the
# four corners, the band's full height.
def check_band_frame(parts)
  e = Layout::CM2_CABINET[:exterior]
  f = e[:band_fins]
  band = part_named(parts, "band")
  foot = band[:min][1]
  head = band[:max][1]
  rails = { 2 => copies_named(parts, "band rails front and rear"),
            0 => copies_named(parts, "band rails at the sides") }
  rails_placed = rails.all? do |depth_axis, copies|
    at_foot = copies.count do |x|
      near?(x[:min][1], foot) && near?(x[:max][1], foot + f[:rail])
    end
    at_head = copies.count do |x|
      near?(x[:min][1], head - f[:rail]) && near?(x[:max][1], head)
    end
    on_mesh = copies.all? do |x|
      near?(x[:min][depth_axis], band[:max][depth_axis]) ||
        near?(x[:max][depth_axis], band[:min][depth_axis])
    end
    on_each_face = copies.count { |x| x[:min][depth_axis] > 0 } == 4 &&
                   copies.count { |x| x[:max][depth_axis] < 0 } == 4
    copies.length == 8 && at_foot == 4 && at_head == 4 && on_mesh &&
      on_each_face
  end
  posts = copies_named(parts, "band corner posts")
  # Which side of the band a post stands on along axis k: 1 beyond its
  # maximum, -1 beyond its minimum, 0 within it.
  side = lambda do |x, k|
    if x[:min][k] >= band[:max][k] - 1e-6 then 1
    elsif x[:max][k] <= band[:min][k] + 1e-6 then -1
    else 0
    end
  end
  corners = posts.map { |x| [side.call(x, 0), side.call(x, 2)] }
  full_height = posts.all? do |x|
    near?(x[:min][1], foot) && near?(x[:max][1], head)
  end
  posts_placed = corners.sort == [[-1, -1], [-1, 1], [1, -1], [1, 1]] &&
                 full_height
  check("cabinet: each band face has as many rails at the fins' foot as at " \
        "their head, on the mesh, and a post the band's height stands at " \
        "each of its four corners",
        rails_placed && posts_placed,
        "rails #{rails_placed}, post corners #{corners}")
end

# The vents: on each upper subcube's two sides facing the channels, a film
# on the side, from the channels' top to the grating, and none on the
# cabinet's outer sides; the bodies' own faces carry no vents.
def check_vents(parts)
  g = Layout::CM2_CABINET
  e = g[:exterior]
  c = e[:channel] / 2
  height = g[:enclosure][2]
  y = [height - e[:slats][:drop], height - e[:top][:recess]]
  films = { 0 => copies_named(parts, "vents facing the channel between " \
                                     "the columns"),
            2 => copies_named(parts, "vents facing the channel between " \
                                     "front and rear") }
  placed = films.all? do |axis, copies|
    across = 2 - axis
    copies.length == 4 &&
      copies.all? do |x|
        near?(x[:min][1], y[0]) && near?(x[:max][1], y[1]) &&
          (near?(x[:min][axis].abs, c) || near?(x[:max][axis].abs, c)) &&
          (x[:max][axis] - x[:min][axis]) < c &&
          x[:min][across].abs >= c - 1e-6 && x[:max][across].abs >= c - 1e-6
      end &&
      subcube_boxes.select { |where, _| where[:level] == 1 }.all? do |_, box|
        # One film stands out of the box's face toward the channel.
        copies.count do |x|
          within_on?(x, box, [across]) &&
            (near?(x[:min][axis], box[:max][axis]) ||
             near?(x[:max][axis], box[:min][axis]))
        end == 1
      end
  end
  bodies_plain = parts.select { |p| p[:name].start_with?("subcube ") }
                      .none? { |p| (p[:face_materials] || {}).value?(:vents) }
  check("cabinet: each upper subcube's two sides facing the channels carry " \
        "a vent strip from the channels' top to the grating, and no body " \
        "face is vented",
        placed && bodies_plain,
        "placed #{placed}, bodies plain #{bodies_plain}")
end

# The band's fins: on each of the four faces, two prisms that alternate,
# one deep at the foot and one deep at the head, together filling the
# face's two halves either side of its channel at the table's pitch; every
# fin lies between the levels, in front of the band's mesh and behind the
# doors, and none in the channel's width.
def check_band_fins(parts)
  e = Layout::CM2_CABINET[:exterior]
  f = e[:band_fins]
  c = e[:channel] / 2
  band = part_named(parts, "band")
  failures = [:front, :rear, :right, :left].filter_map do |face|
    fins = ["deep at the foot", "deep at the head"].map do |kind|
      part_named(parts, "band fins #{face}, #{kind}")
    end
    copies = fins.flat_map { |fin| copy_extents(fin) }
    along = [:front, :rear].include?(face) ? 0 : 2
    depth_axis = 2 - along
    half_run = (along.zero? ? band[:max][0] : band[:max][2]) - c
    expected = 2 * (half_run / f[:pitch]).floor
    centres = copies.map { |x| (x[:min][along] + x[:max][along]) / 2 }.sort
    gaps = centres.each_cons(2).map { |a, b| (b - a).round(9) }.uniq
    # Neighbours a pitch apart are of different kinds.
    kinds = fins.flat_map do |fin|
      copy_extents(fin).map do |x|
        [(x[:min][along] + x[:max][along]) / 2, fin[:name]]
      end
    end.sort
    kinds_alternate = kinds.each_cons(2).all? do |(a, kind_a), (b, kind_b)|
      !near?(b - a, f[:pitch]) || kind_a != kind_b
    end
    in_band = copies.all? do |x|
      x[:min][1] >= band[:min][1] && x[:max][1] <= band[:max][1] &&
        (x[:min][depth_axis] >= band[:max][depth_axis] - 1e-9 ||
         x[:max][depth_axis] <= band[:min][depth_axis] + 1e-9) &&
        x[:min][along].abs >= c - 1e-9 && x[:max][along].abs >= c - 1e-9
    end
    # Each prism's profile is (depth, height); the fin deep at the foot
    # reaches farther out at its lowest point than at its highest, and
    # the fin deep at the head the other way.
    outward = [:front, :right].include?(face) ? 1 : -1
    reach = lambda do |fin, pick|
      v = fin[:profile].map { |_, h| h }.send(pick)
      fin[:profile].select { |_, h| h == v }.map { |d, _| outward * d }.max
    end
    foot_fin, head_fin = fins
    alternating = reach.call(foot_fin, :min) > reach.call(foot_fin, :max) &&
                  reach.call(head_fin, :min) < reach.call(head_fin, :max)
    # Every neighbour is a pitch away but across the channel.
    wide = gaps - [f[:pitch].round(9)]
    pitch_kept = wide.length == 1 && wide.first > 2 * c
    next if copies.length == expected && in_band && alternating &&
            kinds_alternate && pitch_kept

    "#{face}: #{copies.length} of #{expected}, in band #{in_band}, " \
      "profiles #{alternating}, kinds alternate #{kinds_alternate}, " \
      "gaps #{gaps.first(4)}"
  end
  check("cabinet: each band face's fins alternate deep at the foot and the " \
        "head at the pitch along both halves, between the levels, in front " \
        "of the mesh and clear of the channel",
        failures.empty?, failures.inspect)
end

# The channels' slats: count across each of the four channel faces, in the
# channel's width, from the plinth to drop below the top, where the
# channels end.
def check_slats(parts)
  e = Layout::CM2_CABINET[:exterior]
  c = e[:channel] / 2
  top = Layout::CM2_CABINET[:enclosure][2] - e[:slats][:drop]
  channel = part_named(parts, "channel between the columns")
  front_rear = copies_named(parts, "slats front and rear")
  sides = copies_named(parts, "slats at the sides")
  within = lambda do |copies, across|
    copies.all? do |x|
      x[:min][across] >= -c - 1e-9 && x[:max][across] <= c + 1e-9 &&
        x[:min][1] == e[:plinth_height] && x[:max][1] == top
    end
  end
  # The slats on each face: those out of the mesh on the positive side of
  # the depth axis and those on the negative side.
  per_face = { front_rear => 2, sides => 0 }.flat_map do |copies, depth|
    [copies.count { |x| x[:min][depth] > 0 },
     copies.count { |x| x[:max][depth] < 0 }]
  end
  check("cabinet: the slats are #{e[:slats][:count]} on each of the four " \
        "channel faces, within the channel's width, from the plinth to " \
        "the channels' top, drop below the enclosure's",
        channel[:max][1] == top && per_face == [e[:slats][:count]] * 4 &&
        within.call(front_rear, 0) && within.call(sides, 2),
        "slats per face #{per_face}")
end

# The Status panel: in the front channel's upper level, its heading, four
# tiles and four switch plates, each switch with a lamp, a knob's body and
# its bar, all within the panel's rectangle and in front of its face, the
# switches in front of their plates; and two sets of the four letters,
# alpha top left, delta top right, beta bottom left and gamma bottom
# right, one letter on each tile and each switch plate.
def check_status_panel(parts)
  e = Layout::CM2_CABINET[:exterior]
  c = e[:channel] / 2
  upper = Layout.subcube_box("cm-2", { side: :front, level: 1, column: 0 })
  panel = part_named(parts, "Status panel")
  letter_names = e[:status][:letters].map(&:first)
  letter_parts = %w[tile switch].product(letter_names).map do |kind, name|
    "Status #{kind} letter #{name}"
  end
  block_parts = ["Status tiles", "Status switch plates", "Status lamps",
                 "Status knobs' bodies", "Status knobs' bars"]
  on_panel = (["Status heading", "Status heading's text",
               "Status blank plate"] + block_parts + letter_parts)
             .map { |name| part_named(parts, name) }
  copies = on_panel.flat_map { |p| copy_extents(p).map { |x| [p, x] } }
  inside = copies.all? do |_, x|
    (0..1).all? do |k|
      x[:min][k] >= panel[:min][k] - 1e-9 && x[:max][k] <= panel[:max][k] + 1e-9
    end && x[:min][2] >= panel[:max][2] - 1e-9
  end
  in_channel = panel[:min][0] >= -c && panel[:max][0] <= c &&
               panel[:min][1] >= upper[:min][1] &&
               panel[:max][1] <= upper[:max][1] &&
               panel[:max][2] < Layout::CM2_CABINET[:enclosure][1] / 2
  counts = block_parts.to_h do |name|
    [name, copy_offsets(part_named(parts, name)).length]
  end
  heading = part_named(parts, "Status heading's text")

  # Each letter's square: the tile or plate copy its label lies on.
  letter_places = [["tile", "Status tiles"], ["switch", "Status switch plates"]]
                  .flat_map do |kind, squares_name|
    squares = copies_named(parts, squares_name)
    letter_names.map do |name|
      label = part_named(parts, "Status #{kind} letter #{name}")
      x, y = label[:center]
      square = squares.index do |s|
        x.between?(s[:min][0], s[:max][0]) && y.between?(s[:min][1], s[:max][1])
      end
      [kind, label[:lines].first[:text], square]
    end
  end
  # The squares in copy order: top left, top right, bottom left, bottom
  # right, since the block's rows step right, then down.
  expected = { "\u03B1" => 0, "\u03B4" => 1, "\u03B2" => 2, "\u03B3" => 3 }
  letters_placed = letter_places.length == 8 &&
                   letter_places.all? do |_, text, square|
                     expected[text] == square
                   end
  # Each lamp and knob body stands on a switch plate's face, its centre
  # on the plate (a knob's body may overhang the plate's edge); each bar
  # on a knob body's top, centred over it.
  centre_of = ->(x) { [0, 1].map { |k| (x[:min][k] + x[:max][k]) / 2 } }
  plates = copies_named(parts, "Status switch plates")
  bodies = copies_named(parts, "Status knobs' bodies")
  on_plate = (copies_named(parts, "Status lamps") + bodies).all? do |x|
    centre = centre_of.call(x)
    plates.any? do |plate|
      [0, 1].all? { |k| centre[k].between?(plate[:min][k], plate[:max][k]) } &&
        near?(x[:min][2], plate[:max][2])
    end
  end
  bars_on_bodies = copies_named(parts, "Status knobs' bars").all? do |x|
    bodies.any? do |body|
      near?(x[:min][2], body[:max][2]) &&
        centre_of.call(x).zip(centre_of.call(body)).all? { |a, b| near?(a, b) }
    end
  end
  check("cabinet: each Status lamp and knob body stands on its switch " \
        "plate's face and each knob's bar on its body",
        on_plate && bars_on_bodies,
        "on a plate #{on_plate}, bars on bodies #{bars_on_bodies}")
  check("cabinet: the Status panel stands in the front channel's upper " \
        "level with its heading, 4 tiles, 4 switch plates, lamps, knobs " \
        "and bars, every part within its rectangle and in front of it, and " \
        "alpha, delta, beta, gamma on the squares top left, top right, " \
        "bottom left, bottom right of each block",
        inside && in_channel && counts.values.all?(4) &&
        heading&.dig(:lines, 0, :text) == "Status" && letters_placed,
        "inside #{inside}, in channel #{in_channel}, counts #{counts}, " \
        "letters #{letter_places.inspect}")
end

# The Status panel's lamps in model.json (reading status-lamps): for each
# sequencer x, a switch lamp centred on the dome of the switch plate its
# letter marks and in front of it, lit when the machine has sequencer x,
# so 1 lit at 8,192 processors and 4 at 65,536; and a tile lamp within
# the tile its letter marks, in front of it and clear of the letter. The
# letters of sequencers 0 to 3 are alpha, beta, gamma, delta.
def check_status_lamps(parts)
  status = Layout::CM2_CABINET[:exterior][:status]
  centre_of = ->(x) { [0, 1].map { |k| (x[:min][k] + x[:max][k]) / 2 } }
  inside = lambda do |point, x|
    [0, 1].all? { |k| point[k].between?(x[:min][k], x[:max][k]) }
  end
  # The block's square, in copy order, that each letter marks.
  square_of = status[:letters].each_with_index.to_h { |(name, _), i| [name, i] }
  domes = copies_named(parts, "Status lamps")
  tiles = copies_named(parts, "Status tiles")

  lit_counts = {}
  failures = []
  Channel::MACHINES.each do |processors, sequencers|
    lamps = Layout.model_document(layout_hello(processors, sequencers))[:status_lamps]
    lit_counts[[processors, sequencers]] = lamps[:switches].count { |l| l[:lit] }
    lit = lamps[:switches].map { |l| [l[:sequencer], l[:lit]] }
    unless lit == (0...4).map { |x| [x, x < sequencers] }
      failures << "#{processors}/#{sequencers}: switches #{lit.inspect}"
    end
    unless lamps[:tiles].map { |l| l[:sequencer] } == (0...4).to_a &&
           lamps[:tiles].none? { |l| l.key?(:lit) }
      failures << "#{processors}/#{sequencers}: tiles #{lamps[:tiles].inspect}"
    end
  end

  lamps = Layout.model_document(layout_hello(65_536, 4))[:status_lamps]
  letters = status[:sequencer_letters]
  switches_placed = lamps[:switches].all? do |lamp|
    dome = domes[square_of.fetch(letters[lamp[:sequencer]])]
    centre_of.call(dome).zip(lamp[:center]).all? { |a, b| near?(a, b) } &&
      lamp[:center][2] > dome[:max][2] &&
      near?(lamp[:diameter_m], dome[:max][0] - dome[:min][0])
  end
  tiles_placed = lamps[:tiles].all? do |lamp|
    letter = letters[lamp[:sequencer]]
    tile = tiles[square_of.fetch(letter)]
    label = part_named(parts, "Status tile letter #{letter}")
    radius = lamp[:diameter_m] / 2
    clear_of_label = [0, 1].any? do |k|
      (lamp[:center][k] - label[:center][k]).abs >
        radius + (label[:size_m][k] / 2)
    end
    inside.call(lamp[:center], tile) && lamp[:center][2] > tile[:max][2] &&
      clear_of_label
  end
  check("status lamps: one switch lamp lit per sequencer the machine has, " \
        "1 at 8,192 processors and 4 at 65,536, and a tile lamp for each " \
        "sequencer, which frames light",
        failures.empty? && lit_counts[[8192, 1]] == 1 &&
        lit_counts[[65_536, 4]] == 4,
        "lit #{lit_counts.inspect}, #{failures.first(3).inspect}")
  check("status lamps: sequencer x's switch lamp sits on the dome and its " \
        "tile lamp on the tile marked alpha, beta, gamma, delta for x = 0 " \
        "to 3, each in front, a tile lamp clear of the letter",
        letters == %w[alpha beta gamma delta] && switches_placed &&
        tiles_placed,
        "letters #{letters.inspect}, switches #{switches_placed}, " \
        "tiles #{tiles_placed}")
end

# The emergency stop: below the Status panel in the front channel, its
# bezel in front of the channel's slats, the opening and the button on the
# bezel, and the button marked EMERGENCY, STOP and SHUTDOWN, STOP in its
# own colour.
def check_emergency_stop(parts)
  c = Layout::CM2_CABINET[:exterior][:channel] / 2
  bezel = part_named(parts, "emergency stop's bezel")
  opening = part_named(parts, "emergency stop's opening")
  button = part_named(parts, "emergency stop's button")
  marking = part_named(parts, "emergency stop's marking")
  panel = part_named(parts, "Status panel")
  slats = copies_named(parts, "slats front and rear")
  slat_front = slats.map { |x| x[:max][2] }.max
  nested = [[button, opening], [opening, bezel]].all? do |inner, outer|
    (0..1).all? do |k|
      inner[:min][k] >= outer[:min][k] && inner[:max][k] <= outer[:max][k]
    end
  end && [button, opening].all? { |part| part[:min][2] == bezel[:max][2] } &&
           button[:max][2] > opening[:max][2]
  lines = marking[:lines].map { |line| line[:text] }
  colours = marking[:lines].map { |line| line[:color] }
  check("cabinet: the emergency stop's button sits in its opening on its " \
        "bezel, in front of the slats, in the channel below the Status " \
        "panel, marked EMERGENCY STOP SHUTDOWN with STOP in its own colour",
        nested && bezel[:max][2] > slat_front && bezel[:min][0] >= -c &&
        bezel[:max][0] <= c && bezel[:max][1] < panel[:min][1] &&
        lines == %w[EMERGENCY STOP SHUTDOWN] &&
        colours[0] == colours[2] && colours[1] != colours[0] &&
        marking[:center][2] > button[:max][2],
        "nested #{nested}, bezel #{bezel.inspect}, lines #{lines}")
end

# Every label: lines of text, each with a colour, a size within the label
# and one of the fonts and weights scene.js accepts, on a material without
# a pattern or a transmittance, which gives the label its finish and the
# colour behind its text.
def check_labels(parts)
  materials = Layout::CM2_CABINET[:materials]
  fonts = scene_label_list(LABEL_FONTS_LINE)
  weights = scene_label_list(LABEL_WEIGHTS_LINE)
  bad = parts.select { |p| p[:kind] == "label" }.reject do |label|
    finish = materials[label[:material]]
    !finish.nil? && !finish.key?(:pattern) && !finish.key?(:transmittance) &&
      label[:facing] == "+z" &&
      !label[:lines].empty? &&
      label[:lines].all? do |line|
        !line[:text].empty? && line[:color].match?(/\A#\h{6}\z/) &&
          line[:height_m].positive? && line[:height_m] <= label[:size_m][1] &&
          fonts.include?(line[:font]) && weights.include?(line[:weight])
      end
  end
  check("cabinet: every label has lines of text in a colour, a size within " \
        "it and a font and weight scene.js accepts, on a plain opaque " \
        "material",
        bad.empty? && !fonts.empty? && !weights.empty?,
        "bad #{bad.map { |l| l[:name] }}, fonts #{fonts}, weights #{weights}")
end

# scene.js's lists of the fonts and weights a label may name, each a line
# of quoted names; the first group is the list's text.
LABEL_FONTS_LINE = /^const LABEL_FONTS = \[(.*)\];$/
LABEL_WEIGHTS_LINE = /^const LABEL_WEIGHTS = \[(.*)\];$/

# The names a list line of scene.js holds, or an empty list when scene.js
# lacks the line.
def scene_label_list(line)
  text = File.read(File.join(WEB_DIR, "scene.js"))[line, 1]
  text.nil? ? [] : text.scan(/"([^"]+)"/).flatten
end

# Each subcube is drawn as its body and its door's window, which together
# fill its box from its back to the window's outer face, behind the door's
# bezel, and meet at the plane of its interior: the body's door face is the
# dark interior, the window's is the window material, and the face's
# lights stand between the two, behind the window. An upper subcube's
# body stops the top's recess below the enclosure's top, under its
# grating, inside the top's frame.
def check_door_windows(parts)
  g = Layout::CM2_CABINET
  recess = g[:exterior][:top][:recess]
  by_name = parts.to_h { |part| [part[:name], part] }
  positions = g[:knobs][:subcube_position]
  failures = positions.each_with_index.filter_map do |where, subcube|
    upper = where[:level] == 1
    place = "#{where[:side]} #{upper ? 'upper' : 'lower'} " \
            "#{where[:column].zero? ? 'left' : 'right'}"
    body = by_name["subcube #{place}"]
    window = by_name["window #{place}"]
    next "#{place}: missing body or window" if body.nil? || window.nil?

    box = Layout.subcube_box("cm-2", where)
    front = where[:side] == :front
    door = front ? :"+z" : :"-z"
    window_z = Layout.window_z("cm-2", where)
    interior = Layout.interior_z("cm-2", where)
    light_z = Layout.face_frame("cm-2", subcube)[:center][2]
    behind_window = if front
                      interior < light_z && light_z < window_z
                    else
                      window_z < light_z && light_z < interior
                    end

    # Along z, "near" is the door's side of the box and "far" the other.
    near, far = front ? [:max, :min] : [:min, :max]
    body_top = upper ? box[:max][1] - recess : box[:max][1]
    spans_box_across = [body, window].all? do |part|
      part[:min][0] == box[:min][0] && part[:max][0] == box[:max][0] &&
        part[:min][1] == box[:min][1]
    end && window[:max][1] == box[:max][1] && body[:max][1] == body_top
    body_from_back_to_interior = body[far][2] == box[far][2] &&
                                 body[near][2] == interior
    window_from_interior_to_face = window[far][2] == interior &&
                                   window[near][2] == window_z
    filled = spans_box_across && body_from_back_to_interior &&
             window_from_interior_to_face
    faces = body[:face_materials][door] == :interior &&
            window[:face_materials][door] == Layout::WINDOW_MATERIAL &&
            (body[:face_materials][:"+y"] == :grating) == upper
    next if filled && faces && behind_window

    "#{place}: filled #{filled}, faces #{faces}, lights at #{light_z} " \
      "between #{interior} and #{window_z} #{behind_window}"
  end
  check("cabinet: each subcube is its body and its door's window, meeting " \
        "at its interior's plane, with its lights between the interior " \
        "and the window's outer face, and an upper body's top the " \
        "grating, recessed", failures.empty?, failures.inspect)

  check_window_material
  check_tinted_faces
end

# model.json of an 8,192-processor machine as the page reads it: generated
# as JSON and parsed back, so names are strings and symbols are gone.
def page_model_document
  JSON.parse(JSON.generate(Layout.model_document(layout_hello(8192, 1))))
end

# The window and the panels as the page reads them, from model.json parsed
# as JSON: led.seen_through names a cabinet material whose transmittance
# lies in the range the page accepts, from scene.js's TRANSMITTANCE_MIN to
# 1, and below 1, so the window tints; and the panels are lacquered, a base
# under a clear coat, its own specular reflection scaled by base_specular.
def check_window_material
  document = page_model_document
  materials = document["cabinet"]["materials"]
  seen_through = document["led"]["seen_through"]
  window = materials[seen_through]
  panel = materials["panel"]
  minimum = scene_transmittance_min
  share = ->(value) { value.is_a?(Float) && value >= 0.0 && value <= 1.0 }
  window_tints = !window.nil? && !minimum.nil? &&
                 window["transmittance"].is_a?(Float) &&
                 window["transmittance"] >= minimum &&
                 window["transmittance"] < 1.0
  check("cabinet: model.json's led.seen_through names a cabinet material " \
        "whose transmittance is from scene.js's TRANSMITTANCE_MIN to " \
        "below 1, and the panels have a clearcoat, its roughness and a " \
        "base specular, each 0 to 1",
        window_tints &&
        share.call(panel["clearcoat"]) && panel["clearcoat"].positive? &&
        share.call(panel["clearcoat_roughness"]) &&
        share.call(panel["base_specular"]),
        "seen through #{seen_through.inspect}, window #{window.inspect}, " \
        "TRANSMITTANCE_MIN #{minimum.inspect}, panel #{panel.inspect}")

  # The doors' faces look frosted, their reflections blurred, while their
  # lacquered edges are glossy (research survey 60).
  check("cabinet: the window is satin, rougher than the panels' clear coat",
        !window.nil? && share.call(window["roughness"]) &&
        window["roughness"] > panel["clearcoat_roughness"],
        "window #{window.inspect}, panel #{panel.inspect}")
end

# scene.js's definition of TRANSMITTANCE_MIN, a number literal; the first
# group is the number.
TRANSMITTANCE_MIN = /^const TRANSMITTANCE_MIN = ([0-9.]+);$/

# The least transmittance the page accepts, read from scene.js, or nil
# when scene.js does not define it as a number literal.
def scene_transmittance_min
  File.read(File.join(WEB_DIR, "scene.js"))[TRANSMITTANCE_MIN, 1]&.to_f
end

# The faces of each solid kind, by the names face_materials uses, as
# scene.js lists them in BOX_FACES and RING_FACES. A prism or a label has
# one material over its whole surface, and no face_materials.
SOLID_FACES = {
  "box" => ["+x", "-x", "+y", "-y", "+z", "-z"],
  "ring" => ["inner", "outer", "top", "bottom", "start", "end"],
  "prism" => ["surface"],
  "label" => ["surface"]
}.freeze

# The page divides the lights' radiance by the window's transmittance and
# leaves a whole solid out of the glow's occluders when any of its faces
# is a tinted sheet. Both are right only if the windows' door faces are the
# only faces with a transmittance material: in model.json as the page
# reads it, every face of the cabinet's parts, the room's solids and the
# room's box is listed with its material, and those with a transmittance
# must be exactly the door faces of the eight window parts.
def check_tinted_faces
  document = page_model_document
  tinted = ->(table, name) { table.dig(name, "transmittance") }
  cabinet_materials = document["cabinet"]["materials"]
  room = document["room"]

  solid_faces = lambda do |solids, table|
    solids.flat_map do |solid|
      SOLID_FACES.fetch(solid["kind"]).filter_map do |face|
        material = solid.fetch("face_materials", {})
                        .fetch(face, solid["material"])
        "#{solid['name']} #{face}" if tinted.call(table, material)
      end
    end
  end
  room_box_faces = ["floor", "walls", "ceiling"].select do |surface|
    tinted.call(room["materials"], room["box"][surface])
  end.map { |surface| "room box #{surface}" }
  found = solid_faces.call(document["cabinet"]["parts"], cabinet_materials) +
          solid_faces.call(room["solids"], room["materials"]) +
          room_box_faces

  door_faces = document["cabinet"]["parts"].filter_map do |part|
    next unless part["name"].start_with?("window ")

    door = part["name"].include?(" front ") ? "+z" : "-z"
    "#{part['name']} #{door}"
  end
  check("cabinet: the windows' door faces, eight, are the only faces of " \
        "the cabinet and the room with a transmittance material",
        door_faces.length == 8 && found.sort == door_faces.sort,
        "tinted faces #{found.inspect}, door faces #{door_faces.inspect}")
end

# ---- The room ------------------------------------------------------------

# The lamps of the room as built: four columns and four rows of ceiling
# panels, 8 feet apart both ways.
EXPECTED_LAMP_CENTERS = [-4.572, -2.1336, 0.3048, 2.7432]
                        .product([-1.8288, 0.6096, 3.048, 5.4864]).freeze

# A deep, unfrozen copy of the room's table, changed by the block.
def changed_room
  room = Marshal.load(Marshal.dump(Scene::ROOM))
  yield room
  room
end

def check_room
  document = Scene.room_document
  enclosure = Layout.enclosure_box("cm-2")
  materials = document[:materials].keys
  unknown = undefined_materials(document[:solids], materials)
  box = document[:box]
  unknown += [box[:floor], box[:walls], box[:ceiling]].reject do |name|
    materials.include?(name)
  end
  check("room: every solid and the room's box name a material the room's " \
        "table defines", unknown.empty?, unknown.inspect)

  lamps = document[:lamps]
  half_x, half_z = lamps[:size_m].map { |s| s / 2 }
  outside = lamps[:centers].reject do |x, z|
    x - half_x >= box[:min][0] && x + half_x <= box[:max][0] &&
      z - half_z >= box[:min][2] && z + half_z <= box[:max][2]
  end
  same = lamps[:centers].length == EXPECTED_LAMP_CENTERS.length &&
         lamps[:centers].zip(EXPECTED_LAMP_CENTERS).all? do |got, expected|
           got.zip(expected).all? { |a, b| (a - b).abs < 1e-6 }
         end
  check("room: the lamps are 16 ceiling panels in a four by four grid, " \
        "each inside the room",
        same && outside.empty? && lamps[:size_m] == [0.6096, 1.2192],
        "centers #{lamps[:centers].inspect}, outside #{outside.inspect}")

  tiles = document[:materials][:dv_tiles][:pattern]
  check("room: the DataVault's tiles fit its concave face, 0.2985 m by " \
        "0.3267 m",
        tiles[:kind] == :grid &&
        tiles[:cell_m].zip([0.2985, 0.3267]).all? { |a, b| (a - b).abs < 1e-4 },
        tiles.inspect)

  failures = Scene.check_room(enclosure)
  check("room: check_room finds no failed condition for the table as built",
        failures.empty?, failures.join("\n"))

  # Each condition bites: a copy of the table changed in one place fails
  # that condition with a line that holds the given words, which name the
  # object or the value at fault.
  bites = [
    [1, "bounds", changed_room { |r| r[:camera][:bounds][:max][0] = 4.35 }],
    [1, "margin", changed_room { |r| r[:camera][:margin_m] = 0.0 }],
    [2, "bounds", changed_room { |r| r[:camera][:bounds][:max][1] = 2.2 }],
    [3, "lowest elevation",
     changed_room { |r| r[:camera][:elevation_deg][0] = -40.0 }],
    [3, "camera: T ",
     changed_room { |r| r[:camera][:bounds][:max][1] = 0.5 }],
    [3, "elevation ramp",
     changed_room { |r| r[:camera][:elevation_ramp_deg] = 0.0 }],
    [4, "ledge", changed_room do |r|
      ledge = r[:boxes].find { |b| b[:name] == "ledge" }
      ledge[:min][0] -= 0.05
      ledge[:max][0] -= 0.05
    end],
    [5, "DataVault",
     changed_room { |r| r[:datavault][:inner_radius] = 0.15 }]
  ]
  bites.each do |condition, words, room|
    found = Scene.check_room(enclosure, room)
    check("room: condition #{condition} bites on #{words.strip}",
          found.any? { |line| line.start_with?("condition #{condition}: ") &&
                              line.include?(words) },
          found.inspect)
  end
end

# ---- The camera ----------------------------------------------------------

# placeCamera() and its checks run under JavaScriptCore's shell, on the
# model.json of a 65,536-processor machine.
def check_camera
  unless File.executable?(JSC)
    puts "skip: the camera's test: no JavaScriptCore shell at #{JSC}"
    return
  end

  model_path = File.join(SCRATCH_DIR, "model-64k.json")
  File.write(model_path,
             JSON.generate(Layout.model_document(layout_hello(65_536, 4))))
  output, ended = IO.popen([[JSC, JSC], "-m",
                            File.join(PANEL_DIR, "test-orbit.js"), "--",
                            model_path], err: [:child, :out]) do |io|
    result = read_to_end(io, 30)
    Process.kill(:KILL, io.pid) unless result[1]
    result
  end
  check("camera: placeCamera() keeps clear of every surface and moves " \
        "continuously over 12,000 placements, with the worked example, " \
        "the near plane and the start view's frustum",
        ended && output == "ok 12000\n",
        ended ? output : "no end within #{time_bound(30)} s: #{output.inspect}")
end

# The page's checks of a model's numbers, web/shapes.js, run by
# test-shapes.js under JavaScriptCore's shell: simple polygons only, and
# coordinates, steps and lengths within their bounds.
def check_shapes
  unless File.executable?(JSC)
    puts "skip: the shapes' test: no JavaScriptCore shell at #{JSC}"
    return
  end

  output, ended = IO.popen([[JSC, JSC], "-m",
                            File.join(PANEL_DIR, "test-shapes.js")],
                           err: [:child, :out]) do |io|
    result = read_to_end(io, 30)
    Process.kill(:KILL, io.pid) unless result[1]
    result
  end
  check("shapes: profileProblem() refuses crossing, touching, overlapping " \
        "and retraced edges, edges of no length and coordinates past the " \
        "bound, and the bounds hold for steps and lengths",
        ended && output == "ok 22\n",
        ended ? output : "no end within #{time_bound(30)} s: #{output.inspect}")
end

# The page's numbers, web/stats.js, run by test-stats.js under
# JavaScriptCore's shell, where no DOM exists: the speed and its caption,
# rates, shares and derived values, the groups shown, the feed's merge
# and the formats.
def check_stats
  unless File.executable?(JSC)
    puts "skip: the page's numbers: no JavaScriptCore shell at #{JSC}"
    return
  end

  output, ended = IO.popen([[JSC, JSC], "-m",
                            File.join(PANEL_DIR, "test-stats.js")],
                           err: [:child, :out]) do |io|
    result = read_to_end(io, 30)
    Process.kill(:KILL, io.pid) unless result[1]
    result
  end
  check("stats: stats.js gives the speed, its caption, rates, shares, " \
        "derived values, the groups shown, the feed and the formats the " \
        "page shows",
        ended && output == "ok 45\n",
        ended ? output : "no end within #{time_bound(30)} s: #{output.inspect}")
end

# ---- Static content ------------------------------------------------------

# The SHA-256 of each vendored file as released in three.js r186, written
# out here by hand, so a SHA256SUMS edited to match a changed file fails
# too.
RELEASE_SHA256 = {
  "three.module.js" =>
    "9052042d676cb0fdc1ddfefe193053f34b7ac0513a616fdac4535d49987812ea",
  "three.core.js" =>
    "9edde002b066a9a05676a6127f67735b62baf399bdea529f2f7e31657da769e6",
  "LICENSE" =>
    "8b378ebe60e2fe500158cb0ac71cb5e8b7d92953c2abcc63a0eb90499653b5bc",
  "examples/jsm/postprocessing/UnrealBloomPass.js" =>
    "ba8f2fcadfa6588384c9473498f974d81d120f02f0e63a0e59c265202a006b5a",
  "examples/jsm/postprocessing/Pass.js" =>
    "444b409c235ead986893c472e720da1b779a56985c7d10b279c7944b52bd61c5",
  "examples/jsm/shaders/CopyShader.js" =>
    "a33057d5ac91c43304c186ac0e8816e62bb2ed471d3a00ff3018dfd5c0389718",
  "examples/jsm/shaders/LuminosityHighPassShader.js" =>
    "5044f780b6e6cf863947f64c36fe1587132f7fbe395ada863cd1e5f0388dcf1e"
}.freeze

IMPORT_MAP = '{"imports":{"three":"./three.module.js"}}'

# The page's own modules and what each imports, written out by hand.
PAGE_IMPORTS = {
  "panel.js" => ["./scene.js", "./stats.js"],
  "stats.js" => [],
  "scene.js" => ["./three.module.js",
                 "./examples/jsm/postprocessing/UnrealBloomPass.js",
                 "./orbit.js", "./shapes.js"],
  "orbit.js" => [],
  "shapes.js" => []
}.freeze

def served_javascript
  SERVED_FILES.select { |name, _| name.end_with?(".js") }
              .transform_values(&:first)
end

def check_static_content
  static = Http.load_static(WEB_DIR, THREEJS_DIR)
  responses = Http.responses(static, "{}")
  expected_names = Http::WEB_FILES.keys + Http::THREEJS_FILES +
                   ["model.json", "events"]
  check("static: NAMES is derived from the two file tables, and the " \
        "content table's keys are exactly NAMES without events",
        Http::NAMES == expected_names &&
        responses.keys.sort == (Http::NAMES - [Http::EVENTS]).sort &&
        responses.keys.sort == (SERVED_FILES.keys + ["model.json"]).sort &&
        responses.frozen?,
        "keys #{responses.keys.inspect}, frozen #{responses.frozen?}")

  sum_lines = File.read(File.join(THREEJS_DIR, "SHA256SUMS")).lines
  sums = sum_lines.map { |line| line.chomp.split("  ", 2).reverse }
  mismatched = sums.reject do |name, hash|
    Digest::SHA256.file(File.join(THREEJS_DIR, name)).hexdigest == hash &&
      RELEASE_SHA256[name] == hash
  end
  check("static: SHA256SUMS lists THREEJS_FILES and LICENSE once each, " \
        "every one with the release's hash, which the file has",
        sums.map(&:first).sort == (Http::THREEJS_FILES + ["LICENSE"]).sort &&
        sums.length == sums.to_h.length && mismatched.empty?,
        "listed #{sums.map(&:first).inspect}, mismatched " \
        "#{mismatched.map(&:first).inspect}")

  error = begin
    Http.content_type("panel.txt")
    nil
  rescue Http::ContentError => e
    e
  end
  check("static: a name whose extension the content-type table lacks is " \
        "refused", !error.nil?, "panel.txt has a content type")

  check_index_html
  check_page_constructs
  check_import_graph
  check_page_syntax
end

def check_index_html
  html = File.read(File.join(WEB_DIR, "index.html"))
  scripts = html.scan(%r{<script\b([^>]*)>(.*?)</script>}im)
  inline = scripts.reject { |_, body| body.strip.empty? }
  first = scripts.first
  map_hash = if inline.length == 1
               [Digest::SHA256.digest(inline[0][1])].pack("m0")
             end
  policy_hashes = Http::SECURITY_HEADERS.scan(/'sha256-([^']+)'/).flatten
  parsed = begin
    JSON.parse(inline.dig(0, 1).to_s)
  rescue JSON::ParserError
    nil
  end
  check("static: index.html has one inline script, the import map, first " \
        "of its scripts, whose hash is the policy's one script hash",
        inline.length == 1 && first.equal?(inline[0]) &&
        first[0].include?('type="importmap"') &&
        policy_hashes == [map_hash] &&
        parsed == { "imports" => { "three" => "./three.module.js" } } &&
        inline[0][1] == IMPORT_MAP,
        "scripts #{scripts.inspect}, policy hashes #{policy_hashes.inspect}, " \
        "map hash #{map_hash.inspect}")

  html_constructs = {
    "style element" => html.match?(/<style/i),
    "style attribute" => html.match?(/\sstyle\s*=/i),
    "event attribute" => html.match?(/\son[a-z]+\s*=/i)
  }.select { |_, found| found }.keys
  check("static: index.html has no style element, style or event attribute",
        html_constructs.empty?, "found #{html_constructs.inspect}")
end

def check_page_constructs
  found = served_javascript.flat_map do |name, path|
    js = File.read(path)
    {
      "innerHTML" => js.include?("innerHTML"),
      "eval(" => js.include?("eval("),
      "new Function" => js.match?(/\bnew\s+Function\b/),
      "import(" => js.match?(/\bimport\(/)
    }.select { |_, present| present }.keys.map { |c| "#{name}: #{c}" }
  end
  check("static: no served JavaScript file has innerHTML, eval(, " \
        "new Function or import(", found.empty?, found.inspect)

  absolute = PAGE_IMPORTS.keys.select do |name|
    js = File.read(File.join(WEB_DIR, name))
    js.match?(%r{[a-z]+://}i) || js.match?(%r{["'`]//})
  end
  check("static: the page's own modules have no absolute URL",
        absolute.empty?, absolute.inspect)

  writers = instance_color_functions(File.read(File.join(WEB_DIR, "scene.js")))
  others = (PAGE_IMPORTS.keys - ["scene.js"]).select do |name|
    File.read(File.join(WEB_DIR, name)).include?("instanceColor")
  end
  check("static: instanceColor appears in one function of scene.js only",
        writers.length == 1 && !writers.include?(nil) && others.empty?,
        "functions #{writers.inspect}, other modules #{others.inspect}")

  # scene.js replaces three.js's no-op tone curve by its text; if that
  # text is not the released line, the page refuses to draw.
  released = File.read(File.join(WEB_DIR, "scene.js"))[RELEASED_TONE_CURVE, 1]
  count = if released
            File.read(File.join(THREEJS_DIR, "three.module.js"))
                .scan(released).length
          else
            0
          end
  check("static: three.module.js holds scene.js's RELEASED_TONE_CURVE, " \
        "the line the tone curve replaces, exactly once",
        count == 1, "#{released.inspect}: #{count} times")

  # scene.js replaces the bloom pass's high-pass material, an internal
  # field, so the pass blurs the lights alone; render() must still draw
  # its first step with that field, or the page's material is never used.
  bloom = File.read(File.join(THREEJS_DIR, "examples", "jsm",
                              "postprocessing", "UnrealBloomPass.js"))
  uses = bloom.scan(BLOOM_HIGH_PASS_STEP).length
  check("static: UnrealBloomPass.js draws its first step with " \
        "materialHighPassFilter, the field scene.js replaces, exactly once",
        uses == 1, "#{BLOOM_HIGH_PASS_STEP.inspect}: #{uses} times")

  # The glow's source target takes the samples of the renderer's scene
  # target, so a subpixel light covers the same share of a pixel in both.
  samples = File.read(File.join(WEB_DIR, "scene.js"))[SCENE_SAMPLES, 1]
  scene_target = File.read(File.join(THREEJS_DIR, "three.module.js"))
                     .scan(OUTPUT_SAMPLES).flatten
  check("static: scene.js's SCENE_SAMPLES equals the samples of " \
        "three.module.js's scene target, which it sets in one place",
        !samples.nil? && scene_target == [samples],
        "SCENE_SAMPLES #{samples.inspect}, scene target #{scene_target}")
end

# scene.js's definition of SCENE_SAMPLES, and the line of three.module.js's
# WebGLOutput that gives its multisampled scene target its samples; the
# first group of each is the number.
SCENE_SAMPLES = /^const SCENE_SAMPLES = (\d+);$/
OUTPUT_SAMPLES = /^\t\tsamples: antialias \? (\d+) : 0,$/

# The line of UnrealBloomPass.js's render() that makes the pass's
# materialHighPassFilter its quad's material for the first step.
BLOOM_HIGH_PASS_STEP = "this._fsQuad.material = this.materialHighPassFilter;"

# scene.js's definition of RELEASED_TONE_CURVE, a single string literal;
# the first group is the line it holds.
RELEASED_TONE_CURVE = /^const RELEASED_TONE_CURVE =\s+"([^"\\]+)";$/

# The top-level functions of a module's text in which instanceColor
# appears, by name, nil standing for text outside every function. A
# top-level function starts at a line beginning "function" or "export
# function" and ends at the next line that is a lone "}".
def instance_color_functions(js)
  current = nil
  found = []
  js.each_line do |line|
    if (start = line.match(/\A(?:export )?function (\w+)/))
      current = start[1]
    end
    found << current if line.include?("instanceColor")
    current = nil if line.chomp == "}"
  end
  found.uniq
end

# The module a line at a file's first column names: from '...' after
# import, export or a closing brace, or import '...'.
IMPORT_LINE = /\A(?:import|export|\}).*\bfrom\s+["']([^"']+)["']|
               \Aimport\s+["']([^"']+)["']/x

# Resolve a relative specifier against the served name of the file that
# holds it, as a browser resolves it against the file's URL. Returns nil
# for a path that leaves the token's directory.
def resolve_specifier(name, specifier)
  segments = name.split("/")[0...-1]
  specifier.split("/").each do |segment|
    case segment
    when "." then next
    when ".." then return nil if segments.pop.nil?
    else segments << segment
    end
  end
  segments.join("/")
end

def check_import_graph
  bad = []
  edges = {}
  served_javascript.each do |name, path|
    edges[name] = []
    File.foreach(path) do |line|
      match = line.match(IMPORT_LINE)
      next if match.nil?

      specifier = match[1] || match[2]
      edges[name] << specifier
      if specifier == "three"
        next
      elsif specifier.start_with?("./", "../")
        target = resolve_specifier(name, specifier)
        bad << "#{name}: #{specifier}" unless SERVED_FILES.key?(target)
      else
        bad << "#{name}: bare #{specifier}"
      end
    end
  end
  check("static: every served module imports only served names, by " \
        "relative paths, or the bare name three",
        bad.empty?, bad.inspect)
  page_edges = edges.slice(*PAGE_IMPORTS.keys)
  check("static: the page's own modules import exactly the edges of " \
        "PAGE_IMPORTS",
        page_edges.transform_values(&:sort) ==
        PAGE_IMPORTS.transform_values(&:sort),
        page_edges.inspect)
end

# Every served JavaScript file and the two test drivers must parse as an ES
# module. The check runs where a JavaScript shell that only parses is at
# hand: macOS's JavaScriptCore shell, whose checkModuleSyntax() parses a
# source without running it.
JSC = "/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/" \
      "Helpers/jsc"

def check_page_syntax
  unless File.executable?(JSC)
    puts "skip: the modules' syntax: no JavaScriptCore shell at #{JSC}"
    return
  end

  paths = served_javascript.values +
          %w[test-orbit.js test-shapes.js test-stats.js].map do |f|
            File.join(PANEL_DIR, f)
          end
  script = paths.map { |path| "checkModuleSyntax(read(#{path.dump}));" }
                .join(" ") + " print('parsed');"
  output, ended = IO.popen([[JSC, JSC], "-e", script],
                           err: [:child, :out]) do |io|
    result = read_to_end(io, 30)
    Process.kill(:KILL, io.pid) unless result[1]
    result
  end
  check("static: every served JavaScript file and the three test drivers " \
        "parse as ES modules",
        ended && output == "parsed\n",
        ended ? output : "no end within #{time_bound(30)} s: #{output.inspect}")
end

# ---- The message decoder -------------------------------------------------

def decode_capture(path)
  reader = Channel::Reader.new(File.open(path, "rb"))
  while (message = reader.read)
    case message
    when Channel::Hello
      puts "HELLO #{message.to_h.map { |k, v| "#{k}=#{v}" }.join(' ')}"
    when Channel::Frame
      puts "FRAME seq=#{message.sequence} cycle=#{message.cycle} " \
           "cycles=#{message.cycles} time_ns=#{message.time_ns} " \
           "held=#{message.held} running=#{message.running} " \
           "dropped=#{message.dropped} " \
           "duty=#{message.duty.unpack1('H*')}"
    when Channel::State
      puts "STATE seq=#{message.sequence} #{message.state} #{message.reason}"
    when Channel::Catalogue
      puts "CATALOGUE seq=#{message.sequence} values=#{message.values}"
      message.entries.each { |entry| puts "  #{entry.values.join(' ')}" }
    when Channel::Stats
      puts "STATS seq=#{message.sequence} host_ns=#{message.host_ns} " \
           "time_ns=#{message.time_ns} cycle=#{message.cycle} " \
           "dropped=#{message.dropped} values=#{message.values.join(',')}"
    when Channel::Ignored
      puts message.reason
    end
  end
  puts "end of file between messages"
rescue Cm2panel::Failure => e
  puts e.message
  exit 1
end

# ---- Main ----------------------------------------------------------------

if ARGV.first == "--decode"
  abort "usage: ruby #{$PROGRAM_NAME} --decode FILE" unless ARGV.length == 2
  decode_capture(ARGV[1])
  exit 0
end

check_static_content
check_layout
check_cabinet_parts
check_room
check_camera
check_shapes
check_stats
check_host_forms
check_deadlines
check_sequence_wrap
check_start_refusals
check_listening
check_content_refusals
check_report
check_channel_content
check_channel_rules
check_statistics_ignored
check_channel_ends

viewer = Viewer.new(limits: { "head-ms" => HEAD_MS }).start_serving
check_endpoints(viewer)
check_headers(viewer)
check_request_refusals(viewer)
check_random_requests(viewer)
viewer.kill

check_connection_limit
check_stream_limit
check_stalled_client
check_paused_client
check_order
check_keepalive

finish_checks("test-panel")

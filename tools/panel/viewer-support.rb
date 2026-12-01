# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What the front-panel viewer's test files share: the check list, the
# fake producer Feed, the real viewer started as the launcher starts it
# (a socket pair end as descriptor 3, a pipe's write end as descriptor
# 4, the environment LC_ALL=C alone, gems disabled), the HTTP client and
# the event-stream reader built on Socket. Each test file loads it with
# require_relative. Every process a test starts through it is recorded
# and, if it outlives its check, killed by its process ID at exit, when
# the scratch directory is removed too. Every wait below takes its bound
# in seconds on an idle host and scales it with time_bound.

PANEL_DIR = File.dirname(File.realpath(__FILE__))
REPO_DIR = File.expand_path("../..", PANEL_DIR)
$LOAD_PATH.unshift(File.join(PANEL_DIR, "lib"))

require "fileutils"
require "json"
require "rbconfig"
require "socket"
require "tmpdir"
require_relative "../../tests/time-bounds"

RUBY = RbConfig.ruby
VIEWER = File.join(PANEL_DIR, "cm2-panel")
WEB_DIR = File.join(PANEL_DIR, "web")
THREEJS_DIR = File.join(REPO_DIR, "third_party", "threejs")
SCRATCH_DIR = Dir.mktmpdir("cm2-panel-test.")

# ---- The check list ------------------------------------------------------

$failures = 0
$check_mutex = Mutex.new

def check(name, passed, detail = nil)
  $check_mutex.synchronize do
    puts "#{passed ? 'ok' : 'FAIL'}: #{name}"
    unless passed
      puts detail.to_s.gsub(/^/, "    ") if detail
      $failures += 1
    end
  end
end

def monotonic_now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# Poll the block until it returns true or time_bound(seconds) pass;
# returns whether it did. Every wait of these tests is a poll against a
# deadline, so a loaded host makes a check slower, never wrong.
def wait_until(seconds)
  deadline = monotonic_now + time_bound(seconds)
  loop do
    return true if yield
    return false if monotonic_now > deadline

    sleep(0.01)
  end
end

# Read io until end of file, within time_bound(seconds). Returns the
# bytes read and whether end of file (or a reset) came before the
# deadline.
def read_to_end(io, seconds)
  text = +"".b
  deadline = monotonic_now + time_bound(seconds)
  loop do
    remaining = deadline - monotonic_now
    return [text, false] if remaining <= 0
    next if IO.select([io], nil, nil, remaining).nil?

    chunk = io.read_nonblock(65_536, exception: false)
    return [text, true] if chunk.nil?

    text << chunk unless chunk == :wait_readable
  end
rescue Errno::ECONNRESET
  [text, true]
end

# Write bytes whole within time_bound(seconds), or raise.
def write_within(io, bytes, seconds)
  bound = time_bound(seconds)
  deadline = monotonic_now + bound
  offset = 0
  while offset < bytes.bytesize
    written = io.write_nonblock(bytes.byteslice(offset..), exception: false)
    if written == :wait_writable
      remaining = deadline - monotonic_now
      if remaining <= 0 || IO.select(nil, [io], nil, remaining).nil?
        raise "a write of #{bytes.bytesize} bytes did not finish in " \
              "#{bound} s"
      end
      next
    end
    offset += written
  end
end

# A TCP connection to the viewer, made within time_bound(seconds); raises
# a SystemCallError when it cannot be made. receive_buffer, when given,
# is set before the connection, so a client can hold little unread data.
def connect_to(port, receive_buffer: nil, seconds: 5)
  socket = Socket.new(:INET, :STREAM)
  socket.setsockopt(:SOCKET, :RCVBUF, receive_buffer) if receive_buffer
  address = Socket.sockaddr_in(port, "127.0.0.1")
  if socket.connect_nonblock(address, exception: false) == :wait_writable
    if IO.select(nil, [socket], nil, time_bound(seconds)).nil?
      socket.close
      raise Errno::ETIMEDOUT, "connect to 127.0.0.1:#{port}"
    end
    socket.connect_nonblock(address, exception: false)
  end
  socket
end

# ---- The fake producer ---------------------------------------------------

# Channel messages, byte for byte as cm2-emu's panel encodes them. Each
# field can be overridden, so a test can break one rule at a time.
module Feed
  def self.header(type, length, sequence, magic: "CM2P", version: 2)
    [magic, version, type, length, sequence].pack("a4 v v V V")
  end

  CONFIGURATION = "model cm-2\nclock-hz 7000000\nprocessors 8192\n" \
                  "sequencers 1\nchip beta\nmemory-bits 65536\n"

  # configuration is the text before its NUL padding, padding the field
  # whatever is left of 1,024 bytes; reserved is the four bytes at 100,
  # reserved_end the eight at 1,176.
  def self.hello(sequence: 0, model: "cm-2", chip: "beta",
                 processors: 8192, sequencers: 1, first_chip: 0,
                 lights: nil, lights_per_section: nil, clock_hz: 7_000_000,
                 memory_bits: 65_536, frame_period_ns: 16_666_667, flags: 1,
                 sha256: "\x5a".b * 32, reserved: "\0".b * 4, title: "CM-2",
                 symbols_sha256: "\0".b * 32, configuration: CONFIGURATION,
                 reserved_end: "\0".b * 8, length: 1184, magic: "CM2P",
                 version: 2, type: 1)
    lights ||= processors / 16
    lights_per_section ||= lights / sequencers
    payload = [model, chip].pack("a16 a16") +
              [processors, sequencers, first_chip, lights,
               lights_per_section, clock_hz, memory_bits, frame_period_ns,
               flags].pack("V9") + sha256.b + reserved.b +
              [title].pack("a16") + symbols_sha256.b +
              configuration.b.ljust(1024, "\0") + reserved_end.b
    header(type, length, sequence, magic: magic, version: version) + payload
  end

  # One catalogue entry, 72 bytes, its fields as numbers.
  def self.entry(name: "ififo-level", title: "input FIFO", unit: 3, kind: 2,
                 origin: 1, group: 1, scope: 1, reserved: "\0".b * 3,
                 full_scale: 512)
    [name, title, unit, kind, origin, group, scope].pack("a24 a32 C5") +
      reserved.b + [full_scale].pack("Q<")
  end

  # A CATALOGUE of the given entries; values counts each entry scoped per
  # sequencer once per sequencer unless given.
  def self.catalogue(sequence, entries: [entry, entry(name: "warnings",
                                                      title: "warnings",
                                                      unit: 1, kind: 1,
                                                      origin: 3, group: 4,
                                                      scope: 0,
                                                      full_scale: 0)],
                     sequencers: 1, count: nil, values: nil, length: nil)
    values ||= entries.sum { |e| e.getbyte(60) == 1 ? sequencers : 1 }
    payload = [count || entries.length, values].pack("V V") + entries.join
    header(4, length || payload.bytesize, sequence) + payload
  end

  # A STATS of the given values.
  def self.stats(sequence, values: [7, 3], host_ns: 1000, time_ns: 5000,
                 cycle: 1000, dropped: 0, count: nil, length: nil)
    payload = [host_ns, time_ns, cycle, count || values.length,
               dropped].pack("Q< Q< Q< V V") + values.pack("Q<*")
    header(5, length || payload.bytesize, sequence) + payload
  end

  def self.frame(sequence, lights, cycle: 1000, cycles: 100, time_ns: 5000,
                 held: false, running: 0, flags: nil, dropped: 0, duty: nil,
                 length: nil)
    flags ||= (held ? 1 : 0) | (running << 1)
    duty ||= Array.new(lights) { |i| (i * 7) & 255 }.pack("C*")
    payload = [cycle, cycles, time_ns, flags, dropped].pack("Q< Q< Q< V V") +
              duty.b
    header(2, length || payload.bytesize, sequence) + payload
  end

  def self.held_frame(sequence, lights, latches, cycle: 2000, time_ns: 9000)
    duty = latches.map { |lit| lit ? 255 : 0 }.pack("C*")
    frame(sequence, lights, cycle: cycle, cycles: 0, time_ns: time_ns,
                            held: true, duty: duty)
  end

  def self.state(sequence, state: 1, reason: "", reserved: 0)
    payload = [state, reserved, reason].pack("V V a64")
    header(3, payload.bytesize, sequence) + payload
  end

  # A MICROCODE, by default a glimpse of an identified known image,
  # named, with a feed of one name and one code. feed is a list of
  # [code, name] pairs; feed_count, the count field, defaults to its
  # length.
  def self.microcode(sequence, time_ns: 5000, sequencer: 0, state: 2,
                     address: 0x1234, flags: 1 | 2 | 8,
                     digest: "\x11".b * 32, image: "\x22".b * 32,
                     version: 6104, dispatch_cycle: 16, model: "cm-2",
                     layout: "primary", release: "CMOST 6.1.1",
                     routine: "wait-loop", word: "SEQ=0(CONT)", macros: 5,
                     feed: [[0, "add"], [77, ""]], feed_count: nil,
                     reserved: 0, length: 3480)
    entries = feed.map { |code, name| [code, name].pack("V a132") }
                  .join.ljust(8 * 136, "\0")
    payload = [time_ns, sequencer, state, address, flags].pack("Q< V4") +
              digest.b + image.b + [version, dispatch_cycle].pack("V2") +
              [model, layout, release, routine, word]
              .pack("a16 a16 a64 a136 a2048") +
              [macros, feed_count || feed.length, reserved].pack("Q< V2") +
              entries
    header(6, length, sequence) + payload
  end
end

# ---- Running the viewer --------------------------------------------------

$started_pids = []
$pid_mutex = Mutex.new

# The report's one line: the URL with a port of 1 to 65535 without
# leading zeros, and a token of 32 lowercase hex digits.
REPORT_LINE = %r{\Ahttp://127\.0\.0\.1:([1-9][0-9]{0,4})/([0-9a-f]{32})/\n\z}

# A child process whose ID is recorded in $started_pids while it runs, so
# that it is killed at exit if a check leaves it running; the including
# class sets @pid and @status, nil until reaped.
module RecordedProcess
  # The exit status, waiting at most time_bound(seconds); nil if it still
  # runs.
  def wait(seconds)
    return @status if @status

    deadline = monotonic_now + time_bound(seconds)
    loop do
      _, status = Process.wait2(@pid, Process::WNOHANG)
      if status
        @status = status
        $pid_mutex.synchronize { $started_pids.delete(@pid) }
        return status
      end
      return nil if monotonic_now > deadline

      sleep(0.01)
    end
  end

  def kill
    return if @status

    begin
      Process.kill(:KILL, @pid)
    rescue Errno::ESRCH
      nil
    end
    wait(10)
  end
end

# One run of the real viewer, started as the launcher starts it.
class Viewer
  include RecordedProcess

  # fds maps the viewer's descriptors 3 and 4 to IOs, which are closed in
  # the test once the viewer holds them; when it is nil, a fresh socket
  # pair and pipe serve, whose other ends the test keeps as channel and
  # report. arguments replaces the whole argument list.
  def initialize(port: 0, limits: {}, threejs_dir: THREEJS_DIR, fds: nil,
                 arguments: nil)
    @log_path = File.join(SCRATCH_DIR, "viewer-#{object_id}.log")
    if fds.nil?
      @channel, channel_end = UNIXSocket.pair
      @report, report_end = IO.pipe
      fds = { 3 => channel_end, 4 => report_end }
    end
    arguments ||= ["--channel-fd", "3", "--report-fd", "4",
                   "--port", port.to_s, "--threejs-dir", threejs_dir] +
                  limits.flat_map do |name, value|
                    ["--limit", "#{name}=#{value}"]
                  end
    log = File.open(@log_path, "w")
    @pid = Process.spawn({ "LC_ALL" => "C" }, [RUBY, RUBY], "--disable-gems",
                         VIEWER, *arguments,
                         { in: File::NULL, out: log, err: log,
                           unsetenv_others: true, close_others: true,
                           pgroup: true }.merge(fds))
    $pid_mutex.synchronize { $started_pids << @pid }
    log.close
    fds.each_value(&:close)
    @status = nil
  end

  # Write to the channel; a viewer that stops reading fails the test
  # instead of hanging it.
  def write(bytes)
    write_within(@channel, bytes, 20)
  end

  # Close the test's end of the channel: end of file for the viewer, once
  # no producer the test started holds a copy.
  def end_channel
    @channel.close unless @channel.closed?
  end

  # Everything on the report pipe up to end of file, read within seconds;
  # nil when the pipe stays open longer.
  def read_report(seconds)
    text, ended = read_to_end(@report, seconds)
    ended ? text : nil
  end

  # Whether the report pipe has anything to read, or its end, now.
  def report_ready?
    !IO.select([@report], nil, nil, 0).nil?
  end

  # Start serving: HELLO and the first STATE, with catalogue, a
  # CATALOGUE's bytes, between them when it is given, as panel_open()
  # writes them, then the report. Without the CATALOGUE the first STATE
  # takes sequence number 1, with it 2. Returns self, with port and token
  # set.
  def start_serving(hello: Feed.hello, catalogue: nil)
    write(hello + (catalogue ? catalogue + Feed.state(2) : Feed.state(1)))
    report = read_report(START_SECONDS)
    raise "no report from the viewer: #{report.inspect}; log: #{log}" unless
      take_report(report)

    self
  end

  # Take the port and the token from the report, which must be exactly
  # REPORT_LINE. Returns whether it was.
  def take_report(report)
    match = report&.match(REPORT_LINE)
    return false if match.nil? || Integer(match[1], 10) > 65_535

    @port = Integer(match[1], 10)
    @token = match[2]
    true
  end

  attr_reader :port, :token

  # The test's end of the channel, which a test may hand to another
  # producer; nil when the test gave the viewer its descriptors.
  attr_reader :channel

  def log
    File.exist?(@log_path) ? File.read(@log_path) : ""
  end
end

at_exit do
  $pid_mutex.synchronize { $started_pids.dup }.each do |pid|
    Process.kill(:KILL, pid)
    Process.wait(pid)
  rescue SystemCallError
    nil
  end
  FileUtils.rm_rf(SCRATCH_DIR)
end

# Run the block once per item, at most width at a time, each in a thread.
def concurrently(items, width: 8, &block)
  items.each_slice(width) do |slice|
    slice.map { |item| Thread.new(item, &block) }.each(&:join)
  end
end

# ---- The HTTP client -----------------------------------------------------

Response = Struct.new(:status, :headers, :body, :raw)

# Send bytes to the viewer and read until it closes, within seconds.
# Returns what it answered: a Response, or nil when it closed without a
# byte.
def exchange(port, bytes, seconds: 10)
  socket = connect_to(port, seconds: seconds)
  write_within(socket, bytes, seconds)
  raw, = read_to_end(socket, seconds)
  socket.close
  parse_response(raw)
rescue SystemCallError
  nil
end

def parse_response(raw)
  return nil if raw.empty?

  head, body = raw.split("\r\n\r\n", 2)
  status_line, *header_lines = head.split("\r\n")
  status = status_line[%r{\AHTTP/1\.1 ([0-9]{3}) }, 1]&.to_i
  headers = header_lines.map { |line| line.split(": ", 2) }
  Response.new(status, headers, body.to_s, raw)
end

def get(viewer, name, host: nil)
  host ||= "127.0.0.1:#{viewer.port}"
  exchange(viewer.port, "GET /#{viewer.token}/#{name} HTTP/1.1\r\n" \
                        "Host: #{host}\r\n\r\n")
end

# An event stream: the request, then whatever the viewer writes, parsed
# into events as it arrives.
class EventStream
  Event = Struct.new(:type, :data)

  attr_reader :status, :events, :raw, :error

  # With send_request false the stream connects now and asks for events
  # only when request is called, so a test can hold a connection open
  # across the channel's end. A connection that fails leaves the stream
  # closed, with no status, and its error.
  def initialize(viewer, receive_buffer: nil, send_request: true)
    @viewer = viewer
    @raw = +"".b
    @parsed_to = 0
    @status = nil
    @events = []
    @closed = false
    @error = nil
    @socket = connect_to(viewer.port, receive_buffer: receive_buffer)
    request if send_request
  rescue SystemCallError => e
    @error = e
    @closed = true
  end

  def request
    return if @socket.nil?

    write_within(@socket, "GET /#{@viewer.token}/events HTTP/1.1\r\n" \
                          "Host: 127.0.0.1:#{@viewer.port}\r\n\r\n", 5)
  rescue SystemCallError => e
    @error = e
    @closed = true
  end

  def closed?
    @closed
  end

  # Read for at most time_bound(seconds), until the stream closes or the
  # block, given the events so far, returns true. A drain of what has
  # already arrived, a window rather than a bound, passes scaled: false.
  def pump(seconds, scaled: true)
    deadline = monotonic_now + (scaled ? time_bound(seconds) : seconds)
    loop do
      return if @closed || (block_given? && yield(@events))

      remaining = deadline - monotonic_now
      return if remaining <= 0
      next if IO.select([@socket], nil, nil, [remaining, 0.05].min).nil?

      chunk = @socket.read_nonblock(262_144, exception: false)
      if chunk.nil?
        @closed = true
      elsif chunk != :wait_readable
        @raw << chunk
        parse
      end
    end
  rescue SystemCallError => e
    @error ||= e unless e.is_a?(Errno::ECONNRESET)
    @closed = true
  end

  def frames
    @events.select { |event| event.type == "frame" }
  end

  def close
    @socket&.close
  end

  private

  def parse
    if @status.nil?
      head_end = @raw.index("\r\n\r\n")
      return if head_end.nil?

      @status = @raw[%r{\AHTTP/1\.1 ([0-9]{3})}, 1].to_i
      @parsed_to = head_end + 4
    end
    while (block_end = @raw.index("\n\n", @parsed_to))
      block = @raw.byteslice(@parsed_to, block_end - @parsed_to)
      @parsed_to = block_end + 2
      fields = block.lines(chomp: true).to_h { |line| line.split(": ", 2) }
      next unless fields.key?("event")

      @events << Event.new(fields["event"], JSON.parse(fields["data"]))
    end
  end
end

# How long a viewer may take to start and to fail; generous, since a
# loaded host can take seconds to start Ruby.
START_SECONDS = 30

# The sequence number of the last frame a stream has received.
def last_seq(stream)
  stream.frames.last&.data&.fetch("seq")
end

# Print the file's verdict, named name, and exit: 0 when every check
# passed.
def finish_checks(name)
  if $failures.zero?
    puts "#{name}: ok"
    exit 0
  end
  puts "#{name}: #{$failures} failed"
  exit 1
end

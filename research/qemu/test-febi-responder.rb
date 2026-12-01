#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Test febi-responder.rb against a stand-in for QEMU's end of the channel.
#
#   test-febi-responder.rb
#
# The test listens on a Unix socket in a private temporary directory, starts
# febi-responder.rb from this file's directory with the same Ruby, sends it
# forwarding-protocol requests and checks each reply against the rules in
# the responder's header: the default mode, where every read returns 0, and
# the register model of -r. It also checks the log format and the usage
# errors. Each check prints one line. Every wait has a deadline, so a
# responder that dies or hangs fails its scenario instead of hanging the
# test.
#
# Exit status: 0 when every check passes, 1 when one fails, 2 when the test
# cannot run.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "test-febi-responder.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "rbconfig"
require "socket"
require "tmpdir"
require_relative "../../tests/time-bounds"

RESPONDER = File.join(__dir__, "febi-responder.rb")
REQUEST_FORMAT = "CCnNNQ>"      # op, size, reserved, offset, data, time
REPLY_FORMAT = "Cx3N"           # status, three zero bytes, data
REPLY_SIZE = 8
DONE, BUS_ERROR = 0, 1
UNIT = 0x10000                  # the size of one unit's window
TIMEOUT = time_bound(10)        # seconds to wait for the responder
POLL = 0.05                     # seconds between checks while waiting

# The responder did not do its part: it exited, stopped answering or did
# not exit. The scenario fails, and the test goes on.
class ResponderError < StandardError; end

def monotonic_now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# The exit status of child PID, waiting at most TIMEOUT seconds.
def wait_for_exit(pid)
  deadline = monotonic_now + TIMEOUT
  loop do
    _, status = Process.wait2(pid, Process::WNOHANG)
    return status.exitstatus if status
    raise ResponderError, "the responder did not exit" if monotonic_now > deadline

    sleep POLL
  end
end

# One responder process and QEMU's end of its connection.
class Channel
  attr_reader :log

  def initialize(dir, flags)
    path = File.join(dir, "febi.sock")
    @log = File.join(dir, "febi.log")
    server = UNIXServer.new(path)
    @pid = Process.spawn(RbConfig.ruby, RESPONDER, *flags, path, @log)
    @running = true
    @sock = accept(server)
  rescue ResponderError
    kill
    raise
  ensure
    server&.close
  end

  # The [status, data] reply to one request.
  def request(op, offset, data: 0, size: 4, reserved: 0)
    @sock.write([op.ord, size, reserved, offset, data, 0].pack(REQUEST_FORMAT))
    raise ResponderError, "no reply in #{TIMEOUT} s" unless @sock.wait_readable(TIMEOUT)

    reply = @sock.read(REPLY_SIZE)
    if reply.nil? || reply.bytesize < REPLY_SIZE
      raise ResponderError, "the responder closed the connection"
    end
    reply.unpack(REPLY_FORMAT)
  end

  def read(offset, **options)
    request("R", offset, **options)
  end

  def write(offset, data, **options)
    request("W", offset, data: data, **options)
  end

  # Close QEMU's end and return the responder's exit status.
  def finish
    @sock.close
    status = wait_for_exit(@pid)
    @running = false
    status
  end

  # Stop the responder if it is still running. Only a child not yet reaped
  # is signalled, so its process ID cannot belong to another process.
  def kill
    return unless @running

    @running = false
    Process.kill("KILL", @pid)
    Process.wait(@pid)
  rescue Errno::ESRCH, Errno::ECHILD
    nil
  end

  private

  # The responder's connection, once it makes one.
  def accept(server)
    deadline = monotonic_now + TIMEOUT
    until server.wait_readable(POLL)
      if Process.wait(@pid, Process::WNOHANG)
        @running = false
        raise ResponderError, "the responder exited before connecting"
      end
      raise ResponderError, "the responder did not connect" if monotonic_now > deadline
    end
    server.accept
  end
end

# The checks, each printed as it runs, and the count of failures.
class Suite
  attr_reader :failures

  def initialize
    @failures = 0
  end

  def check(what, got, want)
    ok = got == want
    @failures += 1 unless ok
    puts "#{ok ? 'ok  ' : 'FAIL'} #{what}: got #{got.inspect}" \
         "#{ok ? '' : ", want #{want.inspect}"}"
  end

  # The default mode: every read returns 0, every write is accepted.
  def test_default(dir)
    with_channel("default", dir, []) do |ch|
      ch.write(0x1000, 0x4b68)
      check "default: read after write", ch.read(0x1000), [DONE, 0]
      check "default: write reply", ch.write(0x2400, 5), [DONE, 0]
      check "default: last unit", ch.read((3 * UNIT) + 0xfffc), [DONE, 0]
      check "default: past the window", ch.read(4 * UNIT)[0], BUS_ERROR
      check "default: reserved field", ch.read(0, reserved: 1)[0], BUS_ERROR
      check "default: size 3", ch.read(0, size: 3)[0], BUS_ERROR
      check "default: unknown op", ch.request("X", 0)[0], BUS_ERROR
      check "default: exit status", ch.finish, 0
      # febi-compare.rb parses this format.
      lines = File.readlines(ch.log, chomp: true)
      check "default: log lines", lines.size, 8
      check "default: write logged", lines[0],
            "0 0 W unit 0 offset 0x1000 size 4 data 0x00004b68"
      check "default: bus error logged", lines[4],
            "4 0 R unit 4 offset 0x0000 size 4 data 0x00000000 BUS-ERROR"
    end
  end

  # The register model of -r.
  def test_model(dir)
    with_channel("-r", dir, ["-r"]) do |ch|
      check "-r: unwritten register", ch.read(0x1000), [DONE, 0]
      ch.write(0x1000, 0x4b68)
      check "-r: read back", ch.read(0x1000), [DONE, 0x4b68]
      check "-r: same 1 KB window", ch.read(0x13fc), [DONE, 0x4b68]
      check "-r: other unit untouched", ch.read(UNIT + 0x1000), [DONE, 0]

      ch.write(0x0000, 0xf71a00b2)
      check "-r: CSR latched byte reads 0", ch.read(0x0000), [DONE, 0x001a00b2]
      { "HSTAT" => 0x0c00, "UCSR1" => 0x1c00, "UCSR2" => 0x2000,
        "FIFO" => 0x4000 }.each do |name, offset|
        ch.write(offset, 0x1234)
        check "-r: #{name} reads 0", ch.read(offset), [DONE, 0]
      end
      ch.write(0x8004, 0xab)
      check "-r: EEPROM word", ch.read(0x8004), [DONE, 0xab]
      check "-r: next EEPROM word", ch.read(0x8008), [DONE, 0]

      # Two control-store entries, then entry 5 read back.
      ch.write(0x2400, 5)
      [1, 2, 3, 4].each { |word| ch.write(0x2800, word) }
      ch.write(0x2400, 6)
      4.times { ch.write(0x2800, 9) }
      ch.write(0x2400, 5)
      check "-r: control-store entry",
            Array.new(4) { ch.read(0x2800)[1] }, [1, 2, 3, 4]
      check "-r: wraps after word 3", ch.read(0x2800)[1], 1
      ch.write(0x2400, 5)
      check "-r: UCCSA write restarts at word 0", ch.read(0x2800)[1], 1
      check "-r: UCCSA reads back", ch.read(0x2400), [DONE, 5]

      # Entry 0x30005, written through UCCSA 0x70005 and read through 0x30005.
      ch.write(0x2400, 0x7_0005)
      check "-r: UCCSA keeps the full value", ch.read(0x2400)[1], 0x7_0005
      ch.write(0x2800, 0x77)
      ch.write(0x2400, 0x3_0005)
      check "-r: entry from the low 18 bits", ch.read(0x2800)[1], 0x77
      ch.write(UNIT + 0x2400, 5)
      check "-r: control store per unit", ch.read(UNIT + 0x2800)[1], 0

      ch.write(0x1800, 0x12, size: 1)
      check "-r: byte write replaces it", ch.read(0x1800), [DONE, 0x12]
      check "-r: bad request", ch.read(0, size: 3)[0], BUS_ERROR
      check "-r: exit status", ch.finish, 0
    end
  end

  # Arguments the responder must refuse with its usage message.
  def test_usage(dir)
    sock = File.join(dir, "absent.sock")
    [[], [sock, "-r"], ["-x", sock], ["-r"], [sock, "a", "b"]].each do |args|
      pid = Process.spawn(RbConfig.ruby, RESPONDER, *args, err: File::NULL)
      status = begin
        wait_for_exit(pid)
      rescue ResponderError => e
        Process.kill("KILL", pid)
        Process.wait(pid)
        e.message
      end
      check "usage: #{args.inspect}", status, 2
    end
  end

  private

  # Run one scenario on a new Channel. A ResponderError fails the scenario
  # and stops the responder if it is still running.
  def with_channel(scenario, dir, flags)
    channel = Channel.new(dir, flags)
    yield channel
  rescue ResponderError => e
    @failures += 1
    puts "FAIL #{scenario}: #{e.message}"
  ensure
    channel&.kill
  end
end

def main
  suite = Suite.new
  # Under /tmp, so the socket paths stay within the Unix socket limit.
  Dir.mktmpdir("febi-test", "/tmp") do |dir|
    %w[default model usage].each { |name| Dir.mkdir(File.join(dir, name)) }
    suite.test_default(File.join(dir, "default"))
    suite.test_model(File.join(dir, "model"))
    suite.test_usage(File.join(dir, "usage"))
  end
  failures = suite.failures
  puts failures.zero? ? "all checks passed" : "#{failures} checks failed"
  failures.zero? ? 0 : 1
rescue SystemCallError, IOError => e
  $stderr.puts "test-febi-responder.rb: cannot run: #{e.message}"
  2
end

exit main

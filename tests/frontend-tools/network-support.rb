# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What the guest network's scenarios share, test-launcher-network.rb and
# test-launcher-x11.rb: a session with the guest network's files, and
# recorded single-user runs on it through the real launcher, cm2-emu and
# QEMU. The runs themselves, the typing and the skip are
# coldboot-support.rb's.
#
# The scenarios run on a session that "cm2-launcher session-import" makes from
# the disk CM2_COLDBOOT_DISK names, the research installation the
# cold-boot tests boot, since no image built from the user's media is at
# hand. That disk has none of the network's files, as no disk the image
# builder did not make has, so the session's first run, the setup run,
# without -N, installs the generator's hostname, hosts and netmasks
# files for the shipped configuration as the builder's setup step 9
# does: it removes every /etc/hostname.* file, installs hostname as
# /etc/hostname.le0, hosts as /etc/hosts and netmasks as /etc/netmasks,
# each mode 0644, and checks that /etc/hostname.le0 is the only file
# "ls /etc/hostname.*" lists and that each file holds the generator's
# bytes, read back with od -b. Every later boot of the session then
# brings le0 up at 10.0.2.15 from those files, through SunOS's
# /etc/rc.boot. The setup run also keeps the Ethernet address the
# kernel prints at boot without the network, and a scenario may give it
# further steps of its own.
#
# The scenarios need CM2_QEMU and CM2_COLDBOOT_DISK (NETWORK_INPUTS) and
# skip themselves, with a message, unless both are set; the cm2-qemu
# installation must be built with libslirp, as cm2-qemu's build
# requires. The guest's console and the run's files are kept as
# e2e-support.rb says: a failed check of a run prints the console's
# tail once, escaped.

require_relative "coldboot-support"
require "securerandom"
require "socket"

NETWORK_CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")

# The inputs every network scenario needs: each variable, and what is
# not done without it.
NETWORK_INPUTS = {
  "CM2_QEMU" => "no front end runs",
  "CM2_COLDBOOT_DISK" => "no SunOS disk is booted"
}.freeze

# The generator's network files and where setup step 9 installs them.
NETWORK_FILES = { "hostname" => "/etc/hostname.le0", "hosts" => "/etc/hosts",
                  "netmasks" => "/etc/netmasks" }.freeze

# SunOS 4.1.4's telnet client [SUNOS414-CD], as the research disk holds
# it.
TELNET = "/usr/ucb/telnet"

# The line the kernel prints of the Ethernet address it gives le0, as the
# console logs of historical/qemu/runs/starlisp-1 hold it.
ETHERNET_ADDRESS_LINE = /^Ethernet address = (\h{1,2}(?::\h{1,2}){5})\r*$/

# Host-time bounds, in seconds, of the network scenarios' own steps, for
# an idle host and scaled by time_bound like coldboot-support.rb's. The
# setup run's installation and readback of the three files, a dozen
# shell commands, share NETWORK_INSTALL_LIMIT_S. A single-user halt with
# no CM attached and the replay of a run that attaches none are far
# shorter than a cold boot's, whose bounds coldboot-support.rb gives:
# the whole of test-launcher-network.rb, two of each included, took
# 38 s and 43 s on the primary host at load averages of 50 to 120.
NETWORK_INSTALL_LIMIT_S = 24
NETWORK_HALT_LIMIT_S = 15
NETWORK_REPLAY_LIMIT_S = 18

# What a scenario's runs start from: the session, and the Ethernet
# address the kernel printed in the setup run, without -N.
NetworkSession = Data.define(:path, :ethernet_address)

# The bytes od -b printed in text, or nil unless text is exactly what od
# prints of a file: rows of an octal offset and up to sixteen bytes, each
# three octal digits from 000 to 377, every row's offset the count of
# bytes before it, then one final line holding only the offset that
# equals the file's size. Anything else, such as the "*" with which od
# folds repeated rows, gives nil.
def od_bytes(text)
  rows = text.lines.map(&:split)
  final = rows.pop
  return nil unless final&.size == 1

  bytes = []
  rows.each do |offset, *octets|
    return nil unless offset&.match?(/\A[0-7]+\z/) &&
                      Integer(offset, 8) == bytes.size &&
                      octets.size.between?(1, 16) &&
                      octets.all? { |octet| octet.match?(/\A[0-3][0-7]{2}\z/) }

    bytes.concat(octets.map { |octet| Integer(octet, 8) })
  end
  return nil unless final[0].match?(/\A[0-7]+\z/) &&
                    Integer(final[0], 8) == bytes.size

  bytes.pack("C*")
end

# The bytes of the guest file path, read with od -b, which prints each
# byte as three octal digits whatever the terminal does to a tab; nil
# when od fails or od_bytes refuses what it printed.
def guest_file_bytes(console, path, deadline)
  dumped = console.run_command("od -b #{path}", timeout: deadline.seconds_left)
  return nil unless dumped.status.zero?

  od_bytes(dumped.output)
end

# Install the network's files as setup step 9 does, all within
# NETWORK_INSTALL_LIMIT_S, and check the outcome: /etc/hostname.le0 is
# the only host-name file, and each file holds the generator's bytes,
# mode 0644 and owned by root. The removal and the chmod are judged by
# that outcome.
def install_network_files(console, files)
  deadline = StepDeadline.start("installing the network's files",
                                NETWORK_INSTALL_LIMIT_S)
  console.run_command("rm -f /etc/hostname.*", timeout: deadline.seconds_left)
  NETWORK_FILES.each do |name, path|
    type_file(console, path, files.fetch(name), deadline: deadline,
                                                tabs: true)
  end
  console.run_command("chmod 644 #{NETWORK_FILES.values.join(' ')}",
                      timeout: deadline.seconds_left)

  listed = console.run_command("ls /etc/hostname.*",
                               timeout: deadline.seconds_left)
  check("/etc/hostname.le0 is the only file ls /etc/hostname.* lists",
        listed.status.zero? && listed.output == "/etc/hostname.le0\n",
        "status #{listed.status}")
  NETWORK_FILES.each do |name, path|
    check("#{path} holds the generator's #{name} file",
          guest_file_bytes(console, path, deadline) == files.fetch(name).b)
    long = console.run_command("ls -l #{path}",
                               timeout: deadline.seconds_left)
    check("#{path} is mode 0644, owned by root",
          long.output.match?(/\A-rw-r--r-- +1 root /),
          Cm2fe.shown(long.output))
  end
end

# The Ethernet address the kernel printed at boot in transcript, or nil.
def ethernet_address(transcript)
  transcript[ETHERNET_ADDRESS_LINE, 1]
end

# One single-user run of the session at session_path, named name, with
# the extra launcher arguments and the block's console steps, recorded
# into a file of scratch; and its checks: a clean end whose result
# reads network network_line, the kernel's Ethernet address, and the
# recording's replay. Returns the Ethernet address the kernel printed,
# or nil.
def network_run(scratch, session_path, name, extra, network_line,
                &console_steps)
  recording = File.join(scratch, "#{name}.rec")
  transcript = +"".b
  checking_run("the #{name} run", transcript) do
    launcher = single_user_run(scratch, session_path,
                               name: name, config_path: NETWORK_CONFIG,
                               extra: [*extra, "-o", recording],
                               transcript: transcript,
                               halt_limit_s: NETWORK_HALT_LIMIT_S,
                               &console_steps)
    check("the #{name} run ends cleanly and its result reads network " \
          "#{network_line}",
          clean_exit?(launcher) && launcher.result["network"] == network_line,
          [launcher.result, launcher.stderr])
    check("the #{name} run's kernel prints le0's Ethernet address",
          ethernet_address(transcript))
  end
  passed, diagnostic = replays(scratch, recording, NETWORK_REPLAY_LIMIT_S)
  check("the #{name} run's recording replays", passed, diagnostic)
  ethernet_address(transcript)
end

# Import CM2_COLDBOOT_DISK into a session of scratch and give it the
# network's files in the setup run, without -N, followed by the block's
# further console steps, if any. Returns the NetworkSession, or nil,
# after a failed check, when the session could not be made or the run
# failed.
def prepare_network_session(scratch, files)
  session = File.join(scratch, "imported")
  return nil unless import_session(scratch, session,
                                   ENV.fetch("CM2_COLDBOOT_DISK"))

  failures_before = $failures
  address = network_run(scratch, session, "setup", [], "none") do |console|
    install_network_files(console, files)
    yield console if block_given?
  end
  return nil unless $failures == failures_before

  NetworkSession.new(path: session, ethernet_address: address)
end

# Check that a run's kernel printed the Ethernet address of the setup
# run, which ran without -N.
def check_ethernet_address(prepared, name, printed)
  check("the #{name} run's kernel prints the Ethernet address the setup " \
        "run's printed without -N, #{prepared.ethernet_address}",
        printed == prepared.ethernet_address, printed.inspect)
end

# A TCP listener on a free port of 127.0.0.1 that stands in for an X
# server: it accepts every connection and counts it, and to the first,
# delay_s seconds of host time after accepting it, sends line, ends its
# side and waits a bounded time for the client to end its own, so that
# no unread byte makes the close reset the connection. Every later
# connection is closed at once. close stops it; accepted is the count
# once it has stopped.
class LineListener
  # How long the listener waits for the client to end the connection
  # after its own end, in seconds of host time.
  CLIENT_END_LIMIT_S = 10

  attr_reader :accepted

  def initialize(line, delay_s)
    @line = line
    @delay_s = delay_s
    @accepted = 0
    @server = TCPServer.new("127.0.0.1", 0)
    @thread = Thread.new { serve }
  end

  def port
    @server.addr[1]
  end

  # Stop accepting, and wait for the first connection's answer to end.
  def close
    @server.close
    @thread.join
  end

  private

  def serve
    loop do
      client = @server.accept
      @accepted += 1
      if @accepted == 1
        answer(client)
      else
        client.close
      end
    end
  rescue IOError, SystemCallError
    nil
  end

  def answer(client)
    sleep @delay_s
    client.write("#{@line}\r\n")
    client.close_write
    drain_until_end(client)
  rescue SystemCallError, IOError
    nil
  ensure
    client.close
  end

  def drain_until_end(client)
    deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) +
               CLIENT_END_LIMIT_S
    loop do
      remaining = deadline - Process.clock_gettime(Process::CLOCK_MONOTONIC)
      return if remaining <= 0
      next unless IO.select([client], nil, nil, remaining)

      return if client.read_nonblock(4096, exception: false).nil?
    end
  end
end

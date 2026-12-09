#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Scenario "network" end to end: with cm2-launcher run -N, a program in
# the guest opens a TCP connection to a listener on the host's loopback
# interface through the guest's le0 and QEMU's user-mode network; without
# -N it cannot, and the guest stays responsive. network-support.rb gives the
# session and its setup run, and the inputs the scenario needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#         ruby tests/frontend-tools/test-launcher-network.rb
#
# The setup run, without -N, gives the session the network's files and
# then runs the scenario's leg without the network: le0, brought up at
# 10.0.2.15 with the command README.md gives for a running guest, sends
# ARP requests that get no answer. The harness keeps a listener open on
# a free port Q with a line of random text: "telnet host Q < /dev/null"
# fails, printing "telnet: connect:" and a reason, the listener accepts
# no connection, and telnet returns to the shell within 120 s of host
# time (a labelled choice, and a duration the test is about, so not
# scaled), where echo prints a fresh token, so the shell answers. Its
# input is /dev/null because SunOS's telnet, once its connection has
# failed, reads commands at its own telnet> prompt until end of file
# (historical/qemu/runs/network-1). The result file reads "network
# none".
#
# The run with -N, single-user:
#
# - rc.boot has brought le0 up at 10.0.2.15 from the session's files, and
#   the kernel printed the Ethernet address it printed in the setup run;
# - the harness listens on a free TCP port P of 127.0.0.1, and 10 s of
#   host time after its one client connects sends it a fresh line: the
#   guest waits idle for data while its clock runs, which under
#   instruction counting with sleep=off can run the guest's TCP timers
#   out in little host time, so the delay covers the common case of a
#   slow answer. SunOS's "telnet host P" prints that line;
# - the run ends cleanly and its result file reads "network user".
#
# Both runs are recorded, and both recordings replay; no file of the
# disk's chain changes. The scenario's third leg, a paired snapshot that
# a run without -N took, restored with cm2-launcher restore -N, needs paired
# snapshots, which the launcher does not have; the test says so and
# leaves it out.
#
# Without a guest, the test checks the reader of od -b's dumps with
# which the setup run reads the installed files back: it decodes what od
# prints and refuses malformed dumps.

require_relative "network-support"

TEST_NAME = "test-launcher-network"

# The leg without the network has three stages, each with a bound of its
# own, so a slow stage takes no time from the next: bringing le0 up and
# showing it share LEG_PREPARE_LIMIT_S, scaled; the failing telnet gets
# TELNET_FAILURE_LIMIT_S, the scenario's labelled choice and a duration
# the check observes, so not scaled; the echo afterwards gets
# LEG_ECHO_LIMIT_S, scaled. The answer comes
# ANSWER_DELAY_S after the connection, a pause the guest must outlast,
# not scaled either; the telnet that waits for it gets COMMAND_LIMIT_S,
# scaled, beyond it.
LEG_PREPARE_LIMIT_S = 6
LEG_ECHO_LIMIT_S = 6
TELNET_FAILURE_LIMIT_S = 120
ANSWER_DELAY_S = 10

# The whole test, two boots, two halts and two replays included, took
# 38 s and 43 s (two runs, primary host, load averages 91 and 48 to
# 119). At the default scale the bounds keep the test, failures
# included, within make check's hour per job (CHECK_JOB_TIMEOUT): the
# cm2-emu config run (30 s) and the import (300 s); the setup run's
# console (240 s), boot (420 s), mount (120 s), installation
# (NETWORK_INSTALL_LIMIT_S, 240 s), leg preparation (60 s), failing
# telnet (120 s), echo (60 s), halt (NETWORK_HALT_LIMIT_S, 150 s), the
# launcher's end (120 s), the 10 s that kill_everything waits and the
# replay (NETWORK_REPLAY_LIMIT_S, 180 s); and the run with -N's console,
# boot, mount, ifconfig (120 s), answered telnet (130 s), halt, end,
# kill and replay come to 3,540 s, which leaves time to hash the disk's
# chain twice, about a second each.

# What ifconfig prints of le0 up at the guest's address with network 10's
# mask: the flags with UP, then the address, the mask in hex and the
# broadcast address.
LE0_UP_FLAGS = /^le0: flags=\h+<UP[,>]/
LE0_ADDRESS = /^\s+inet 10\.0\.2\.15 netmask ffffff00 /

# What SunOS's telnet prints when its connect fails, followed by the
# reason, such as "Connection timed out" when no ARP reply comes
# (historical/qemu/runs/network-1).
TELNET_CONNECT_FAILED = /^telnet: connect: /

# README.md's command that brings le0 up in a running guest.
LE0_UP_COMMAND = "ifconfig le0 10.0.2.15 netmask 255.255.255.0 up"

# A line no earlier output of the run can hold.
def fresh_line
  "cm2-network-#{SecureRandom.hex(16)}"
end

# Check that le0 is up at the guest's address, from ifconfig's output.
def check_le0_up(console, run_name, timeout)
  shown = console.run_command("ifconfig le0", timeout: timeout)
  check("#{run_name}: ifconfig shows le0 up at 10.0.2.15 with network 10's " \
        "mask",
        shown.status.zero? && shown.output.match?(LE0_UP_FLAGS) &&
        shown.output.match?(LE0_ADDRESS), Cm2fe.shown(shown.output))
end

# The leg without the network, in the setup run: no connection, and a
# shell that still answers.
def fail_without_network(console)
  preparation = StepDeadline.start("bringing le0 up without the network",
                                   LEG_PREPARE_LIMIT_S)
  console.run_command(LE0_UP_COMMAND, timeout: preparation.seconds_left)
  check_le0_up(console, "the setup run", preparation.seconds_left)
  line = fresh_line
  listener = LineListener.new(line, ANSWER_DELAY_S)
  begin
    telnet = console.run_command("#{TELNET} host #{listener.port} < /dev/null",
                                 timeout: TELNET_FAILURE_LIMIT_S)
  ensure
    listener.close
  end
  check("telnet host Q < /dev/null fails to connect within " \
        "#{TELNET_FAILURE_LIMIT_S} s, and the listener accepts no " \
        "connection",
        telnet.output.match?(TELNET_CONNECT_FAILED) &&
        !telnet.output.include?(line) && listener.accepted.zero?,
        "connections accepted: #{listener.accepted}; telnet printed " \
        "#{Cm2fe.shown(telnet.output)}")
  token = SecureRandom.hex(8)
  echoed = console.run_command("echo #{token}",
                               timeout: time_bound(LEG_ECHO_LIMIT_S))
  check("the shell then answers: echo prints a fresh token",
        echoed.output == "#{token}\n", Cm2fe.shown(echoed.output))
end

# The run with -N: le0 up from the files, and the connection to the
# host's listener, answered after the delay.
def connect_through_network(console)
  check_le0_up(console, "the run with -N", time_bound(COMMAND_LIMIT_S))
  line = fresh_line
  listener = LineListener.new(line, ANSWER_DELAY_S)
  begin
    telnet = console.run_command(
      "#{TELNET} host #{listener.port}",
      timeout: ANSWER_DELAY_S + time_bound(COMMAND_LIMIT_S)
    )
  ensure
    listener.close
  end
  check("telnet host P prints the line the host's listener sent " \
        "#{ANSWER_DELAY_S} s after its one client connected",
        telnet.output.include?(line) && listener.accepted == 1,
        "connections accepted: #{listener.accepted}")
end

# od_bytes, which reads the installed files back, on what od -b prints
# and on malformed dumps that must not decode. It needs no guest.
def check_od_bytes
  cmfe = "0000000 143 155 146 145 012\n0000005\n"
  check("od_bytes decodes od -b's dump of a five-byte file",
        od_bytes(cmfe) == "cmfe\n", od_bytes(cmfe).inspect)
  seventeen = "0000000#{' 141' * 16}\n0000020 142\n0000021\n"
  check("od_bytes decodes a second row at offset 020",
        od_bytes(seventeen) == "#{'a' * 16}b", od_bytes(seventeen).inspect)
  check("od_bytes decodes the empty file", od_bytes("0000000\n") == "")
  {
    "a byte above 377" => "0000000 543 555 546 545 412\n0000005\n",
    "a byte of two digits" => "0000000 143 155 146 145 12\n0000005\n",
    "a first row not at offset 0" =>
      "7777777 143 155 146 145 012\n0000005\n",
    "a second row not at the bytes before it" =>
      "0000000 143 155\n0000003 146 145 012\n0000005\n",
    "no final offset" => "0000000 143 155 146 145 012\n",
    "a final offset not the size" =>
      "0000000 143 155 146 145 012\n0000006\n",
    "two final offsets" =>
      "0000000 143 155 146 145 012\n0000005\n0000005\n",
    "a row after the final offset" =>
      "0000000 143 155\n0000002\n0000002 146 145 012\n0000005\n",
    "od's folded rows" =>
      "0000000#{' 141' * 16}\n*\n0000040 141\n0000041\n",
    "a row of seventeen bytes" => "0000000#{' 141' * 17}\n0000021\n",
    "a blank line" => "0000000 143 155 146 145 012\n\n0000005\n",
    "no output" => ""
  }.each do |defect, dump|
    check("od_bytes refuses a dump with #{defect}", od_bytes(dump).nil?,
          Cm2fe.shown(dump))
  end
end

check_od_bytes
finish_unless_runnable(TEST_NAME, NETWORK_INPUTS)

Dir.mktmpdir("cm2-network", SCRATCH_PARENT) do |scratch|
  files = generated_guest_files(scratch, configured_machine(NETWORK_CONFIG))
          &.slice(*NETWORK_FILES.keys)
  chain = chain_files(ENV.fetch("CM2_COLDBOOT_DISK"))
  finish(TEST_NAME) if files.nil? || chain.nil?
  before = fingerprints(chain)

  prepared = prepare_network_session(scratch, files) do |console|
    fail_without_network(console)
  end
  finish(TEST_NAME) if prepared.nil?

  printed = network_run(scratch, prepared.path, "networked", ["-N"],
                        "user") do |console|
    connect_through_network(console)
  end
  check_ethernet_address(prepared, "networked", printed)

  check("no file of the disk's chain has changed",
        fingerprints(chain) == before, chain)
end

puts "skip: cm2-launcher restore is not built, so a paired snapshot taken " \
     "without -N is not restored with -N"
finish(TEST_NAME)

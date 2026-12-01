# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A fake qemu-system-sparc for the launcher's tests. The launcher runs it
# from a fake cm2-qemu installation, whose bin/qemu-system-sparc is a
# two-line script that sets $fake_installation and loads this file; QEMU's
# environment is empty but for LC_ALL and TMPDIR, so the script names its
# Ruby by absolute path.
#
# It reads its argument vector as vme-remote would (the window, the
# address modifiers and the quantum from -device vme-remote, felink's
# descriptor from the socket character device its chardev property names,
# the instruction time from -icount, the run directory from -pidfile),
# writes a report of what it inherited to RUN/fake-qemu.report (its
# arguments, environment, open descriptors and whether it leads its
# process group), opens the disk its sys-file node names for reading and
# writing, as QEMU does, exiting 1 if it cannot, then speaks felink on
# that descriptor, 3: HELLO, then yields one quantum apart, then BYE.
# Once its HELLO is accepted it creates RUN/fake-qemu.hello, so a test
# can tell that the guest has begun.
#
# The installation's share/cm2-qemu/fake-mode file chooses the behavior:
#
#   yields N            N yields, then BYE and exit 0
#   until-term          yields until SIGTERM, then BYE and exit 0
#   ignore-term         yields, ignoring SIGTERM, until killed
#   exit-before-hello   writes to standard error and exits 1

require "json"
require_relative "felink-frames"

F = FelinkFrames
BUS_TIMEOUT_NS = 204_800

def option_value(name)
  index = ARGV.index(name)
  index && ARGV[index + 1]
end

def vme_remote_properties
  device = ARGV.each_cons(2).find do |flag, value|
    flag == "-device" && value.start_with?("vme-remote,")
  end
  raise "fake qemu: no -device vme-remote" unless device

  device[1].split(",").drop(1).to_h { |pair| pair.split("=", 2) }
end

# felink's descriptor: the fd of the socket character device whose id
# vme-remote's chardev property names, which QEMU requires.
def felink_descriptor(properties)
  id = properties.fetch("chardev")
  chardev = ARGV.each_cons(2).find do |flag, value|
    flag == "-chardev" && value.start_with?("socket,") &&
      value.split(",").include?("id=#{id}")
  end
  raise "fake qemu: no socket character device #{id}" unless chardev

  options = chardev[1].split(",").drop(1).to_h { |pair| pair.split("=", 2) }
  Integer(options.fetch("fd"), 10)
end

def write_report(run_dir)
  descriptors = (0..63).select do |fd|
    IO.for_fd(fd, autoclose: false).fileno
    true
  rescue Errno::EBADF, ArgumentError
    false
  end
  report = { "argv" => ARGV, "env" => ENV.to_h, "descriptors" => descriptors,
             "group_leader" => Process.getpgrp == Process.pid,
             "pid" => Process.pid }
  File.write(File.join(run_dir, "fake-qemu.report"), JSON.generate(report))
end

mode_path = File.join($fake_installation, "share/cm2-qemu/fake-mode")
mode = File.read(mode_path).split
run_dir = File.dirname(option_value("-pidfile"))
write_report(run_dir)
File.write(option_value("-pidfile"), "#{Process.pid}\n")

if mode.first == "exit-before-hello"
  warn "fake qemu: cannot open the disk"
  exit 1
end

# The disk QEMU writes, opened as QEMU opens it at its start.
disk_node = ARGV.each_cons(2).find do |flag, value|
  flag == "-blockdev" && value.start_with?("driver=file,node-name=sys-file,")
end
if disk_node
  disk = disk_node[1][/filename=((?:[^,]|,,)*)/, 1].gsub(",,", ",")
  begin
    File.open(disk, File::RDWR).close
  rescue SystemCallError => e
    warn "fake qemu: cannot open the disk: #{e.message}"
    exit 1
  end
end

terminated = false
on_term = mode.first == "ignore-term" ? "IGNORE" : proc { terminated = true }
Signal.trap("TERM", on_term)

properties = vme_remote_properties
quantum = Integer(properties.fetch("quantum-ns"), 10)
shift = Integer(option_value("-icount")[/shift=(\d+)/, 1], 10)
felink = IO.for_fd(felink_descriptor(properties))
felink.sync = true
seq = 1
felink.write(F.hello(seq: seq, instruction_ns: 1 << shift,
                     am_mask: Integer(properties.fetch("am-mask"), 10),
                     base: Integer(properties.fetch("base"), 10),
                     size: Integer(properties.fetch("size"), 10),
                     bus_timeout_ns: BUS_TIMEOUT_NS, quantum_ns: quantum,
                     start_ns: 0,
                     version: "fake QEMU for the launcher's tests"))
reply = F.read(felink)
exit 1 if reply.nil? || F.hello_reply_status(reply.payload) != F::HELLO_ACCEPTED
File.write(File.join(run_dir, "fake-qemu.hello"), "")

last_reply = 0
disconnected = false
yields_left = mode.first == "yields" ? Integer(mode[1], 10) : nil
loop do
  break if terminated
  break if yields_left&.zero?

  # Detached, the guest runs on without frames; a fake that counts yields
  # counts the quanta that pass.
  if disconnected
    yields_left -= 1 if yields_left
    sleep 0.01
    next
  end
  seq += 1
  begin
    felink.write(F.yield_frame(seq: seq, stamp_ns: last_reply + quantum))
    frame = F.read(felink)
  rescue SystemCallError
    frame = nil
  end
  # A lost channel detaches: the guest runs on until QEMU is ended, as
  # vme-remote's does, unless this fake only counts yields.
  if frame.nil?
    break if yields_left

    disconnected = true
    next
  end

  fields = F.reply_fields(frame.payload)
  last_reply = fields[:completion_ns]
  disconnected = fields[:status] == F::REPLY_DISCONNECT
  yields_left -= 1 if yields_left
  sleep 0.005 if yields_left.nil?
end

seq += 1
begin
  felink.write(F.bye(seq: seq, final_ns: last_reply))
rescue SystemCallError
  nil
end
exit 0

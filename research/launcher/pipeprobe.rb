# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# pipeprobe.rb: what a Ruby process sees when it writes to a socket or a
# pipe whose reader has gone; how many bytes a socket pair, the control
# channel's kind, holds before a write would block, with the buffer sizes
# its ends report; and the SIGPIPE disposition a child Ruby spawns starts
# with, under Ruby's own SIGPIPE handling and after trapping SIGPIPE to
# IGNORE. Scratch measurement for docs/host-measurements.md section 10,
# for docs/design-frontend.md 5.9 (Limits), 6.8 (the control channel's
# EPIPE) and 13; outside the build and make check.
#
#   ruby research/launcher/pipeprobe.rb FDPROBE
#
# FDPROBE is research/launcher/fdprobe.c built as in that section. Prints
# one line per finding and each child's report.

require "socket"

fdprobe = ARGV.fetch(0) { abort "usage: ruby pipeprobe.rb FDPROBE" }

def try_write(label, writer)
  writer.write("x" * 65_536)
  writer.flush
  puts "#{label}: write succeeded"
rescue SystemCallError => e
  puts "#{label}: #{e.class}"
end

def spawn_probe(label, fdprobe)
  puts "#{label}:"
  $stdout.flush
  pid = Process.spawn({}, fdprobe, "report", label, close_others: true,
                      unsetenv_others: true)
  Process.wait(pid)
end

reader, writer = IO.pipe
reader.close
try_write("pipe, reader closed", writer)

mine, peer = UNIXSocket.pair
peer.close
try_write("socket pair, peer closed", mine)

# Nobody reads the other end, so the writes stop where the pair is full.
sender, receiver = UNIXSocket.pair
held = 0
begin
  loop { held += sender.write_nonblock("x" * 1024) }
rescue IO::WaitWritable
  nil
end
puts "socket pair, nobody reading: #{held} bytes written before a write " \
     "would block; SO_SNDBUF #{sender.getsockopt(:SOCKET, :SNDBUF).int}, " \
     "SO_RCVBUF #{receiver.getsockopt(:SOCKET, :RCVBUF).int}"

spawn_probe("a child, with Ruby's own SIGPIPE handling", fdprobe)
previous = Signal.trap("PIPE", "IGNORE")
puts "Signal.trap(\"PIPE\", \"IGNORE\") returned #{previous.inspect}"
spawn_probe("a child, with SIGPIPE ignored", fdprobe)

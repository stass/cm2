# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# spawnprobe.rb: what a child that Process.spawn starts inherits (its
# descriptors with close_others true and false, whether it leads a process
# group, its signal mask and dispositions, its environment) from a parent
# that holds handlers for SIGINT, SIGTERM, SIGHUP, SIGQUIT and SIGUSR1 and
# a descriptor without close-on-exec; the close-on-exec flag of
# UNIXSocket.pair's ends; flock on a fresh file; and what Ruby's openssl
# extension offers for the per-user key: the labelled HMAC-SHA-256 tags,
# OpenSSL.fixed_length_secure_compare and SecureRandom.random_bytes.
# Scratch measurement for docs/host-measurements.md section 10, for
# docs/design-frontend.md 6.8 (steps 9 to 11, the spawns) and 13, and for
# the tag vectors of docs/design-snapshot.md 11.2; outside the build and
# make check.
#
#   ruby research/launcher/spawnprobe.rb FDPROBE SCRATCH
#
# FDPROBE is research/launcher/fdprobe.c built as in that section; SCRATCH
# an empty directory for the lock file and the children's reports. Run it
# also under "fdprobe ignore-chld", as that section's Run block does, to
# see an ignored SIGCHLD that Ruby inherits pass to the children it
# spawns, and under "fdprobe block-term", to see whether a blocked SIGTERM
# that Ruby inherits stays blocked in Ruby and in those children. Prints
# one line per finding.

require "fcntl"
require "openssl"
require "securerandom"
require "socket"

fdprobe, scratch = ARGV
abort "usage: ruby spawnprobe.rb FDPROBE SCRATCH" unless fdprobe && scratch

def disposition(signal)
  previous = Signal.trap(signal, "SYSTEM_DEFAULT")
  Signal.trap(signal, previous)
  previous.inspect
end

def clock
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# The status of the child PID, once it has exited. Under an ignored
# SIGCHLD, which "fdprobe ignore-chld" gives Ruby, Process.waitpid2 fails
# with ECHILD and the child is reaped without its parent, so the probe
# waits instead until kill(2) fails with ESRCH: the child no longer
# exists, and its report is complete.
def child_status(pid)
  Process.waitpid2(pid)[1].inspect
rescue Errno::ECHILD
  start = clock
  begin
    loop do
      Process.kill(0, pid)
      abort "spawnprobe: child #{pid} still exists after 5 s" if
          clock - start > 5
      sleep 0.001
    end
  rescue Errno::ESRCH
    "Errno::ECHILD"
  end
end

puts "ruby #{RUBY_VERSION}; openssl gem #{OpenSSL::VERSION}; " \
     "library #{OpenSSL::OPENSSL_LIBRARY_VERSION}"
puts "ruby's own SIGPIPE: #{disposition('PIPE')}; " \
     "SIGCHLD: #{disposition('CHLD')}"

# A SIGTERM sent to this process reaches its handler only if some thread
# of Ruby leaves it unblocked; under "fdprobe block-term" every thread
# would start with it blocked.
received = false
Signal.trap("TERM") { received = true }
Process.kill("TERM", Process.pid)
start = clock
sleep 0.01 until received || clock - start > 1
puts "SIGTERM sent to itself reached its handler within 1 s: #{received}"

# Handlers as the launcher installs them; a child must not keep any.
%w[INT TERM HUP QUIT USR1].each { |name| Signal.trap(name) { nil } }

# A descriptor without close-on-exec, standing for one the launcher
# inherited from its own parent.
leaky = File.open(File.join(scratch, "leaky"), "w")
leaky.fcntl(Fcntl::F_SETFD, 0)

felink_cm2, felink_qemu = UNIXSocket.pair(:STREAM)
cloexec = [felink_cm2, felink_qemu].map do |socket|
  (socket.fcntl(Fcntl::F_GETFD) & Fcntl::FD_CLOEXEC) != 0
end
puts "UNIXSocket.pair close-on-exec, each end: #{cloexec.join(', ')}"
lock = File.open(File.join(scratch, "lock"), File::RDWR | File::CREAT, 0o600)
puts "flock exclusive, no wait: " \
     "#{lock.flock(File::LOCK_EX | File::LOCK_NB).inspect}"

[true, false].each do |close_others|
  out = File.join(scratch, "report-#{close_others}")
  pid = Process.spawn({ "LC_ALL" => "C", "TMPDIR" => "/nonexistent/run" },
                      fdprobe, "report", "close_others=#{close_others}",
                      unsetenv_others: true, pgroup: true,
                      close_others: close_others,
                      in: File::NULL, out: out, err: out,
                      3 => felink_qemu, 4 => lock)
  status = child_status(pid)
  puts File.read(out)
  puts "child status: #{status}"
end

# The labelled tags of design-snapshot.md 11.2: key bytes 0x00 to 0x1f,
# message "abc".
key = (0..31).to_a.pack("C*")
{ "cm2 snapshot" => "cm2 snapshot\0abc",
  "cm2 image manifest" => "cm2 image manifest\0abc",
  "none" => "abc" }.each do |label, message|
  puts "HMAC-SHA-256 #{label}: " \
       "#{OpenSSL::HMAC.hexdigest('SHA256', key, message)}"
end
a = OpenSSL::HMAC.digest("SHA256", key, "abc")
puts "fixed_length_secure_compare: " \
     "#{OpenSSL.respond_to?(:fixed_length_secure_compare)}, " \
     "equal #{OpenSSL.fixed_length_secure_compare(a, a.dup)}"
puts "SecureRandom.random_bytes(32): " \
     "#{SecureRandom.random_bytes(32).bytesize} bytes"

# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# launcherprobe.rb: whether a signal handler's work ends an IO.select wait
# early, with a SIGUSR1 handler that only appends to a queue, and with
# SIGUSR1 and SIGQUIT handlers that also write a byte to a pipe the
# select watches; the throughput of Ruby's two SHA-256 implementations,
# Digest::SHA256 and OpenSSL::Digest; and F_FULLFSYNC (51 in the macOS
# SDK's sys/fcntl.h) through IO#fcntl on a regular file. Scratch
# measurement for docs/host-measurements.md section 10, for
# docs/design-frontend.md 6.8 (The loop) and 12.2 (the SHA-256 rate), and
# for the flush of a file in 5.5 and 13; outside the build and make
# check.
#
#   ruby research/launcher/launcherprobe.rb SCRATCH
#
# SCRATCH is an empty directory for one temporary file. Prints one line
# per finding.

require "digest"
require "openssl"

scratch = ARGV.fetch(0) { abort "usage: ruby launcherprobe.rb SCRATCH" }

def clock
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# 1. A handler that only appends to a queue: does IO.select return when
# the handler has run, or only at its timeout?
queue = []
Signal.trap("USR1") { queue << :usr1 }
reader, _writer = IO.pipe
Thread.new do
  sleep 0.2
  Process.kill("USR1", Process.pid)
end
start = clock
ready = IO.select([reader], nil, nil, 2.0)
printf("select with a queue-only handler: returned after %.3f s, " \
       "ready=%p, queue=%p\n", clock - start, ready, queue)

# 2. A handler that also writes a byte to a self-pipe, for SIGUSR1 and
# for SIGQUIT, each with a pipe of its own.
%w[USR1 QUIT].each do |name|
  queue.clear
  wake_r, wake_w = IO.pipe
  Signal.trap(name) do
    queue << name.downcase.to_sym
    begin
      wake_w.write_nonblock(".")
    rescue IO::WaitWritable, Errno::EINTR
      nil
    end
  end
  Thread.new do
    sleep 0.2
    Process.kill(name, Process.pid)
  end
  start = clock
  ready = IO.select([reader, wake_r], nil, nil, 2.0)
  printf("select with a self-pipe SIG%s handler: returned after %.3f s, " \
         "ready=%s, queue=%p\n", name, clock - start,
         ready ? ready[0].map { |io| io == wake_r ? "wake" : "other" } : "none",
         queue)
end

# 3. SHA-256 throughput over 256 MiB in 1 MiB blocks, held in memory.
block = Random.new(1).bytes(1 << 20)
{ "Digest::SHA256" => -> { Digest::SHA256.new },
  "OpenSSL::Digest SHA256" => -> { OpenSSL::Digest.new("SHA256") } }
  .each do |name, make|
  digest = make.call
  start = clock
  256.times { digest.update(block) }
  digest.hexdigest
  elapsed = clock - start
  printf("%s: 256 MiB in %.3f s, %.0f MiB/s\n", name, elapsed, 256 / elapsed)
end

# 4. F_FULLFSYNC (51 in the macOS SDK's sys/fcntl.h) through IO#fcntl.
path = File.join(scratch, "fullsync")
File.open(path, File::WRONLY | File::CREAT | File::EXCL, 0o600) do |file|
  file.write("x")
  file.flush
  printf("IO#fcntl(51) on a regular file: %p\n", file.fcntl(51))
end
File.unlink(path)

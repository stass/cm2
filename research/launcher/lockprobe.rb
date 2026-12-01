# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# lockprobe.rb: whether a session lock outlives the launcher that took it
# while a child the launcher spawned holds the lock's descriptor, and is
# freed when that child exits. A forked launcher opens a lock file, takes
# an exclusive flock without waiting, spawns a child that holds the lock
# as descriptor 4 (Process.spawn with close_others: true and an exact
# map, as for QEMU), and sleeps. The probe tries the lock from a fresh
# open of its own while both live, after it has SIGKILLed and reaped the
# launcher, and after it has SIGKILLed the child and seen it gone. As a
# control, the same with a child spawned without the lock's descriptor.
# File#flock with LOCK_NB answers false where flock(2) would block and 0
# where it takes the lock. Scratch measurement for docs/host-measurements.md
# section 10, for docs/design-frontend.md 5.5 and 6.8 (The session lock)
# and 13; outside the build and make check.
#
#   ruby research/launcher/lockprobe.rb FDPROBE SCRATCH
#
# FDPROBE is research/launcher/fdprobe.c built as in that section; its
# hold mode is the child. SCRATCH is an empty directory for the lock
# files. Prints each step's result and each child's report. The launcher
# and the child sleep at most 60 s, so a probe that fails midway leaves
# nothing behind for long.

fdprobe, scratch = ARGV
abort "usage: ruby lockprobe.rb FDPROBE SCRATCH" unless fdprobe && scratch

def clock
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# The probe's own attempt, through an open file of its own, so that it
# shares no open file with the launcher or the child. A lock it takes is
# released when the block closes the file.
def try_lock(path)
  File.open(path, File::RDWR) do |file|
    file.flock(File::LOCK_EX | File::LOCK_NB).inspect
  end
end

# The launcher, in a forked process: it takes the lock as the launcher
# takes a session's, spawns the child as the launcher spawns QEMU, writes
# what it did to REPORT, which is also the child's output, and sleeps
# until the probe kills it.
def launcher(fdprobe, path, label, holds, report)
  lock = File.open(path, File::RDWR | File::CREAT, 0o600)
  taken = lock.flock(File::LOCK_EX | File::LOCK_NB)
  options = { unsetenv_others: true, pgroup: true, close_others: true,
              in: File::NULL, out: report, err: report }
  options[4] = lock if holds
  child = Process.spawn({ "LC_ALL" => "C" }, fdprobe, "hold", label,
                        options)
  report.puts("launcher: flock #{taken.inspect}; child #{child}")
  report.flush
  sleep 60
end

# Reads the launcher's line and the child's report, which arrive in
# either order, up to the report's last line.
def read_report(reader, label)
  lines = []
  until lines.any? { |line| line.start_with?("launcher: ") } &&
        lines.any? { |line| line.start_with?("[#{label}] environment:") }
    abort "lockprobe: no report within 5 s" unless
        IO.select([reader], nil, nil, 5)
    line = reader.gets or abort "lockprobe: the report ended early"
    lines << line.chomp
  end
  lines
end

# Waits until PID, a child of the dead launcher, no longer exists, which
# kill(2) shows by failing with ESRCH, and returns how long that took. A
# process closes its descriptors as it exits, before it can be reaped, so
# by then it holds no lock.
def wait_gone(pid)
  start = clock
  loop do
    Process.kill(0, pid)
    abort "lockprobe: process #{pid} still exists after 5 s" if
        clock - start > 5
    sleep 0.001
  end
rescue Errno::ESRCH
  clock - start
end

puts "ruby #{RUBY_VERSION}"
[[true, "holder", "a child that holds the lock as descriptor 4"],
 [false, "control", "a child spawned without the lock's descriptor"]]
  .each do |holds, label, title|
  path = File.join(scratch, "lock-#{label}")
  puts "#{title}:"
  reader, writer = IO.pipe
  launcher_pid = fork do
    reader.close
    launcher(fdprobe, path, label, holds, writer)
  end
  writer.close
  lines = read_report(reader, label)
  lines.each { |line| puts "  #{line}" }
  child_pid = Integer(lines.grep(/\Alauncher: /).first[/child (\d+)/, 1])

  puts "  launcher and child alive: the probe's flock #{try_lock(path)}"
  Process.kill("KILL", launcher_pid)
  _, status = Process.waitpid2(launcher_pid)
  puts "  launcher killed and reaped (#{status.inspect}), child alive: " \
       "the probe's flock #{try_lock(path)}"
  Process.kill("KILL", child_pid)
  gone = wait_gone(child_pid)
  printf("  child killed, gone after %.3f s: the probe's flock %s\n", gone,
         try_lock(path))
  reader.close
end

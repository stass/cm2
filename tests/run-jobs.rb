#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Runs the jobs of make check side by side, as check-run calls it:
#
#     ruby tests/run-jobs.rb JOBS TIMEOUT OUTPUT-DIR < JOB-LIST
#
# It exists because make cannot do this itself readably: make -j
# interleaves the output of its jobs line by line, and the make that
# macOS ships, 3.81, has no --output-sync to keep each job's together.
#
# Each line of JOB-LIST is one job: its name, a tab, and a shell command.
# The bytes need not be UTF-8. The last line is "end of jobs", which the
# list's producer writes once it has written every job; a list without
# it is refused, so a producer that failed part way cannot pass a
# shortened list off as the whole.
#
# Up to JOBS commands run at once, started in the order of the list, each
# in a process group of its own. Each job's standard output and standard
# error go to its own file in OUTPUT-DIR, and its standard input is
# /dev/null, so no two jobs share a stream. A job still running TIMEOUT
# seconds after its start is stopped and fails as timed out.
#
# The outputs are printed whole and in the order of the list, each as soon
# as it and every job before it have finished, so the output reads as a
# serial run's would and lines of different jobs never mix. A job that
# fails is named after its output. Once every job has finished, the
# failed ones are listed again.
#
# Exit status: 0 when every job succeeded, 1 when one failed, 2 for
# misuse (a bad JOBS or TIMEOUT, a missing OUTPUT-DIR, an empty or
# unfinished list, a line without a command). Interrupted (SIGINT,
# SIGTERM, SIGHUP), or unable to start a job, the runner names the jobs
# still running, stops them, and ends by the signal or the error.
#
# Stopping a job is bounded: SIGTERM to its process group, up to
# STOP_GRACE_S seconds for it to end, then SIGKILL to the group. The
# runner signals only the groups of jobs it started, by the process IDs
# it recorded, and only while they are unreaped, since a reaped ID is
# free for the system to reuse. So a job's child that made a group of
# its own, or that ignored SIGTERM and outlived the job's shell, is that
# job's to end.
#
# The jobs must not depend on each other or write the same files; the
# Makefile's comment above check-run states the rule make check's jobs
# keep.

END_LINE = "end of jobs".b
STOP_GRACE_S = 5
POLL_S = 0.05

# pid is the job's process ID, also its process group's, once started;
# deadline is the monotonic time it must end by. status is its
# Process::Status once it has finished, nil before; timed_out says the
# runner stopped it at its deadline.
Job = Struct.new(:name, :command, :output_path, :pid, :deadline, :status,
                 :timed_out)

def misuse(message)
  warn "run-jobs: #{message}"
  exit 2
end

def usage
  misuse "usage: ruby #{$PROGRAM_NAME} jobs timeout output-dir < job-list"
end

def positive_integer(text)
  usage unless text.match?(/\A[1-9][0-9]*\z/)
  Integer(text, 10)
end

def monotonic_now = Process.clock_gettime(Process::CLOCK_MONOTONIC)

# The job list, each job's output file numbered by its place in the list.
# Lines are taken as bytes, so a name or command in any encoding passes
# through to the shell unchanged.
def read_jobs(output_dir)
  jobs = []
  ended = false
  $stdin.binmode
  $stdin.each_line(chomp: true) do |line|
    next if line.empty?
    misuse "a line after #{END_LINE}: #{line.inspect}" if ended
    if line == END_LINE
      ended = true
      next
    end

    name, command = line.split("\t".b, 2)
    if command.nil? || command.empty?
      misuse "no command in job line: #{line.inspect}"
    end
    output_path = File.join(output_dir, format("%04d.out", jobs.length))
    jobs << Job.new(name, command, output_path)
  end
  misuse "the job list does not end with #{END_LINE}" unless ended
  misuse "no jobs in the job list" if jobs.empty?
  jobs
end

def start(job, timeout_s)
  job.pid = Process.spawn("/bin/sh", "-c", job.command, pgroup: true,
                          in: File::NULL,
                          %i[out err] => [job.output_path, "w"])
  job.deadline = monotonic_now + timeout_s
end

# Reap job if it has ended (flags 0 waits for it); whether it had.
def reap(job, flags)
  pid, status = Process.wait2(job.pid, flags)
  return false if pid.nil?

  job.status = status
  true
end

def signal_groups(jobs, signal)
  jobs.each do |job|
    Process.kill(signal, -job.pid)
  rescue Errno::ESRCH
    nil
  end
end

# Stop jobs and reap them: SIGTERM to each one's group, then up to
# STOP_GRACE_S for them to end, then SIGKILL to the group of each still
# running.
def stop(jobs)
  signal_groups(jobs, "TERM")
  left = jobs.dup
  give_up = monotonic_now + STOP_GRACE_S
  until left.empty? || monotonic_now > give_up
    ended = left.select { |job| reap(job, Process::WNOHANG) }
    left -= ended
    sleep POLL_S unless left.empty?
  end
  signal_groups(left, "KILL")
  left.each { |job| reap(job, 0) }
end

def describe(job, timeout_s)
  if job.timed_out
    "timed out after #{timeout_s} s"
  elsif job.status.signaled?
    "killed by signal #{job.status.termsig}"
  else
    "exit status #{job.status.exitstatus}"
  end
end

def failed?(job) = job.timed_out || !job.status.success?

def report(job, timeout_s)
  $stdout.write(File.binread(job.output_path))
  puts "run-jobs: #{job.name} FAILED (#{describe(job, timeout_s)})" \
    if failed?(job)
  $stdout.flush
end

# Run the jobs, job_limit at a time, printing each output in list order.
#
# running holds the jobs started and not yet reaped. Jobs start in list
# order while fewer than job_limit run. Every POLL_S the runner reaps the
# jobs that ended and stops those past their deadline; next_report is the
# first job whose output has not been printed, which waits for that job
# to finish even when later ones finished before it.
def run_all(jobs, job_limit, timeout_s)
  running = []
  next_start = 0
  next_report = 0
  while next_report < jobs.length
    while running.length < job_limit && next_start < jobs.length
      start(jobs[next_start], timeout_s)
      running << jobs[next_start]
      next_start += 1
    end

    ended = running.select { |job| reap(job, Process::WNOHANG) }
    late = (running - ended).select { |job| monotonic_now > job.deadline }
    late.each { |job| job.timed_out = true }
    stop(late)
    running -= ended + late

    while next_report < jobs.length && jobs[next_report].status
      report(jobs[next_report], timeout_s)
      next_report += 1
    end
    sleep POLL_S if ended.empty? && late.empty?
  end
rescue SignalException, StandardError => e
  # Jobs already reaped are not signalled again (see the header).
  unreaped = running.reject(&:status)
  $stdout.flush
  reason = e.is_a?(SignalException) ? "interrupted" : e.message
  warn "run-jobs: #{reason}; stopped: #{unreaped.map(&:name).join(', ')}"
  stop(unreaped)
  raise
end

usage unless ARGV.length == 3
job_limit = positive_integer(ARGV[0])
timeout_s = positive_integer(ARGV[1])
output_dir = ARGV[2]
misuse "no directory #{output_dir}" unless File.directory?(output_dir)
jobs = read_jobs(output_dir)

run_all(jobs, job_limit, timeout_s)

failed = jobs.select { |job| failed?(job) }
unless failed.empty?
  puts "run-jobs: #{failed.length} of #{jobs.length} jobs FAILED: " \
       "#{failed.map(&:name).join(', ')}"
  exit 1
end

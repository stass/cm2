# SPDX-License-Identifier: BSD-2-Clause
#
# The bounded runner and check list shared by test-lfasl.rb and
# test-ucdecode.rb, which load this file with require_relative. Each test
# runs its tool on crafted untrusted input, so every run is bounded: a run
# that loops, floods its output or grows without limit is killed, and its
# check fails instead of taking the host down.

require "rbconfig"
require_relative "../tests/time-bounds"

TIMEOUT = 30                    # seconds a run may take, before time_bound
MAX_OUTPUT = 1 << 20            # bytes a run may write to each stream
MAX_RSS_KB = 1 << 20            # resident memory a run may reach (1 GB)
POLL = 0.1                      # seconds between checks while waiting

# How one bounded run ended: its exit status (nil when it did not exit),
# its output, and why it did not exit (nil when it exited by itself):
# "killed: " and the bound it passed, or the signal that ended it.
Run = Data.define(:status, :stdout, :stderr, :stop_reason) do
  # How the run ended, for a check's detail.
  def ending
    stop_reason || "status #{status}"
  end
end

# Why a child whose wait returned status did not exit by itself, or nil
# when it did.
def signal_reason(status)
  "ended by signal #{status.termsig}" if status.signaled?
end

def monotonic_now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# The resident memory of process pid in KB, as ps reports it; 0 when ps
# cannot tell.
def resident_kb(pid)
  IO.popen(["ps", "-o", "rss=", "-p", pid.to_s], err: File::NULL, &:read).to_i
end

# Move what io holds now into buffer, stopping once buffer passes
# MAX_OUTPUT, so a fast writer cannot keep this loop going; the bound check
# then stops the run. Returns false at end of file.
def drain(io, buffer)
  buffer << io.read_nonblock(65_536) while buffer.bytesize <= MAX_OUTPUT
  true
rescue IO::WaitReadable
  true
rescue EOFError
  false
end

# The reason to stop a run for its time (timeout seconds) or output, or
# nil.
def over_bound(started, out, err, timeout)
  if monotonic_now - started > timeout then "no exit in #{timeout} s"
  elsif [out, err].any? { |b| b.bytesize > MAX_OUTPUT }
    "more than #{MAX_OUTPUT} bytes of output"
  end
end

# The reason to stop a run for its memory, or nil.
def over_memory(pid)
  "more than #{MAX_RSS_KB} KB resident" if resident_kb(pid) > MAX_RSS_KB
end

# Kill and reap child pid, which may have exited already.
def stop(pid)
  Process.kill("KILL", pid)
  Process.wait(pid)
rescue Errno::ESRCH, Errno::ECHILD
  nil
end

# Run the Ruby script tool with args under this Ruby. It is killed after
# time_bound(timeout) seconds (TIMEOUT unless a check of the tool's work
# gives less), when either stream passes MAX_OUTPUT bytes, or when its
# resident memory passes MAX_RSS_KB; macOS does not enforce RLIMIT_AS, so
# memory is polled with ps, at most once per POLL. The run ends when the
# child has exited and both pipes are at end of file. The child's exit is
# polled, not waited for, so a child that closes its pipes early stays
# bounded. Whatever ends this method, including an interrupt of the test
# itself, a child still running is killed and reaped, so no runaway
# outlives the test.
def run_bounded(tool, args, timeout: TIMEOUT)
  limit = time_bound(timeout)
  out_r, out_w = IO.pipe
  err_r, err_w = IO.pipe
  pid = Process.spawn(RbConfig.ruby, tool, *args, out: out_w, err: err_w,
                      in: File::NULL)
  out_w.close
  err_w.close
  out = "".b
  err = "".b
  open = [out_r, err_r]
  started = monotonic_now
  next_memory_check = started
  status = nil
  killed = nil
  until (status && open.empty?) || killed
    if open.empty?
      sleep POLL
    else
      ready, = IO.select(open, nil, nil, POLL)
      (ready || []).each do |io|
        open.delete(io) unless drain(io, io == out_r ? out : err)
      end
    end
    status ||= Process.wait2(pid, Process::WNOHANG)&.last
    killed = over_bound(started, out, err, limit)
    if !killed && status.nil? && monotonic_now >= next_memory_check
      killed = over_memory(pid)
      next_memory_check = monotonic_now + POLL
    end
  end
  stop_reason = killed ? "killed: #{killed}" : signal_reason(status)
  Run.new(stop_reason ? nil : status.exitstatus, out, err, stop_reason)
ensure
  stop(pid) if pid && status.nil?
  [out_r, err_r].each { |io| io&.close }
end

# The checks, each printed as it runs, and the count of failures.
class Checks
  attr_reader :failures

  def initialize
    @failures = 0
  end

  # Record one check; detail says what went wrong when ok is false.
  def check(what, ok, detail)
    @failures += 1 unless ok
    puts "#{ok ? 'ok  ' : 'FAIL'} #{what}#{ok ? '' : ": #{detail}"}"
  end

  # Print the summary line; return the test's exit status.
  def finish
    puts @failures.zero? ? "all checks passed" : "#{@failures} checks failed"
    @failures.zero? ? 0 : 1
  end
end

# What is wrong with how run ended, as a list of problems (empty when it
# ended as expected). status is the expected exit status. error is nil when
# the run must write nothing to standard error, else a pattern its one-line
# diagnostic, prefixed "PREFIX: ", must match. output is nil or a pattern
# standard output must match. Both streams must hold only printable ASCII
# lines, so no terminal control from the input reaches the terminal.
def run_problems(run, prefix, status:, error:, output:)
  return [run.ending] if run.stop_reason

  list = []
  list << "status #{run.status}, want #{status}" if run.status != status
  if error
    one_line = run.stderr.count("\n") == 1 && run.stderr.end_with?("\n") &&
               run.stderr.start_with?("#{prefix}: ")
    list << "stderr #{run.stderr[0, 200].inspect}" unless
      one_line && run.stderr.match?(error)
  elsif !run.stderr.empty?
    list << "unexpected stderr #{run.stderr[0, 200].inspect}"
  end
  list << "stdout #{run.stdout[0, 200].inspect}" if
    output && !run.stdout.match?(output)
  [[run.stdout, "stdout"], [run.stderr, "stderr"]].each do |text, name|
    list << "non-printable byte in #{name}" if text.match?(/[^\x20-\x7e\n]/n)
  end
  list
end

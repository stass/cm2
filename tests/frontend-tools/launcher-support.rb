# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What the launcher's run tests share: a fake cm2-qemu installation, the
# fake cm2-emu, and a way to run the launcher against them with bounded
# waits; and, for the tests with the real QEMU, a bounded reader of its
# console and a bounded runner of short-lived programs.
#
# The fakes are small Ruby programs (fake-cm2-emu.rb, fake-qemu.rb,
# fake-qemu-img.rb) that speak felink and the control channel from a
# script. The launcher runs through launcher-under-test.rb, which adds the
# fake installation's firmware to the table of known firmware and can make
# chosen steps fail, then loads tools/frontend/cm2-launcher itself.
#
# Every process a test starts is bounded: a run that outlasts its limit is
# killed by its process ID, and so are the fakes it left, by the IDs the
# run directory records. Each limit and wait below is given in seconds on
# an idle host and scaled with time_bound where it is waited for.

require_relative "support"
require "digest"
require "fileutils"
require "json"
require "rbconfig"
require "socket"
require "tmpdir"

FAKE_EMU = File.expand_path("fake-cm2-emu.rb", __dir__)
LAUNCHER_UNDER_TEST = File.expand_path("launcher-under-test.rb", __dir__)
SHIPPED_CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")

# The fake installation's firmware, which launcher-under-test.rb adds to
# the table of known firmware as one that lacks the VME node.
FAKE_FIRMWARE = "fake firmware for the launcher's tests\n"
FAKE_FIRMWARE_SHA256 = Digest::SHA256.hexdigest(FAKE_FIRMWARE)

EPOCH_S = 802_008_000
ALLOWANCE_S = 86_400
RUN_LIMIT_S = 60

# Where the run tests make their scratch directories: a short path, since
# the console and monitor sockets' paths must fit the platform's limit of
# about 100 bytes, which a run directory under macOS's TMPDIR can pass.
SCRATCH_PARENT = "/tmp"

# A script that sets $fake_installation and loads one of the fakes, with
# Ruby named by absolute path, since QEMU's environment has no PATH.
def write_fake_program(path, installation, fake)
  File.write(path, <<~SCRIPT)
    #!#{RbConfig.ruby}
    $fake_installation = #{installation.inspect}
    load #{File.expand_path(fake, __dir__).inspect}
  SCRIPT
  File.chmod(0o755, path)
end

# A cm2-qemu installation in dir whose programs are the fakes, with the
# fake QEMU's mode and, optionally, the fake qemu-img's.
def make_installation(dir, qemu_mode: "yields 3", img_mode: nil,
                      firmware: FAKE_FIRMWARE)
  FileUtils.mkdir_p(File.join(dir, "bin"))
  FileUtils.mkdir_p(File.join(dir, "share/cm2-qemu"))
  write_fake_program(File.join(dir, "bin/qemu-system-sparc"), dir,
                     "fake-qemu.rb")
  write_fake_program(File.join(dir, "bin/qemu-img"), dir, "fake-qemu-img.rb")
  File.write(File.join(dir, "share/cm2-qemu/openbios-sparc32"), firmware)
  File.write(File.join(dir, "share/cm2-qemu/REVISION"), "fake\n")
  File.write(File.join(dir, "share/cm2-qemu/fake-mode"), "#{qemu_mode}\n")
  if img_mode
    File.write(File.join(dir, "share/cm2-qemu/fake-img-mode"), "#{img_mode}\n")
  end
  dir
end

# A launcher configuration: the shipped file with replacements, each a
# key and its new line (nil to drop the line).
def write_config(path, replacements = {})
  lines = File.readlines(SHIPPED_CONFIG).map do |line|
    key = line.split.first
    next line unless replacements.key?(key)

    replacements[key] && "#{replacements[key]}\n"
  end
  File.write(path, lines.compact.join)
  path
end

# A private, empty run directory for -w.
def make_run_dir(parent, name = "run")
  path = File.join(parent, name)
  Dir.mkdir(path, 0o700)
  File.chmod(0o700, path)
  path
end

# A launcher that outlived its wait's limit and was killed.
class LauncherTimeout < RuntimeError
end

# One launcher process and what it leaves.
class LauncherProcess
  attr_reader :pid, :status, :stderr_path, :run_dir

  def initialize(pid, stderr_path, run_dir)
    @pid = pid
    @stderr_path = stderr_path
    @run_dir = run_dir
    @status = nil
  end

  def stderr
    File.exist?(@stderr_path) ? File.read(@stderr_path) : ""
  end

  def signal(name)
    Process.kill(name, @pid) if @status.nil?
  end

  # Whether the launcher still runs, by a wait that does not block; a
  # launcher found to have exited is reaped and its status kept.
  def alive?
    return false if @status

    _, @status = Process.waitpid2(@pid, Process::WNOHANG)
    @status.nil?
  end

  # Wait for the launcher to exit, at most time_bound(limit) seconds; past
  # that it is killed, with the fakes the run directory names, and the
  # wait raises LauncherTimeout.
  def wait(limit = RUN_LIMIT_S)
    return @status if @status

    bound = time_bound(limit)
    deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) + bound
    loop do
      _, @status = Process.waitpid2(@pid, Process::WNOHANG)
      return @status if @status

      if Process.clock_gettime(Process::CLOCK_MONOTONIC) > deadline
        kill_everything
        raise LauncherTimeout,
              "the launcher did not exit within #{bound} s; stderr: #{stderr}"
      end
      sleep 0.02
    end
  end

  # SIGKILL to the launcher, unless it has been reaped, and to the
  # children its run directory names; then reap the launcher, keeping its
  # status, so that no later call signals its reaped process ID, and
  # wait, at most time_bound(1) s, until those children, which its
  # death leaves to init, have gone too, so that a killed QEMU no longer
  # holds a session's lock when the test goes on.
  def kill_everything
    children = recorded_pids
    [*(@status ? [] : [@pid]), *children].each do |pid|
      Process.kill("KILL", pid)
    rescue Errno::ESRCH, Errno::EPERM
      nil
    end
    begin
      _, @status = Process.waitpid2(@pid) if @status.nil?
    rescue Errno::ECHILD
      nil
    end
    wait_until(1) { children.none? { |pid| signalable?(pid) } }
  end

  # Whether a process with this ID exists and this user may signal it.
  private def signalable?(pid)
    Process.kill(0, pid)
    true
  rescue Errno::ESRCH, Errno::EPERM
    false
  end

  def recorded_pids
    return [] unless @run_dir

    %w[machine.pid qemu.pid].filter_map do |name|
      pid_in(File.join(@run_dir, name))
    end
  end

  # The result file as a hash from key to value, or nil without one.
  def result
    path = File.join(@run_dir, "result")
    return nil unless File.exist?(path)

    lines = File.read(path).split("\n")
    values = lines.drop(1).to_h { |line| line.split(" ", 2) }
    values.merge("version" => lines.first)
  end

  def qemu_report
    path = File.join(@run_dir, "fake-qemu.report")
    File.exist?(path) ? JSON.parse(File.read(path)) : nil
  end
end

# Start the launcher with arguments, stdin on /dev/null and its standard
# error in a file of scratch; env adds to the environment (CM2_EMU names
# the fake by default). The launcher is launcher-under-test.rb, or the
# script program names, such as the real tools/frontend/cm2-launcher.
def start_launcher(scratch, arguments, env: {}, run_dir: nil,
                   program: LAUNCHER_UNDER_TEST)
  stamp_ns = Process.clock_gettime(Process::CLOCK_MONOTONIC, :nanosecond)
  stderr_path = File.join(scratch, "launcher-#{stamp_ns}.err")
  full_env = { "CM2_EMU" => FAKE_EMU, "CM2_QEMU" => nil }.merge(env)
  pid = Process.spawn(full_env, [RbConfig.ruby, RbConfig.ruby], program,
                      *arguments, in: File::NULL, out: File::NULL,
                      err: stderr_path)
  LauncherProcess.new(pid, stderr_path, run_dir)
end

def run_launcher(scratch, arguments, env: {}, run_dir: nil, limit: RUN_LIMIT_S)
  launcher = start_launcher(scratch, arguments, env: env, run_dir: run_dir)
  launcher.wait(limit)
  launcher
end

# Whether a process that is not this one's child exists, by signal 0.
def process_exists?(pid)
  Process.kill(0, pid)
  true
rescue Errno::ESRCH
  false
end

# Poll until the block is true, at most time_bound(limit) seconds.
def wait_until(limit = 20)
  deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) +
             time_bound(limit)
  until yield
    return false if Process.clock_gettime(Process::CLOCK_MONOTONIC) > deadline

    sleep 0.02
  end
  true
end

# The process ID a file holds, or nil, also while the file is still
# being written.
def pid_in(path)
  File.exist?(path) ? Integer(File.read(path).strip, 10) : nil
rescue ArgumentError
  nil
end

# Wait until the file at path holds a process ID, at most
# time_bound(limit) seconds; returns the ID, or nil when none came.
def wait_for_pid(path, limit = 20)
  pid = nil
  wait_until(limit) { pid = pid_in(path) }
  pid
end

# Read from socket until pattern appears in what it has sent since the
# call, at end of file, or after time_bound(limit) seconds, whichever
# comes first. Returns everything read.
def read_until(socket, pattern, limit)
  text = +""
  deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) +
             time_bound(limit)
  until text.match?(pattern)
    remaining = deadline - Process.clock_gettime(Process::CLOCK_MONOTONIC)
    break if remaining <= 0

    ready, = IO.select([socket], nil, nil, [remaining, 0.5].min)
    next unless ready

    chunk = socket.read_nonblock(4096, exception: false)
    break if chunk.nil?

    text << chunk.b unless chunk == :wait_readable
  end
  text
end

# Connect to the console socket of a run without -i, whose QEMU waits for
# that client before it starts the VM. The socket file appears when QEMU
# binds it, a moment before QEMU listens, so a refused connection is
# tried again. Returns the socket, or nil when QEMU did not listen within
# time_bound(limit) seconds.
def connect_console(run_dir, limit)
  path = File.join(run_dir, "console.sock")
  console = nil
  wait_until(limit) do
    console = UNIXSocket.new(path)
  rescue Errno::ENOENT, Errno::ECONNREFUSED
    nil
  end
  console
end

# Quit QEMU through its monitor, which makes it send BYE.
def quit_qemu(run_dir)
  monitor = UNIXSocket.new(File.join(run_dir, "monitor.sock"))
  read_until(monitor, /\(qemu\) /, 3)
  monitor.write("quit\n")
  monitor.close
end

# Whether the launcher exited 0 and its result reads a clean exit: QEMU's
# BYE ended the run, the clock ended clean, and QEMU and the machine both
# exited 0 (design-frontend.md section 5.5).
def clean_exit?(launcher)
  result = launcher.result
  launcher.status&.success? && result &&
    result.values_at("end", "clock-end", "qemu-status", "machine-status") ==
      ["exit", "clean", "exit 0", "exit 0"]
end

# Run program with args and standard input closed, at most
# time_bound(limit) seconds; past that it is killed by its process ID.
# Its standard output and standard error go to the files out and err
# name. Returns whether it exited 0.
def run_tool(program, args, limit = 60, out: File::NULL, err: File::NULL)
  pid = Process.spawn([program, program], *args, in: :close,
                                                 out: out, err: err)
  deadline = Process.clock_gettime(Process::CLOCK_MONOTONIC) +
             time_bound(limit)
  loop do
    _, status = Process.waitpid2(pid, Process::WNOHANG)
    return status.success? if status

    if Process.clock_gettime(Process::CLOCK_MONOTONIC) > deadline
      Process.kill("KILL", pid)
      Process.waitpid(pid)
      return false
    end
    sleep 0.05
  end
end

# The session file's text, or "" when there is none, so that a check on
# it fails rather than the test.
def session_file(dir)
  path = File.join(dir, "session")
  File.exist?(path) ? File.read(path) : ""
end

def session_clock(dir)
  clock = session_file(dir)[/^clock (\d+)$/, 1]
  clock && Integer(clock, 10)
end

def session_state(dir)
  session_file(dir)[/^state (\w+)$/, 1]
end

def emu_log(path)
  File.exist?(path) ? File.readlines(path).map { |line| JSON.parse(line) } : []
end

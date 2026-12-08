# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-mkimage end to end: it installs SunOS 4.1.4 from the CD that
# CM2_SUNOS_CD names, the Internet Archive dump (research survey section
# 10), with the real launcher, the build's cm2-emu and the patched QEMU
# of the installation CM2_QEMU names, then boots the installed disk
# single-user and checks uname. The test checks that the tool exits 0
# and leaves the output directory with the session's disk, each step's
# logs and a clean result, and nothing else beside it. It is skipped
# when CM2_QEMU or CM2_SUNOS_CD is unset. It takes several minutes.
#
# The installed disk and the guest's console are historical material.
# The output lies in a private temporary directory under /tmp, which
# the test removes at its end; when a check fails, the test prints the
# tail of the last console transcript, escaped, as e2e-support.rb says.

require_relative "e2e-support"

TEST_NAME = "test-mkimage-install"
MKIMAGE = File.join(TOOLS_DIR, "cm2-mkimage")
CD = ENV.fetch("CM2_SUNOS_CD", "")
CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")

# The tool bounds its own steps, 40 minutes in all; this is the guard
# above that, after which the tool gets SIGTERM, which stops its
# launcher, and then SIGKILL.
MKIMAGE_LIMIT_S = 50 * 60
TERM_LIMIT_S = 60

{ "CM2_QEMU" => QEMU_DIR, "CM2_SUNOS_CD" => CD }.each do |variable, value|
  next unless value.empty?

  puts "skip: #{variable} is unset, so #{TEST_NAME} does not install SunOS"
  finish(TEST_NAME)
end
unless File.executable?(EMU)
  check("cm2-emu is built at #{EMU}", false)
  finish(TEST_NAME)
end

# Wait for the tool to exit within MKIMAGE_LIMIT_S; past that, end it.
def wait_for_mkimage(mkimage)
  return mkimage.status if wait_until_exit(mkimage, MKIMAGE_LIMIT_S)

  check("cm2-mkimage exits within #{MKIMAGE_LIMIT_S} s", false)
  mkimage.signal("TERM")
  mkimage.kill_everything unless wait_until_exit(mkimage, TERM_LIMIT_S)
  mkimage.status
end

# Whether the process exits within limit_s seconds, not scaled: the
# tool's own bounds are not.
def wait_until_exit(process, limit_s)
  ends_at = Process.clock_gettime(Process::CLOCK_MONOTONIC) + limit_s
  until Process.clock_gettime(Process::CLOCK_MONOTONIC) > ends_at
    return true unless process.alive?

    sleep 1
  end
  false
end

# The text of the last console transcript the build wrote, in dir, for
# a failed check's report.
def last_transcript(dir)
  return "" unless dir

  %w[check install].each do |step|
    path = File.join(dir, "#{step}.console.log")
    return File.binread(path) if File.exist?(path)
  end
  ""
end

# A run directory's result file as a hash from key to value, or nil
# without one.
def run_result(run_dir)
  path = File.join(run_dir, "result")
  return nil unless File.file?(path)

  File.read(path).split("\n").drop(1).to_h { |line| line.split(" ", 2) }
end

scratch = Dir.mktmpdir("mkimage-", SCRATCH_PARENT)
begin
  output = File.join(scratch, "image")
  started = Process.clock_gettime(Process::CLOCK_MONOTONIC)
  mkimage = start_launcher(scratch, ["-q", QEMU_DIR, "-c", CONFIG,
                                     "-o", output, "-s", CD],
                           env: { "CM2_EMU" => EMU, "CM2_QEMU" => nil },
                           program: MKIMAGE)
  status = wait_for_mkimage(mkimage)
  elapsed_s = Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
  puts "cm2-mkimage ran for #{elapsed_s.round} s"

  left = Dir.children(scratch).reject { |name| name.start_with?("launcher-") }
  failed = left.find { |name| name.start_with?("image.failed.") }
  transcript = last_transcript(failed ? File.join(scratch, failed) : output)
  checking_run("cm2-mkimage", transcript) do
    check("cm2-mkimage exits 0", status&.success?, mkimage.stderr)
    check("only the output is left beside it", left == ["image"],
          left.inspect)
    expected = %w[install.console.log install.launcher.log run-install/result
                  check.console.log check.launcher.log run-check/result
                  session/disk.qcow2]
    missing = expected.reject { |path| File.file?(File.join(output, path)) }
    check("the output holds the session's disk and each step's logs",
          missing.empty?, "missing: #{missing.join(', ')}")
    %w[install check].each do |step|
      result = run_result(File.join(output, "run-#{step}"))
      check("step #{step}'s run ended cleanly",
            result&.values_at("end", "clock-end", "qemu-status",
                              "machine-status") ==
              ["exit", "clean", "exit 0", "exit 0"],
            result.inspect)
    end
  end
ensure
  FileUtils.rm_rf(scratch)
end

finish(TEST_NAME)

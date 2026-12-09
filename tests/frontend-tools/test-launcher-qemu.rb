#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# An end-to-end smoke test of cm2-launcher run with the real QEMU of a
# cm2-qemu installation, named by CM2_QEMU; skipped, with a message, when
# CM2_QEMU is unset. The machine is the cm2-emu that CM2_EMU names, or
# else the fake of fake-cm2-emu.rb, which answers felink's HELLO and
# yields as the real machine would. The installation's vme-remote must speak
# the protocol as cm2-qemu docs/interop/vme-remote.rst gives it and take its
# character device through its chardev property (cm2-qemu commit 7,
# design-frontend.md section 15); an earlier one refuses the launcher's vector
# or fails at HELLO.
#
# The run is "cm2-launcher run -f -B 64" on a fresh session: QEMU starts
# from the launcher's vector with a blank disk, waits for the console's
# client, boots the firmware with the launcher's NVRAM script and stops at its
# prompt. The test connects to the console, waits for the prompt, checks
# that the NVRAM script made the "vme" node, and quits through QEMU's
# monitor, so QEMU sends BYE and the run ends "exit" with a clean clock.
# It needs no proprietary input: a blank disk and QEMU's own firmware.
#
# Then cm2-launcher session-import copies a three-level qcow2 chain that the
# installation's qemu-img builds, and the copy's contents are compared
# with what the chain holds.
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#         ruby tests/frontend-tools/test-launcher-qemu.rb

require_relative "launcher-support"

QEMU_DIR = ENV.fetch("CM2_QEMU", "")
if QEMU_DIR.empty?
  puts "skip: CM2_QEMU is unset, so cm2-launcher run is not tried with " \
       "the real QEMU"
  finish("test-launcher-qemu")
end

PROMPT_LIMIT_S = 120

Dir.mktmpdir("cm2-lq", SCRATCH_PARENT) do |scratch|
  run_dir = make_run_dir(scratch)
  session = File.join(scratch, "sess")
  emu = ENV.fetch("CM2_EMU", "")
  env = { "CM2_EMU" => emu.empty? ? FAKE_EMU : emu, "CM2_QEMU" => QEMU_DIR }
  launcher = start_launcher(scratch, ["run", "-f", "-B", "64", "-S", session,
                                      "-c", SHIPPED_CONFIG, "-w", run_dir],
                            env: env, run_dir: run_dir,
                            program: File.join(TOOLS_DIR, "cm2-launcher"))
  begin
    console = connect_console(run_dir, 30)
    console_path = File.join(run_dir, "console.sock")
    check("QEMU listens on the console socket the launcher printed",
          console && launcher.stderr.include?(console_path), launcher.stderr)
    if console
      transcript = read_until(console, /^0 > /, PROMPT_LIMIT_S)
      check("the firmware reaches its prompt", transcript.match?(/^0 > /),
            transcript[-2000..])
      console.write("\" /iommu/vme\" find-device pwd\r")
      transcript = read_until(console, %r{/iommu@f,e0000000/vme}, 30)
      check("the NVRAM script made the vme node",
            transcript.include?("/iommu@f,e0000000/vme"), transcript[-2000..])
      quit_qemu(run_dir)
    end
    launcher.wait(PROMPT_LIMIT_S)
  ensure
    launcher.kill_everything if launcher.status.nil?
  end

  check("the run ends exit with a clean clock, both programs exiting 0",
        clean_exit?(launcher), [launcher.result, launcher.stderr])
  check("the session's clock ends after the epoch, in state clean",
        session_state(session) == "clean" &&
        session_clock(session).to_i > EPOCH_S,
        session_file(session))
end

# cm2-launcher session-import with the installation's real qemu-img, on a
# chain of three levels, each holding only its own 64 KiB pattern, which
# "qemu-img bench -w --pattern" writes into it: "A" at 0 in the base,
# "B" at 64 KiB in the middle, "C" at 128 KiB in the top. The middle
# names the base by a relative name, the top the middle by an absolute
# one. The base and the middle are qcow2 version 2 ("-o compat=0.10"),
# the older form an existing overlay can have, the top version 3. The
# session's disk must hold all three patterns, which no level holds
# alone.
Dir.mktmpdir("cm2-lqi", SCRATCH_PARENT) do |scratch|
  scratch = File.realpath(scratch)
  qemu_img = File.join(QEMU_DIR, "bin", "qemu-img")
  Dir.mkdir(File.join(scratch, "a"))
  Dir.mkdir(File.join(scratch, "b"))
  base = File.join(scratch, "b/base.qcow2")
  mid = File.join(scratch, "a/mid.qcow2")
  top = File.join(scratch, "top.qcow2")
  version_2 = ["-o", "compat=0.10"]
  levels = [[base, version_2, 0, 0x41],
            [mid, [*version_2, "-b", "../b/base.qcow2", "-F", "qcow2"], 1,
             0x42],
            [top, ["-b", mid, "-F", "qcow2"], 2, 0x43]]
  built = levels.all? do |path, options, index, pattern|
    size = index.zero? ? ["4M"] : []
    run_tool(qemu_img, ["create", "-q", "-f", "qcow2", *options, path,
                        *size]) &&
      run_tool(qemu_img, ["bench", "-w", "-c", "1", "-o",
                          (index * 65_536).to_s, "-s", "65536", "-S",
                          "65536", "--pattern=#{pattern}", "-f", "qcow2",
                          path])
  end
  versions = [base, mid, top].map do |path|
    File.binread(path, 8).byteslice(4, 4).unpack1("N")
  end
  check("qemu-img builds the three-level chain, versions 2, 2 and 3",
        built && versions == [2, 2, 3], versions)
  expected = ("A" * 65_536 + "B" * 65_536 + "C" * 65_536)
             .ljust(4 << 20, "\0").b
  fingerprints = lambda do
    [top, mid, base].map do |path|
      [Digest::SHA256.file(path).hexdigest, File.stat(path).mtime]
    end
  end
  before = fingerprints.call
  session = File.join(scratch, "imported")
  import = run_launcher(scratch, ["session-import", "-q", QEMU_DIR,
                                  "-S", session, top,
                                  (EPOCH_S + 86_400).to_s],
                        env: { "CM2_QEMU" => nil })
  check("session-import copies the chain with the real qemu-img, " \
        "printing every file of it",
        import.status.exitstatus.zero? &&
        import.stderr.include?("reads #{top}") &&
        import.stderr.include?("backed by #{mid}") &&
        import.stderr.include?("backed by #{base}"), import.stderr)
  copied = File.join(scratch, "copied.raw")
  read_back = run_tool(qemu_img, ["convert", "-q", "-f", "qcow2", "-O", "raw",
                                  File.join(session, "disk.qcow2"), copied])
  check("the session's disk holds every level's data",
        read_back && File.binread(copied) == expected)
  check("the import leaves every file of the chain as it was",
        fingerprints.call == before)
end

finish("test-launcher-qemu")

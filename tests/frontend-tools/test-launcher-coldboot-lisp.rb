#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Scenario "coldboot-lisp" end to end: TMC's own Lisp cold boot, from the
# user's *Lisp band "starlisp", on the first machine, the shipped
# cm2-8k.conf, and a router send after it. The band loads its own control
# store and cold boots the machine itself, without coldboot-paris; its
# CM-BOOT resets the sequencer without waiting for ROUTER-INIT-CODE, so
# the routine finishes only when the front end's host code between the
# routine's FIFO write and the reset outlasts it. At 16 ns per front-end
# instruction the reset cuts the routine short, the routers' tables in
# processor memory stay half written, and the first send never returns;
# at 64 ns, the front-end machine's instruction time, the routine ends
# with thousands of ticks to spare (research survey section 63, findings
# 4 and 6, runs B and N6). The scenario therefore pins the front end's
# rate against TMC's Lisp cold boot.
#
# The run: "cm2 session-import" copies the disk CM2_COLDBOOT_DISK names
# into a session, cm2-xchg packs the band CM2_STARLISP_BAND names onto an
# exchange disk, and "cm2 run -1 -x DISK -o RECORDING" boots the session
# single-user with cm2-8k.conf. At the root shell the run checks and
# mounts the file systems, installs the configuration.lisp that the
# launcher's guest configuration generator makes for the configuration,
# unpacks the band from the exchange disk with SunOS's tar and starts it.
# At the band's prompt it types (*lisp), (cm:attach) and (*cold-boot),
# then, with no second call of ROUTER-INIT-CODE, reverses the processor
# address through *pset :no-collisions into a pvar r and reads r back.
# Then it quits the band and halts the guest. The checks:
#
# - (cm:attach) attaches the 8,192 processors, and (*cold-boot) cold
#   boots them and reports the machine's grid of 128 by 64;
# - the send returns, and r holds 8191, 8190, 8091 and 0 at processors 0,
#   1, 100 and 8,191, with a *sum of 33550336, the sum of 0 to 8,191;
# - no processor's r differs from 8,191 minus its address;
# - the run ends cleanly: the result file reads "end exit", a clean clock
#   and both programs exiting 0, and the launcher exits 0;
# - the recording's header holds the instruction time of the front-end
#   machine cm2-8k.conf names, as HELLO reported it, and the recording
#   replays;
# - no file of the disk's chain has changed.
#
# The expected results are those of runs W8 and N6 of research survey
# section 63 (historical/qemu/runs/starlisp-4, out-w8/ and out-n6/): W8
# at 16 ns, which called ROUTER-INIT-CODE a second time after the cold
# boot, and N6 at 64 ns, which did not. A failed check prints the
# console's tail once, escaped, as e2e-support.rb says; no check prints
# what the guest printed.
#
# The test needs CM2_QEMU (e2e-support.rb), CM2_COLDBOOT_DISK, the
# research installation coldboot-support.rb describes, and
# CM2_STARLISP_BAND, the user's copy of TMC's "starlisp" band for the
# sun4, as historical/archive/bands-sun4/unpacked/starlisp holds it, and
# skips itself, with a message, unless all three are set. A band whose
# SHA-256 is not that copy's fails the test, since another band's results
# are not the ones the checks pin. Neither input is written: the session
# and the exchange disk are copies in the test's scratch directory.
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_STARLISP_BAND=.../bands-sun4/unpacked/starlisp \
#         ruby tests/frontend-tools/test-launcher-coldboot-lisp.rb

require_relative "coldboot-support"
require "cm2fe/files"

TEST_NAME = "test-launcher-coldboot-lisp"
LISP_CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")
XCHG_TOOL = File.join(TOOLS_DIR, "cm2-xchg")

# The inputs the scenario needs: each variable, and what is not done
# without it.
LISP_INPUTS = {
  "CM2_QEMU" => "no front end runs",
  "CM2_COLDBOOT_DISK" => "no disk with the CM software is booted",
  "CM2_STARLISP_BAND" => "no *Lisp band is at hand"
}.freeze

# The SHA-256 of the "starlisp" band whose results the checks pin
# (research survey section 63, its inputs).
STARLISP_BAND_SHA256 =
  "2a3a807b1d3a8545f40c06812ad06639f67b7b574b11d31e2be09ab44f9e30a0"

# The largest band the test reads: 64 MiB, comfortably above that band's
# 43,835,392 bytes, so a wrong file far larger is refused unread.
BAND_MAX_BYTES = 64 << 20

# Where the band goes in the guest, the directory of the survey's runs,
# and the shell command that unpacks it there from the exchange disk,
# SCSI target 1, whose raw partition a is /dev/rsd1a. The band is packed
# with mode 0644, as cm2-xchg packs a file that is not executable on the
# host, so the command makes it executable. HOME and USER, which the
# single-user shell leaves unset, are set as the survey's runs set them
# for the band (historical/qemu/runs/starlisp-4, scripts/cmd-8k-n6).
BAND_DIR = "/home/lisp"
BAND_FILE = "starlisp"
UNPACK_BAND = "mkdir -p #{BAND_DIR} && cd #{BAND_DIR} && tar xmf /dev/rsd1a " \
              "&& chmod 755 #{BAND_FILE} && HOME=/ && USER=root && " \
              "export HOME USER"
START_BAND = "./#{BAND_FILE}"

# The band's top-level prompt: one or more ">", each led by any number of
# "-", then a space, at the start of a line. Lucid's debugger levels add
# a "-" or a ">", so an error's prompt matches too and the form's output
# check is what fails.
LISP_PROMPT = /(?:\A|\n)(?:-*>)+ \z/

# The steps at the band's prompt, each a form and the output it must
# print, nil where only its return to the prompt is checked. The outputs
# are runs W8's and N6's (historical/qemu/runs/starlisp-4, out-w8/ and
# out-n6/ console.log): (cm:attach) loads the CM configuration file and
# returns the attached processors, (*cold-boot) returns them and the
# machine's grid, the reversal returns r at processors 0, 1, 100 and
# 8,191 and its *sum, and the last form counts the processors whose r
# differs from 8,191 minus their address.
LispStep = Data.define(:name, :form, :output)

REVERSAL = "(progn (*pset :no-collisions (self-address!!) r " \
           "(-!! (!! 8191) (self-address!!))) (list (pref r 0) (pref r 1) " \
           "(pref r 100) (pref r 8191) (*sum r)))"
MISCOUNT = "(*sum (if!! (=!! r (-!! (!! 8191) (self-address!!))) (!! 0) " \
           "(!! 1)))"

LISP_STEPS = [
  LispStep.new(name: "*Lisp's package", form: "(*lisp)", output: nil),
  LispStep.new(name: "the attachment of 8,192 processors",
               form: "(cm:attach)",
               output: ";;; Loading source file " \
                       "\"#{CM_CONFIGURATION_FILE}\"\n8192"),
  LispStep.new(name: "the Lisp cold boot of 8,192 processors in a grid of " \
                     "128 by 64",
               form: "(*cold-boot)", output: "8192\n(128 64)"),
  LispStep.new(name: "the pvar r", form: "(*defvar r (!! 0))", output: "R"),
  LispStep.new(name: "the reversal through *pset :no-collisions, giving " \
                     "8191, 8190, 8091 and 0 at processors 0, 1, 100 and " \
                     "8,191 and a *sum of 33550336",
               form: REVERSAL, output: "(8191 8190 8091 0 33550336)"),
  LispStep.new(name: "no processor whose r differs from 8,191 minus its " \
                     "address",
               form: MISCOUNT, output: "0")
].freeze

QUIT_BAND = "(lcl:quit)"

# Host-time bounds, in seconds, of the scenario's own steps, for an idle
# host and scaled by time_bound like coldboot-support.rb's. In run N6,
# at a load average near 10 on the primary host, unpacking the band took
# 4 s, the band started and attached within a second, its cold boot took
# 32 s and every later form returned within a second
# (historical/qemu/runs/starlisp-4, out-n6/steps.log). The band's whole
# session, from its start to its quit, shares LISP_SESSION_LIMIT_S; at
# 16 ns the send never returns, and the session's deadline ends the run.
#
# At the default scale, with coldboot-support.rb's and e2e-support.rb's
# bounds, they keep the test, failures included, within make check's
# hour per job: cm2-emu config and the packing (TOOL_LIMIT_S each, 30 s),
# the import (300 s), the console (240 s), the boot (420 s), the mount,
# the configuration file and the unpacking (COMMAND_LIMIT_S each,
# 120 s), the band's session (900 s), the halt (480 s), the launcher's
# end (120 s), the 10 s that kill_everything waits, and the replay
# (480 s) come to 3,370 s, which leaves time to hash the disk's chain
# twice and the band once.
LISP_SESSION_LIMIT_S = 90

# A Lisp form's output: what the band printed between the echo of the
# form and its next prompt, without the line feed that ends the echo.
def lisp_output(found)
  found.before.delete_prefix("\n")
end

# Type each step's form at the band's prompt and check its output, then
# quit the band and wait for the shell, all within deadline. A form
# whose prompt does not come raises the console's Timeout, which ends the
# run.
def run_lisp_steps(console, deadline)
  LISP_STEPS.each do |step|
    console.type_line(step.form, timeout: deadline.seconds_left)
    found = console.expect(LISP_PROMPT, timeout: deadline.seconds_left)
    next if step.output.nil?

    check("the band prints #{step.name}", lisp_output(found) == step.output,
          "expected #{step.output.inspect}")
  end
  console.type_line(QUIT_BAND, timeout: deadline.seconds_left)
  console.expect(SHELL_PROMPT, timeout: deadline.seconds_left)
end

# At the single-user shell, with the file systems mounted: describe the
# machine to the guest, unpack the band and start it, then run the
# scenario's steps at its prompt.
def lisp_from_shell(console, configuration_lisp)
  type_file(console, CM_CONFIGURATION_FILE, configuration_lisp)
  unpacked = console.run_command(UNPACK_BAND,
                                 timeout: time_bound(COMMAND_LIMIT_S))
  check("SunOS's tar unpacks the band from the exchange disk",
        unpacked.status.zero?, "status #{unpacked.status}")
  return unless unpacked.status.zero?

  deadline = StepDeadline.start("the band's session", LISP_SESSION_LIMIT_S)
  console.type_line(START_BAND, timeout: deadline.seconds_left)
  console.expect(LISP_PROMPT, timeout: deadline.seconds_left)
  run_lisp_steps(console, deadline)
end

# Copy the band to path once it is the expected one: a regular file of
# at most BAND_MAX_BYTES, opened through the launcher's input funnel, so
# a FIFO or a device is refused at once, and hashed before a byte is
# copied. The copy reads the descriptor that was hashed. Returns whether
# the band was copied, after a failed check when it was not.
def copy_expected_band(band, path)
  Cm2fe::Files.open_input(band, max_bytes: BAND_MAX_BYTES) do |file, _stat|
    digest, _head = Cm2fe::Files.sha256_open(file, band,
                                             max_bytes: BAND_MAX_BYTES,
                                             interrupt: -> {})
    check("the band is the starlisp band the checks were measured with",
          digest == STARLISP_BAND_SHA256,
          "SHA-256 #{digest}, expected #{STARLISP_BAND_SHA256}")
    return false unless digest == STARLISP_BAND_SHA256

    file.rewind
    IO.copy_stream(file, path, BAND_MAX_BYTES)
    true
  end
rescue Cm2fe::Files::Refused => e
  check("the band is the starlisp band the checks were measured with",
        false, e.message)
  false
end

# The exchange disk holding the band, packed into scratch by cm2-xchg;
# nil, after a failed check, when the band is not the expected one or
# cm2-xchg fails. The band is copied into scratch as BAND_FILE first,
# whatever the input file is called, since cm2-xchg packs a file under
# its own name and UNPACK_BAND and START_BAND expect that one.
def pack_band(scratch, band)
  copy_dir = File.join(scratch, "band")
  copy = File.join(copy_dir, BAND_FILE)
  FileUtils.mkdir_p(copy_dir)
  return nil unless copy_expected_band(band, copy)

  disk = File.join(scratch, "band.img")
  err = File.join(scratch, "pack.err")
  packed = run_tool(XCHG_TOOL, ["pack", "-o", disk, copy], TOOL_LIMIT_S,
                    err: err)
  check("cm2-xchg packs the band onto an exchange disk", packed,
        File.exist?(err) ? File.read(err) : "")
  packed ? disk : nil
end

# The run's end: a clean exit from the import's mark, and the session's
# clock.
def check_lisp_run_end(session, launcher)
  result = launcher.result
  check("the run starts its clock at the import's mark and ends exit " \
        "with a clean clock, both programs exiting 0",
        result&.fetch("clock-base", nil) == IMPORT_CLOCK_S.to_s &&
        clean_exit?(launcher), [result, launcher.stderr])
  mark = clean_end_mark(IMPORT_CLOCK_S, result)
  check("the session's clock ends at the import's mark plus BYE's clock " \
        "and one second",
        mark && session_state(session) == "clean" &&
        session_clock(session) == mark, [result, session_file(session)])
end

finish_unless_runnable(TEST_NAME, LISP_INPUTS)
disk = ENV.fetch("CM2_COLDBOOT_DISK")
machine = configured_machine(LISP_CONFIG)

Dir.mktmpdir("cm2-coldboot-lisp", SCRATCH_PARENT) do |scratch|
  configuration_lisp = generated_guest_files(scratch, machine)
                       &.fetch("configuration.lisp")
  band_disk = pack_band(scratch, ENV.fetch("CM2_STARLISP_BAND"))
  chain = chain_files(disk)
  finish(TEST_NAME) if [configuration_lisp, band_disk, chain].any?(&:nil?)
  before = fingerprints(chain)

  session = File.join(scratch, "imported")
  finish(TEST_NAME) unless import_session(scratch, session, disk)

  recording = File.join(scratch, "coldboot-lisp.rec")
  transcript = +"".b
  checking_run("the Lisp cold boot's run", transcript) do
    launcher = single_user_run(scratch, session,
                               name: "coldboot-lisp",
                               config_path: LISP_CONFIG,
                               extra: ["-x", band_disk, "-o", recording],
                               transcript: transcript) do |console|
      lisp_from_shell(console, configuration_lisp)
    end
    check_lisp_run_end(session, launcher)
  end

  check_recorded_instruction_ns("the Lisp cold boot", recording, LISP_CONFIG)
  passed, diagnostic = replays(scratch, recording, REPLAY_LIMIT_S)
  check("the Lisp cold boot's recording replays", passed, diagnostic)
  check("no file of the disk's chain has changed",
        fingerprints(chain) == before, chain)
end

finish(TEST_NAME)

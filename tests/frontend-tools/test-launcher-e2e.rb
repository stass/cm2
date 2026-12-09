#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The full-system front end end to end: cm2-launcher run with the real
# cm2-emu and the real QEMU of a cm2-qemu installation, which the launcher
# starts and connects over felink, in two steps.
#
# 1. The firmware reaches the FEBI. "cm2-launcher run -f -B 64" on a fresh
#    session stops at the OpenBIOS prompt. Forth maps unit 0's register
#    block, reads its CSR, writes the CSR's interrupt level and reads it
#    back, so each cycle crosses the 600MP's VME interface, vme-remote,
#    felink and cm2-emu's FEBI model. "quit" at QEMU's monitor makes QEMU
#    send BYE: the run ends "exit" with a clean clock, its recording's
#    header holds the ss-600mp entry's instruction time, 64 ns, as HELLO
#    reported it, and the recording replays.
#    It needs no proprietary input: a blank disk and QEMU's own firmware.
# 2. SunOS reaches the FEBI. "cm2-launcher session-import" copies the disk
#    that CM2_AUTOTEST_DISK names into a session, and "cm2-launcher run"
#    boots it: SunOS's CMFE driver attaches unit 0, the disk's round-trip
#    test runs against cm2-emu and powers the machine off, and the run
#    ends "exit" with a clean clock. The recording replays, a second run
#    on the session starts its clock where the first left it, and no file
#    of the disk's chain has changed.
#
# This is a smoke test of the three programs together. It stands in for
# none of design-frontend.md's firmware-level tests (section 11.3) or
# guest scenarios (section 11.4), which run on images the image builder
# makes from the user's media.
#
# CM2_QEMU names the installation (e2e-support.rb); without it the test
# is skipped. Step 2 also needs CM2_AUTOTEST_DISK: a qcow2 disk, or the
# top of a chain, of a SunOS 4.1.4 installation with the CMFE kernel and
# the round-trip test that research-methods section 6.2 installs
# (research/qemu/guest/autotest.sh and cmopen.c, started from rc.local),
# written by the research tools, whose guests' clocks start at the
# front-end epoch (IMPORT_CLOCK_S), such as the 600mp-414ia overlay of
# the historical repository's qemu directory; without it step 2 is
# skipped. The guest's console and the run's files are kept as
# e2e-support.rb says.
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_AUTOTEST_DISK=.../600mp-414ia/sd3.qcow2 \
#         ruby tests/frontend-tools/test-launcher-e2e.rb

require_relative "e2e-support"

if QEMU_DIR.empty?
  puts "skip: CM2_QEMU is unset, so the front end is not run end to end"
  finish("test-launcher-e2e")
end

AUTOTEST_DISK = ENV.fetch("CM2_AUTOTEST_DISK", "")

# Host-time bounds, in seconds, of this test's own steps. The firmware
# reaches its prompt in a few seconds, and research survey section 10
# measured a power-on to power-off of the round-trip disk at 5 to 7 s
# under instruction counting. The bounds are for an idle host, and the
# helpers that wait on them scale them with time_bound. At the default
# scale, with e2e-support.rb's bounds, they keep the whole test,
# failures included, within make check's hour per job
# (CHECK_JOB_TIMEOUT): the firmware run's console, prompt, three Forth
# lines, monitor, end, kill and replay (240 + 240 + 180 + 30 + 120 + 10
# + 120 s), the import and its kill (310 s), and two guest runs of
# console, boot, end and kill (970 s each) with one replay (120 s) come
# to 3,310 s at most.
FIRMWARE_LIMIT_S = 24
GUEST_RUN_LIMIT_S = 60

# Unit 0's register block is at A24 address 0x800000, the shipped
# configuration's febi-vme-base, which the 600MP's supervisor
# 32-bit-data VME space puts at physical address 0xD_FF80_0000
# (design-frontend.md section 6.2). The Forth maps that page at virtual
# address 0xFE000000, as research survey section 12 did; the CSR is the
# block's first register (design-febi.md section 5.1).
MAP_UNIT_0 = "ff800000 d fe000000 1000 map-pages"
CSR_ADDRESS = "fe000000"

# CSR fields (design-febi.md section 5.2). Bits 23:0 hold the controls
# and bit 21, which reads one while the EEPROM is not busy; bits 31:24
# latch conditions, the FIFOs' levels and the board's errors, which the
# checks below leave aside.
CSR_CONTROLS_MASK = 0x00FF_FFFF
CSR_EEPROM_NOT_BUSY = 1 << 21
CSR_LEVEL_3 = 3 << 4

# A newly built FEBI's controls are zero (design-febi.md section 5.2, "One
# funnel for control decisions"), so its CSR's controls read only the
# EEPROM's not-busy bit. The SunOS driver writes its set-up word after
# every reset of the board (same section, from ARC611 sys/cmreg.h and
# sys/cm.c cmreset), so its controls read that word and the not-busy bit.
FRESH_CONTROLS = CSR_EEPROM_NOT_BUSY
DRIVER_SETUP_WORD = 0x001A_00B2

# The CSR as the disconnected image answers it (design-febi.md section
# 10.2), which a read that never reached the machine would return.
DISCONNECTED_CSR = 0xF020_0000

# The driver's attach line for unit 0: its address, and the vector its
# kernel configuration gives unit 0 (manual section 10.2).
UNIT_0_ATTACH = /^cm0 at vme24d32 0x800000 vec 0x83\b/

# What ends a guest run's console: the firmware's power-off after the
# round-trip test halts the machine, or a kernel panic, after which the
# guest reboots and never powers off (research survey section 10,
# "Without a FEBI").
POWER_OFF = "power off"
GUEST_END = /power off|BAD TRAP|panic:/

# Type one line of Forth at the firmware's prompt; returns what the
# firmware printed up to its next prompt.
def forth(console, line)
  console.write("#{line}\r")
  read_until(console, /\n0 > \z/, 6)
end

# The number a Forth line that ends in "l@ u." printed, unsigned in the
# firmware's base, hexadecimal; or nil.
def fetched_word(output)
  digits = output[/l@ u\.\s+(\h+)\s+ok/, 1]
  digits && Integer(digits, 16)
end

# A CSR word as a check's detail shows it.
def shown_word(word)
  word.nil? ? "no word" : format("0x%08x", word)
end

# At the firmware's prompt: map unit 0's register block, read the CSR of
# the FEBI as cm2-emu built it, then write the CSR's interrupt level and
# read it back, which only a register held in the machine returns. "u."
# prints a word unsigned; Forth's "." would print one with bit 31 set as
# a negative number.
def check_csr_from_forth(console)
  mapped = forth(console, MAP_UNIT_0)
  check("Forth maps unit 0's register block", mapped.include?(" ok"),
        mapped)

  fresh = fetched_word(forth(console, "#{CSR_ADDRESS} l@ u."))
  check("the firmware reads the CSR of a fresh FEBI from cm2-emu: " \
        "controls #{shown_word(FRESH_CONTROLS)}, not the disconnected image",
        fresh && fresh != DISCONNECTED_CSR &&
        (fresh & CSR_CONTROLS_MASK) == FRESH_CONTROLS, shown_word(fresh))

  write_and_read = "#{CSR_LEVEL_3.to_s(16)} #{CSR_ADDRESS} l! " \
                   "#{CSR_ADDRESS} l@ u."
  written = fetched_word(forth(console, write_and_read))
  check("a CSR write of interrupt level 3 reads back from cm2-emu",
        written && (written & CSR_CONTROLS_MASK) ==
                   (FRESH_CONTROLS | CSR_LEVEL_3), shown_word(written))
end

unless File.executable?(EMU)
  check("cm2-emu is built at #{EMU}", false)
  finish("test-launcher-e2e")
end

# ---- Step 1: the firmware reaches the FEBI ------------------------------

Dir.mktmpdir("cm2-e2e", SCRATCH_PARENT) do |scratch|
  run_dir = make_run_dir(scratch)
  session = File.join(scratch, "sess")
  recording = File.join(scratch, "firmware.rec")
  launcher = start_cm2(scratch, ["run", "-f", "-B", "64", "-S", session,
                                 "-c", SHIPPED_CONFIG, "-w", run_dir,
                                 "-o", recording],
                       run_dir: run_dir)
  transcript = +""
  begin
    console = connect_console(run_dir, CONSOLE_LIMIT_S)
    check("QEMU listens on the console socket", console, launcher.stderr)
    if console
      transcript = read_until(console, /^0 > /, FIRMWARE_LIMIT_S)
      at_prompt = transcript.match?(/^0 > /)
      checking_run("the firmware run", transcript) do
        check("the firmware reaches its prompt", at_prompt)
      end
      check_csr_from_forth(console) if at_prompt
      quit_qemu(run_dir)
      launcher.wait(END_LIMIT_S)
    end
  ensure
    launcher.kill_everything if launcher.status.nil?
  end

  check("the firmware run ends exit with a clean clock, both programs " \
        "exiting 0", clean_exit?(launcher),
        [launcher.result, launcher.stderr])
  check("the blank session's clock ends at the epoch plus BYE's clock " \
        "and one second",
        session_state(session) == "clean" &&
        session_clock(session) == clean_end_mark(EPOCH_S, launcher.result),
        [launcher.result, session_file(session)])
  check_recorded_instruction_ns("the firmware run", recording,
                                SHIPPED_CONFIG)
  passed, diagnostic = replays(scratch, recording)
  check("the firmware run's recording replays", passed, diagnostic)
end

# ---- Step 2: SunOS reaches the FEBI -------------------------------------

if AUTOTEST_DISK.empty?
  puts "skip: CM2_AUTOTEST_DISK is unset, so SunOS is not booted"
  finish("test-launcher-e2e")
end

# One run of the imported session, booting SunOS to its end. Returns the
# launcher, the console transcript and the recording's path. A guest that
# panics, or does not power off within the bound, is killed with its
# launcher, and the checks then report the transcript.
def run_guest(scratch, session, name)
  run_dir = make_run_dir(scratch, name)
  recording = File.join(scratch, "#{name}.rec")
  launcher = start_cm2(scratch, ["run", "-S", session, "-c", SHIPPED_CONFIG,
                                 "-w", run_dir, "-o", recording],
                       run_dir: run_dir)
  transcript = +""
  begin
    console = connect_console(run_dir, CONSOLE_LIMIT_S)
    transcript = read_until(console, GUEST_END, GUEST_RUN_LIMIT_S) if console
    launcher.wait(END_LIMIT_S) if transcript.include?(POWER_OFF)
  ensure
    launcher.kill_everything if launcher.status.nil?
  end
  [launcher, transcript, recording]
end

# The console of the first boot: the driver attaches unit 0, and the
# round-trip test (research/qemu/guest/autotest.sh) opens the driver's
# devices, reads the CSR through its mapping, and halts the machine.
def check_round_trip(transcript)
  check("SunOS's CMFE driver attaches unit 0 at the FEBI's address",
        transcript.match?(UNIT_0_ATTACH))
  # /dev/cmx0 opens even when no unit attached, and /dev/cm only when
  # one did (research survey section 10, "Without a FEBI").
  check("the round-trip test opens the driver's devices",
        transcript.include?("cmfe-autotest: start") &&
        transcript.match?(%r{open /dev/cm: fd \d+ errno 0}) &&
        transcript.match?(%r{open /dev/cmx0: fd \d+ errno 0}))
  last_csr = transcript[/CSR reads: .*, last 0x(\h+)/, 1]&.to_i(16)
  check("the round-trip test's CSR reads return the driver's set-up " \
        "word from cm2-emu",
        last_csr && (last_csr & CSR_CONTROLS_MASK) ==
                    (DRIVER_SETUP_WORD | CSR_EEPROM_NOT_BUSY),
        shown_word(last_csr))
  check("the round-trip test finishes and the guest powers off",
        transcript.include?("cmfe-autotest: done") &&
        transcript.include?(POWER_OFF))
end

Dir.mktmpdir("cm2-e2e", SCRATCH_PARENT) do |scratch|
  chain = chain_files(AUTOTEST_DISK)
  finish("test-launcher-e2e") if chain.nil?
  before = fingerprints(chain)

  session = File.join(scratch, "imported")
  finish("test-launcher-e2e") unless import_session(scratch, session,
                                                   AUTOTEST_DISK)

  launcher, transcript, recording = run_guest(scratch, session, "boot")
  first_mark = clean_end_mark(IMPORT_CLOCK_S, launcher.result)
  checking_run("the first boot", transcript) do
    check_round_trip(transcript)
    check("the first boot starts its clock at the import's mark and ends " \
          "exit with a clean clock, both programs exiting 0",
          launcher.result&.fetch("clock-base", nil) == IMPORT_CLOCK_S.to_s &&
          clean_exit?(launcher), [launcher.result, launcher.stderr])
  end
  check("the session's clock ends at the import's mark plus BYE's clock " \
        "and one second",
        first_mark && session_state(session) == "clean" &&
        session_clock(session) == first_mark,
        [launcher.result, session_file(session)])
  passed, diagnostic = replays(scratch, recording)
  check("the first boot's recording replays", passed, diagnostic)

  if first_mark
    launcher, transcript, = run_guest(scratch, session, "again")
    checking_run("the second boot", transcript) do
      check("a second boot starts its clock at the first's mark and " \
            "powers off with a clean clock",
            launcher.result&.fetch("clock-base", nil) == first_mark.to_s &&
            clean_exit?(launcher) &&
            transcript.include?("cmfe-autotest: done"),
            [launcher.result, launcher.stderr])
    end
  end

  check("no file of the disk's chain has changed",
        fingerprints(chain) == before, chain)
end

finish("test-launcher-e2e")

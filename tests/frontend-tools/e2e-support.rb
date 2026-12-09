# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What the end-to-end tests share, the tests that run the real launcher
# with the real cm2-emu and the real QEMU of a cm2-qemu
# installation (test-launcher-e2e.rb and, through coldboot-support.rb,
# the cold-boot tests test-launcher-coldboot*.rb): where the three
# programs are, the host-time bounds every run shares, the import of a
# disk into a session, the replay of a run's recording, and the report
# of a failed run's console.
#
# CM2_QEMU names the installation, of a cm2-qemu whose vme-remote speaks the
# protocol as cm2-qemu docs/interop/vme-remote.rst gives it and takes its
# character device through its chardev property (cm2-qemu commit 7,
# design-frontend.md section 15); an earlier one refuses the launcher's
# vector or fails at HELLO. Each test skips itself when CM2_QEMU is
# unset. The machine is the cm2-emu that CM2_EMU
# names, or else the build tree's build/default/bin/cm2-emu: build it
# with make first, as make check does.
#
# A guest's console output is historical material. The tests keep it in
# memory and, when a check of a run fails, print the transcript's tail
# once, its control bytes escaped, to standard output, which make check
# keeps under build/. Everything else a run makes, the session's copy of
# the disk and the recordings included, lies in a private temporary
# directory under /tmp that each test removes at its end.

require_relative "launcher-support"
require "cm2fe/chain"
require "cm2fe/config"

QEMU_DIR = ENV.fetch("CM2_QEMU", "")
EMU = if ENV.fetch("CM2_EMU", "").empty?
        File.expand_path("../../build/default/bin/cm2-emu", __dir__)
      else
        ENV.fetch("CM2_EMU")
      end
LAUNCHER = File.join(TOOLS_DIR, "cm2-launcher")

# Host-time bounds, in seconds, of the steps every run has. On an idle
# primary host the launcher has QEMU listening for its console within a
# second. The bounds are for an idle host, and the helpers that wait on
# them scale them with time_bound: at a load average near 200 on the
# primary host, one run's launcher did not have QEMU listening within
# 60 s.
CONSOLE_LIMIT_S = 24
IMPORT_LIMIT_S = 30
END_LIMIT_S = 12

# The session's first clock mark for an imported disk, one day after the
# front-end epoch. The research tools start every guest's clock at the
# epoch (research/qemu/run-sun4m.sh; research survey sections 10 to 12).
# *Inference:* no run of theirs on the disks the tests import lasted a
# day of virtual time, so the mark is later than every time their guests
# wrote, as session-import requires; the guest consoles of the runs
# those sections cite show no time later than an hour after the epoch.
# A disk written at another clock would break that contract, and the
# tests would not notice.
IMPORT_CLOCK_S = EPOCH_S + 86_400

TRANSCRIPT_TAIL_BYTES = 2000

# A console transcript's last bytes, with every control byte but the line
# feed written as \xNN, for a failed check's report.
def transcript_tail(transcript)
  tail = transcript.byteslice(-TRANSCRIPT_TAIL_BYTES..) || transcript
  tail.gsub(/[^\x20-\x7e\n]/n) { |byte| format("\\x%02x", byte.ord) }
end

# Run the block's checks of one run; when any of them fails, print the
# run's transcript once.
def checking_run(name, transcript)
  failures_before = $failures
  yield
  return if $failures == failures_before

  puts "    #{name}'s console ends:"
  puts transcript_tail(transcript).gsub(/^/, "    | ")
end

# Start the real launcher with the real machine and the installation.
def start_cm2(scratch, arguments, run_dir: nil)
  start_launcher(scratch, arguments,
                 env: { "CM2_EMU" => EMU, "CM2_QEMU" => QEMU_DIR },
                 run_dir: run_dir, program: LAUNCHER)
end

# The session's mark after a clean end, by rule 4 of design-frontend.md
# section 6.7: the run's clock base, plus BYE's clock rounded up to whole
# seconds, plus one. nil when the result holds no clock.
def clean_end_mark(base_s, result)
  final_ns = result&.fetch("final-ns", nil)
  return nil unless final_ns&.match?(/\A\d+\z/)

  base_s + Integer(final_ns, 10).ceildiv(1_000_000_000) + 1
end

# Whether cm2-emu replays the recording without divergence within
# time_bound(limit) seconds; its diagnostic goes to a file of scratch,
# returned for a check's detail.
def replays(scratch, recording, limit = END_LIMIT_S)
  err = File.join(scratch, "replay-#{File.basename(recording)}.err")
  passed = run_tool(EMU, ["replay", recording], limit, err: err)
  [passed, File.exist?(err) ? File.read(err) : ""]
end

# Where a recording's header holds the front end's instruction time as
# HELLO reported it, a little-endian u32 (recording format version 3).
RECORDING_INSTRUCTION_OFFSET = 60

# The instruction time a recording's header holds, or nil when there is
# no recording or it is shorter than the field's end.
def recorded_instruction_ns(recording)
  return nil unless File.file?(recording)

  field = File.binread(recording, 4, RECORDING_INSTRUCTION_OFFSET)
  field&.bytesize == 4 ? field.unpack1("V") : nil
end

# Check that the recording of the run named name holds, as HELLO reported
# it, the instruction time of the front-end machine that the launcher
# configuration at config_path names, the rate the launcher ran QEMU at.
def check_recorded_instruction_ns(name, recording, config_path)
  expected = Cm2fe::Config.read(config_path).machine.instruction_ns
  recorded = recorded_instruction_ns(recording)
  check("#{name}'s recording header holds the front-end machine's " \
        "instruction time, #{expected} ns, as HELLO reported it",
        recorded == expected, "header: #{recorded.inspect}")
end

# The files of a disk's chain, as the launcher's own walk finds them, or
# nil when the walk refuses the chain; so a level the walk missed would
# escape the unchanged-files check as it escapes the import.
def chain_files(disk)
  Cm2fe::Chain.walk(disk) { |links| links.map(&:path) }
rescue Cm2fe::Chain::Refused, SystemCallError => e
  check("the chain of #{disk} can be walked", false, e.message)
  nil
end

# Each file's SHA-256, size and modification time.
def fingerprints(paths)
  paths.map do |path|
    stat = File.stat(path)
    [path, Digest::SHA256.file(path).hexdigest, stat.size, stat.mtime]
  end
end

# cm2-launcher session-import of disk into session, with the import's mark.
# Returns whether the session was made.
def import_session(scratch, session, disk)
  import = start_cm2(scratch, ["session-import", "-S", session, disk,
                               IMPORT_CLOCK_S.to_s])
  begin
    import.wait(IMPORT_LIMIT_S)
  rescue LauncherTimeout => e
    check("session-import copies the disk's chain into a session", false,
          e.message)
    return false
  end
  made = import.status.success? && session_clock(session) == IMPORT_CLOCK_S
  check("session-import copies the disk's chain into a session", made,
        import.stderr)
  made
end

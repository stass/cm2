#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-launcher run against a fake cm2-emu and a fake QEMU (see
# launcher-support.rb), so that they need neither QEMU nor cm2-emu:
#
# - a run on a new blank session: the result file, the session's clock
#   by rules 1, 3 and 4, cm2-emu's arguments (-E from the table of
#   machines, -U from the configuration, the -s flags in the file's
#   order), QEMU's descriptors, environment, process group and argument
#   vector, and a second run that starts at the first's mark;
# - a run with the guest network (-N): the one -nic part in QEMU's
#   vector, the notice, the result's network line, and the identity of
#   a run without it;
# - rule 3 at "time" reports: one session-file rewrite per pass of the
#   loop, for the last report it read, and a rewrite that fails, which
#   ends the run and leaves the mark of the rewrite before;
# - the ends the machine can give: a modeled stop, a machine that dies,
#   a malformed report, a report out of its place, warnings;
# - launch failures, each before QEMU starts: a machine that fails
#   before ready, another version line, another configuration hash,
#   settings the machine refuses, an unknown firmware, a QEMU that exits
#   before HELLO or cannot be executed, a busy session, a session disk
#   whose header names a backing file, an unusable run directory; and
#   what each leaves of a session the run created or opened;
# - cm2-launcher session-import, and a run on the session it makes.
#
#     ruby tests/frontend-tools/test-launcher-run.rb

require_relative "launcher-support"
require_relative "qcow2-layers"

MACHINE_LINES = File.readlines(SHIPPED_CONFIG).grep(/\Amachine\./)
SHIPPED_SETTINGS = MACHINE_LINES.map do |line|
  key, value = line.split
  "#{key.delete_prefix('machine.')}=#{value}"
end
CONFIG_SHA_OF_SHIPPED = Digest::SHA256.hexdigest(SHIPPED_SETTINGS.join("\n"))

# One scenario's directories: a fresh installation, run directory and
# session path under scratch/name.
Scenario = Struct.new(:dir, :installation, :run_dir, :session, :config,
                      :emu_log)

def scenario(scratch, name, qemu_mode: "yields 3", img_mode: nil,
             config_changes: {}, firmware: FAKE_FIRMWARE)
  dir = File.join(scratch, name)
  Dir.mkdir(dir)
  installation = make_installation(File.join(dir, "inst"), qemu_mode: qemu_mode,
                                   img_mode: img_mode, firmware: firmware)
  config = write_config(File.join(dir, "launcher.conf"), config_changes)
  Scenario.new(dir, installation, make_run_dir(dir), File.join(dir, "sess"),
               config, File.join(dir, "emu.log"))
end

def run_arguments(case_dirs, *extra, blank: true)
  ["run", *(blank ? ["-B", "64"] : []), "-S", case_dirs.session,
   "-c", case_dirs.config, "-q", case_dirs.installation,
   "-w", case_dirs.run_dir, *extra]
end

def launch(case_dirs, *extra, emu_mode: "normal", env: {}, blank: true,
           limit: RUN_LIMIT_S)
  fake_env = { "FAKE_EMU_MODE" => emu_mode,
               "FAKE_EMU_LOG" => case_dirs.emu_log }
  run_launcher(case_dirs.dir, run_arguments(case_dirs, *extra, blank: blank),
               env: fake_env.merge(env), run_dir: case_dirs.run_dir,
               limit: limit)
end

# Run cm2-launcher run on a new blank session of case_dirs without -w, so
# that the launcher makes its own run directory under the TMPDIR env gives.
def launch_without_run_dir(case_dirs, env:)
  arguments = ["run", "-B", "64", "-S", case_dirs.session,
               "-c", case_dirs.config, "-q", case_dirs.installation]
  fake_env = { "FAKE_EMU_MODE" => "normal",
               "FAKE_EMU_LOG" => case_dirs.emu_log }
  run_launcher(case_dirs.dir, arguments, env: fake_env.merge(env))
end

# Run cm2-launcher session-import with case_dirs' installation, making
# session_dir from source with the clock given; env adds to its environment.
def run_import(case_dirs, session_dir, source, clock_s, env: {})
  run_launcher(case_dirs.dir,
               ["session-import", "-q", case_dirs.installation,
                "-S", session_dir, source, clock_s.to_s], env: env)
end

# The temporary session directories left in dir.
def temporary_sessions(dir)
  Dir.children(dir).select { |name| name.start_with?(".cm2-session.") }
end

# The configuration change that makes the launcher's time reports come
# every 60 s.
TIME_REPORT_60 = {
  "frontend.time-report-s" => "frontend.time-report-s 60"
}.freeze

def argument_after(argv, flag, prefix = "")
  argv.each_cons(2).find { |a, b| a == flag && b.start_with?(prefix) }&.last
end

Dir.mktmpdir("cm2-lr", SCRATCH_PARENT) do |scratch|
  # ---- A run on a new blank session ------------------------------------

  first = scenario(scratch, "blank")
  launcher = launch(first)
  result = launcher.result
  first_identity = result&.fetch("identity")
  check("a blank-session run exits 0", launcher.status.exitstatus.zero?,
        launcher.stderr)
  check("its result reads end exit, clock-end clean, both programs exit 0",
        result &&
        result.values_at("version", "end", "clock-end", "qemu-status",
                         "machine-status") ==
        ["cm2-result 3", "exit", "clean", "exit 0", "exit 0"],
        result)
  check("its result holds BYE's clock, the control store, the identity " \
        "and the epoch as clock base",
        result && result["final-ns"] == "3000000" &&
        result["control-store"] == "ab" * 32 &&
        result["identity"].match?(/\A[0-9a-f]{64}\z/) &&
        result["clock-base"] == EPOCH_S.to_s &&
        result["guest-config"] == "none" && result["recording"] == "none" &&
        result["panel"] == "none" && result["network"] == "none",
        result)
  check("the session's clock after the clean end is B + ceil(F) + 1",
        session_clock(first.session) == EPOCH_S + 1 + 1 &&
        session_state(first.session) == "clean",
        File.exist?(first.session) && session_file(first.session))
  check("the session holds its lock, its disk and its file, mode 0700",
        Dir.children(first.session).sort == %w[disk.qcow2 lock session] &&
        (File.stat(first.session).mode & 0o777) == 0o700)
  check("no temporary session directory is left beside it",
        temporary_sessions(first.dir).empty?)
  check("the run directory -w named is kept, with machine.pid, and no overlay",
        File.exist?(File.join(first.run_dir, "machine.pid")) &&
        !File.exist?(File.join(first.run_dir, "overlay.qcow2")))
  check("the launcher prints the console socket's path",
        launcher.stderr.include?(
          "QEMU waits for a console client on #{first.run_dir}/console.sock"
        ),
        launcher.stderr)

  serve_event = emu_log(first.emu_log).find { |event| event["args"] }
  serve_args = serve_event&.fetch("args")
  machine_flags = SHIPPED_SETTINGS.flat_map { |setting| ["-s", setting] }
  check("cm2-emu serve gets -E from the table, -U from the configuration " \
        "and the -s flags in order",
        serve_args == ["serve", "-E", "204800", "-U", "3600", *machine_flags],
        serve_args)

  serve_event = emu_log(first.emu_log).find { |event| event["args"] }
  machine_fds = serve_event ? serve_event["descriptors"] : []
  lock_stat = File.stat(File.join(first.session, "lock"))
  check("cm2-emu gets descriptors 0 to 4 and no other",
        machine_fds.map(&:first) == [0, 1, 2, 3, 4], machine_fds)
  check("cm2-emu never holds the session's lock",
        machine_fds.none? do |_, dev, ino|
          dev == lock_stat.dev && ino == lock_stat.ino
        end,
        [machine_fds, lock_stat.ino])

  report = launcher.qemu_report
  first_report = report
  first_stderr = launcher.stderr
  check("QEMU gets descriptors 0 to 4 and no other",
        report && report["descriptors"] == [0, 1, 2, 3, 4],
        report&.fetch("descriptors"))
  # macOS's CoreFoundation adds __CF_USER_TEXT_ENCODING inside the child
  # itself, so it is no variable the launcher passed.
  env = report && report["env"].reject do |key, _|
    key == "__CF_USER_TEXT_ENCODING"
  end
  check("QEMU's environment is exactly LC_ALL=C and TMPDIR, the run directory",
        env == { "LC_ALL" => "C", "TMPDIR" => first.run_dir }, env)
  check("QEMU leads a process group of its own",
        report && report["group_leader"])
  argv = report ? report["argv"] : []
  check("QEMU's vector names the machine, its CPU, its memory, the shift " \
        "of its 64 ns instruction time and the NVRAM script",
        argument_after(argv, "-machine") == "SS-600MP" &&
        argument_after(argv, "-cpu") == "TI-SuperSparc-II" &&
        argument_after(argv, "-m") == "64" &&
        argument_after(argv, "-icount") == "shift=6,sleep=off,align=off" &&
        argv.include?("use-nvramrc?=true") &&
        argv.any? { |arg| arg.start_with?("nvramrc=dev /iommu") })
  disk_file = "driver=file,node-name=sys-file," \
              "filename=#{first.session}/disk.qcow2"
  check("QEMU's vector boots target 3 at the epoch, from the session's " \
        "disk without a backing",
        argv.include?("auto-boot?=true") &&
        argv.include?("boot-device=sd(0,3,0)") &&
        argument_after(argv, "-rtc") == "base=1995-06-01T12:00:00,clock=vm" &&
        argv.include?(disk_file) &&
        argv.include?("driver=qcow2,node-name=sys,file=sys-file"),
        argv)
  firmware = File.join(first.installation, "share/cm2-qemu/openbios-sparc32")
  check("QEMU's vector holds the firmware's absolute path",
        argument_after(argv, "-bios") == File.realpath(firmware))

  # A second run on the same session starts at the first run's mark, and
  # -1 and -f reach the boot variables.
  second_run_dir = make_run_dir(first.dir, "run2")
  first.run_dir = second_run_dir
  launcher = launch(first, "-1", "-f", blank: false)
  result = launcher.result
  argv = launcher.qemu_report&.fetch("argv") || []
  check("a second run starts the clock at the first run's mark",
        result && result["clock-base"] == (EPOCH_S + 2).to_s &&
        argument_after(argv, "-rtc") == "base=1995-06-01T12:00:02,clock=vm",
        result)
  check("-1 boots single-user and -f stops at the firmware",
        argv.include?("boot-command=boot sd(0,3,0) -s") &&
        argv.include?("auto-boot?=false"),
        argv)
  check("its identity is the first run's",
        !first_identity.nil? && result && result["identity"] == first_identity,
        [first_identity, result&.fetch("identity")])

  # ---- A run with the guest network --------------------------------------

  # Only a run with -N has the network's part and its notice; the part
  # belongs to the run list, so the identity is the run's without -N.
  first_argv = first_report ? first_report["argv"] : []
  check("a run without -N has no -nic part and prints no network notice",
        !first_argv.include?("-nic") &&
        !first_stderr.include?("guest network"), [first_argv, first_stderr])
  # A third run on the first session, with its installation, so that
  # only -N differs from the runs before.
  first.run_dir = make_run_dir(first.dir, "run3")
  launcher = launch(first, "-N", blank: false)
  result = launcher.result
  argv = launcher.qemu_report&.fetch("argv") || []
  check("a run with -N exits 0 and its result reads network user",
        launcher.status.exitstatus.zero? && result &&
        result["network"] == "user", [launcher.stderr, result])
  check("QEMU's vector holds the guest network's one -nic part",
        argv.count("-nic") == 1 &&
        argument_after(argv, "-nic") ==
        "user,model=lance,net=10.0.2.0/24,host=10.0.2.2,ipv6=off", argv)
  check("the launcher prints the guest network's notice once",
        launcher.stderr.scan(
          "cm2-launcher: guest network attached: the guest reaches this " \
          "host's loopback interface at 10.0.2.2\n"
        ).size == 1,
        launcher.stderr)
  check("its identity is that of the run without -N",
        !first_identity.nil? && result && result["identity"] == first_identity,
        [first_identity, result&.fetch("identity")])

  # ---- Rule 3 at time reports ------------------------------------------

  timed = scenario(scratch, "time", qemu_mode: "until-term",
                                    config_changes: TIME_REPORT_60)
  one_second = { "FAKE_EMU_QUANTUM_NS" => "1000000000" }
  launcher = launch(timed, env: one_second.merge(
    "CM2_TEST_SESSION_RENAMES_OK" => "2"
  ))
  result = launcher.result
  check("a rewrite that fails at a later time report ends the run, " \
        "naming the failed rewrite",
        result && result["end"] == "interrupted" &&
        result["message"]&.include?("cannot rewrite the session file: rename"),
        [result, launcher.stderr])
  # Reports come 60 yields of 5 ms apart, so a pass usually reads one;
  # one that reads two writes the later, so the first rewrite's mark is
  # B + 60k + A for some k >= 1.
  timed_lead = (session_clock(timed.session) || 0) - EPOCH_S - ALLOWANCE_S
  check("the session file then holds the mark of the rewrite before, " \
        "B + 60k + A",
        timed_lead.positive? && (timed_lead % 60).zero? &&
        session_state(timed.session) == "running",
        session_file(timed.session))
  check("the fake machine was sent end, and QEMU SIGTERM, so BYE came",
        emu_log(timed.emu_log).any? { |event| event["request"] == "end" } &&
        result && result["qemu-status"] == "exit 0" &&
        result["final-ns"] != "none")

  steady = scenario(scratch, "time-steady", qemu_mode: "yields 130",
                                            config_changes: TIME_REPORT_60)
  launcher = launch(steady, env: one_second)
  check("time reports leave the run's end to rule 4: B + 130 + 1",
        launcher.status.exitstatus.zero? &&
        session_clock(steady.session) == EPOCH_S + 131,
        launcher.stderr)

  first_report_fails = scenario(scratch, "time-first",
                                qemu_mode: "until-term",
                                config_changes: TIME_REPORT_60)
  launch(first_report_fails,
         env: one_second.merge("CM2_TEST_SESSION_RENAMES_OK" => "1"))
  check("a rewrite that fails at the first report leaves step 10's mark, " \
        "B + A, and no later report changes it",
        session_clock(first_report_fails.session) == EPOCH_S + ALLOWANCE_S,
        session_file(first_report_fails.session))

  # Fifty time reports in one write reach the launcher in one read, so
  # one pass of its loop: the pass rewrites the session file once, for
  # the last of them. The rewrites are counted by their temporary files'
  # flushes: step 10's, the burst's and rule 4's.
  time_burst = scenario(scratch, "time-burst")
  burst_flushes = File.join(time_burst.dir, "flushes.log")
  launcher = launch(time_burst, emu_mode: "time-burst:50",
                                env: { "CM2_TEST_FLUSH_LOG" => burst_flushes })
  session_writes = if File.exist?(burst_flushes)
                     File.readlines(burst_flushes, chomp: true).count do |path|
                       File.basename(path).start_with?(".session.")
                     end
                   end
  check("a pass that reads fifty time reports rewrites the session file " \
        "once",
        launcher.status.exitstatus.zero? && session_writes == 3,
        [session_writes, launcher.stderr])

  # The same burst with the rule-4 rewrite failing leaves the burst's
  # one rewrite in the file: the last report's mark, B + 50 + A.
  burst_kept = scenario(scratch, "time-burst-kept")
  launch(burst_kept, emu_mode: "time-burst:50",
                     env: { "CM2_TEST_SESSION_RENAMES_OK" => "2" })
  check("that one rewrite holds the mark of the pass's last report, " \
        "B + 50 + A",
        session_clock(burst_kept.session) == EPOCH_S + 50 + ALLOWANCE_S &&
        session_state(burst_kept.session) == "running",
        session_file(burst_kept.session))

  # A launcher bug at the burst's first two reports: the first ends the
  # run and the loop goes on, the second abandons the loop before the
  # pass that read it marks its time. Step 12 still marks it, B + 2 + A.
  burst_cut = scenario(scratch, "time-burst-cut", qemu_mode: "until-term")
  launch(burst_cut, emu_mode: "time-burst:50",
                    env: { "CM2_TEST_RAISE_AFTER_QEMU" => "act_on_report",
                           "CM2_TEST_RAISE_COUNT" => "2" })
  check("a time admitted in a pass an exception cut short is marked at " \
        "the run's end, B + 2 + A",
        session_clock(burst_cut.session) == EPOCH_S + 2 + ALLOWANCE_S &&
        session_state(burst_cut.session) == "running",
        session_file(burst_cut.session))

  # ---- Step 12's parts --------------------------------------------------

  # Each part of step 12 runs whatever the others did, and one that fails
  # is reported as a launcher error and makes the exit status 1. Step 10
  # renames the session file once; rule 4's rewrite is the second rename.
  clock_end_fails = scenario(scratch, "clock-end-fails")
  launcher = launch(clock_end_fails,
                    env: { "CM2_TEST_SESSION_RENAMES_OK" => "1" })
  check("a rule-4 rewrite that fails at its rename is a launcher error " \
        "and exits 1; the result reads exit, and the session keeps " \
        "step 10's mark",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("launcher error") &&
        launcher.stderr.include?("cannot rewrite the session file: rename") &&
        launcher.result&.fetch("end") == "exit" &&
        session_clock(clock_end_fails.session) == EPOCH_S + ALLOWANCE_S &&
        session_state(clock_end_fails.session) == "running",
        [launcher.status, launcher.stderr,
         session_file(clock_end_fails.session)])

  result_fails = scenario(scratch, "result-fails")
  launcher = launch(result_fails, env: { "CM2_TEST_RESULT_LINK_FAILS" => "1" })
  check("a result file that cannot be written is a launcher error and " \
        "exits 1, and the session still records the clean end",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("launcher error") &&
        launcher.stderr.include?("link #{result_fails.run_dir}/result") &&
        launcher.result.nil? &&
        session_state(result_fails.session) == "clean",
        [launcher.status, launcher.stderr])

  # ---- The run directory the launcher creates -----------------------------

  # Without -w the launcher makes its run directory under TMPDIR, which
  # these cases point at a scratch directory of their own, and removes it
  # only after a run that exits 0.
  made_dirs = lambda do |tmpdir|
    Dir.children(tmpdir).select { |name| name.start_with?("cm2-run.") }
  end
  created = scenario(scratch, "created-run-dir")
  created_tmp = File.join(created.dir, "tmp")
  Dir.mkdir(created_tmp)
  launcher = launch_without_run_dir(created, env: { "TMPDIR" => created_tmp })
  check("a run without -w that exits 0 removes the run directory it made",
        launcher.status.exitstatus.zero? && made_dirs.call(created_tmp).empty?,
        [launcher.stderr, Dir.children(created_tmp)])

  kept = scenario(scratch, "created-run-dir-kept")
  kept_tmp = File.join(kept.dir, "tmp")
  Dir.mkdir(kept_tmp)
  launcher = launch_without_run_dir(
    kept, env: { "TMPDIR" => kept_tmp, "CM2_TEST_SESSION_RENAMES_OK" => "1" }
  )
  kept_dirs = made_dirs.call(kept_tmp)
  check("a run without -w whose step-12 part fails exits 1 and keeps its " \
        "run directory, result file included",
        launcher.status.exitstatus == 1 && kept_dirs.size == 1 &&
        File.exist?(File.join(kept_tmp, kept_dirs.first, "result")),
        [launcher.stderr, Dir.children(kept_tmp)])

  # A launcher error is a failed run, even a first one after the machine
  # has reported "ended exit": the result records it and the exit status
  # is 1, so a run directory the launcher made is kept.
  late_error = { "CM2_TEST_RAISE_AFTER_QEMU" => "report_ended" }
  after_exit = scenario(scratch, "error-after-ended")
  launcher = launch(after_exit, env: late_error)
  check("a launcher error after ended exit gives exit 1, and the result " \
        "records it",
        launcher.status.exitstatus == 1 &&
        launcher.result&.fetch("message")&.include?("launcher error"),
        [launcher.status, launcher.result, launcher.stderr])
  after_exit_tmp = File.join(after_exit.dir, "tmp")
  Dir.mkdir(after_exit_tmp)
  after_exit.session = File.join(after_exit.dir, "sess2")
  launcher = launch_without_run_dir(
    after_exit, env: late_error.merge("TMPDIR" => after_exit_tmp)
  )
  check("without -w, a launcher error after ended exit gives exit 1 and " \
        "keeps the run directory",
        launcher.status.exitstatus == 1 &&
        made_dirs.call(after_exit_tmp).size == 1,
        [launcher.status, launcher.stderr, Dir.children(after_exit_tmp)])

  # ---- Durability ---------------------------------------------------------

  # A new session's disk is flushed before its file is written, and the
  # directory that holds the session once it has its name; the flush log
  # names each file and directory flushed, in order.
  flushed = scenario(scratch, "flushes")
  flush_log = File.join(flushed.dir, "flushes.log")
  launcher = launch(flushed, env: { "CM2_TEST_FLUSH_LOG" => flush_log })
  flushes = File.exist?(flush_log) ? File.readlines(flush_log, chomp: true) : []
  disk_flush = flushes.index { |path| path.end_with?("/disk.qcow2") }
  file_flush = flushes.index do |path|
    File.basename(path).start_with?(".session.")
  end
  parent_flush = flushes.index(flushed.dir)
  check("a new session's disk is flushed before its file is written, and " \
        "its parent directory after it takes its name",
        launcher.status.exitstatus.zero? && disk_flush && file_flush &&
        parent_flush && disk_flush < file_flush && file_flush < parent_flush,
        flushes)

  # ---- Ends the machine gives -------------------------------------------

  stopped = scenario(scratch, "stop", qemu_mode: "yields 5")
  launcher = launch(stopped, emu_mode: "stop-at-yield:2")
  result = launcher.result
  check("a modeled stop reads end stop with its code and text, and the " \
        "clock ends clean",
        result &&
        result.values_at("end", "stop-code", "message", "clock-end") ==
        ["stop", "7", "test stop", "clean"],
        result)
  check("a modeled stop prints at once that the FEBI is disconnected",
        launcher.stderr.include?(
          "the machine has ended the exchange (stop: \"test stop\")"
        ),
        launcher.stderr)
  check("a run that ends in a stop exits 1", launcher.status.exitstatus == 1)

  # A machine of four sequencers reports four store digests, which the
  # fake makes differ, and the result file keeps them in sequencer order.
  four = scenario(scratch, "four-sequencers", config_changes: {
                    "machine.processors" => "machine.processors 65536",
                    "machine.sequencers" => "machine.sequencers 4"
                  })
  launcher = launch(four)
  result = launcher.result
  four_stores = %w[ab ac ad ae].map { |byte| byte * 32 }.join(",")
  check("a four-sequencer run exits 0 and its control-store is the four " \
        "digests in sequencer order, joined by commas",
        launcher.status.exitstatus.zero? && result &&
        result["control-store"] == four_stores,
        [result, launcher.stderr])

  # A one-sequencer machine that names four digests breaks the channel's
  # rules: the run fails naming both counts, and the result keeps none of
  # the list.
  miscounted = scenario(scratch, "store-miscounted")
  launcher = launch(miscounted, emu_mode: "store-count:4")
  result = launcher.result
  diagnostic = "the machine reports 4 control-store digests for 1 sequencers"
  check("a STORE list of another length than the sequencers fails the " \
        "run, naming both counts, and control-store reads none",
        launcher.status.exitstatus == 1 && result &&
        result["message"] == diagnostic &&
        result["control-store"] == "none" &&
        launcher.stderr.include?(diagnostic),
        [result, launcher.stderr])

  lost = scenario(scratch, "machine-dies", qemu_mode: "until-term")
  dying_env = { "FAKE_EMU_MODE" => "die-after-hello",
                "FAKE_EMU_LOG" => lost.emu_log }
  started = start_launcher(lost.dir, run_arguments(lost), env: dying_env,
                           run_dir: lost.run_dir)
  noticed = wait_until { started.stderr.include?("without ending the run") }
  started.signal("INT")
  started.wait
  result = started.result
  check("a machine that dies prints the notice at once, while QEMU runs on",
        noticed, started.stderr)
  check("a machine that dies gives machine-lost, an unclean clock, its status",
        result &&
        result.values_at("end", "clock-end", "machine-status") ==
        ["machine-lost", "unclean", "exit 3"],
        result)
  check("after an unclean end the session's mark stays B + A, state running",
        session_clock(lost.session) == EPOCH_S + ALLOWANCE_S &&
        session_state(lost.session) == "running")
  relaunched_dir = make_run_dir(lost.dir, "run2")
  lost.run_dir = relaunched_dir
  File.write(File.join(lost.installation, "share/cm2-qemu/fake-mode"),
             "yields 1\n")
  launcher = launch(lost, blank: false, limit: 30)
  check("the next run notes the unclean end and starts at B + A",
        launcher.stderr.include?("ended uncleanly") &&
        launcher.result&.fetch("clock-base") == (EPOCH_S + ALLOWANCE_S).to_s,
        launcher.stderr)

  # A machine lost while QEMU ends by itself: the message is the
  # launcher's, quoting machine.err's last line with its escape byte
  # escaped, and the result file escapes that escape's backslash.
  quiet_loss = scenario(scratch, "machine-dies-quietly")
  launcher = launch(quiet_loss, emu_mode: "die-after-hello")
  check("a lost machine's message quotes machine.err's last line, escaped",
        launcher.result && launcher.result["message"] ==
        'the machine ended without reporting its end; machine.err ends: ' \
        '"cm2-emu: lost the \x5cx1b[1mbus"',
        [launcher.result, launcher.stderr])

  malformed = scenario(scratch, "malformed", qemu_mode: "until-term")
  launcher = launch(malformed, emu_mode: "malformed")
  result = launcher.result
  check("a malformed report kills the machine and ends machine-lost, " \
        "naming the report",
        result && result["end"] == "machine-lost" &&
        result["machine-status"] == "signal 9" &&
        result["message"]&.include?("bogus report"),
        [result, launcher.stderr])
  check("after a malformed report QEMU is sent SIGTERM",
        result && result["qemu-status"] == "exit 0")

  # The reports written after a malformed line, in the same write, would
  # end the run exit with a clean clock if they were acted on.
  burst = scenario(scratch, "malformed-then-end", qemu_mode: "until-term")
  launcher = launch(burst, emu_mode: "malformed-then-end")
  result = launcher.result
  check("reports after a malformed line are not acted on: machine-lost, " \
        "exit 1",
        result && result["end"] == "machine-lost" &&
        result["clock-end"] == "unclean" && result["final-ns"] == "none" &&
        launcher.status.exitstatus == 1,
        [result, launcher.stderr])
  check("after a malformed line the session keeps step 10's mark",
        session_clock(burst.session) == EPOCH_S + ALLOWANCE_S &&
        session_state(burst.session) == "running",
        session_file(burst.session))

  backwards = scenario(scratch, "time-backwards", qemu_mode: "until-term")
  launcher = launch(backwards, emu_mode: "time-backwards")
  result = launcher.result
  check("a time not above the last is out of its place: machine-lost",
        result && result["end"] == "machine-lost" &&
        result["message"]&.include?("not above the last"),
        result)

  warned = scenario(scratch, "warnings")
  launcher = launch(warned, emu_mode: "warnings:3")
  lines = launcher.stderr.lines
  check("warnings are printed after the children have been reaped, in order",
        lines.last(3) == ["cm2-launcher: warning: entry 0\n",
                          "cm2-launcher: warning: entry 1\n",
                          "cm2-launcher: warning: entry 2\n"] &&
        launcher.status.exitstatus.zero?,
        launcher.stderr)
  many = scenario(scratch, "warnings-65")
  launcher = launch(many, emu_mode: "warnings:65")
  check("a 65th warning is out of its place",
        launcher.stderr.include?("more than 64 warnings") &&
        launcher.result&.fetch("message")&.include?("64 warnings"),
        launcher.stderr)
  check("a machine killed for a report gives exit 1, whatever it reported " \
        "before",
        launcher.status.exitstatus == 1, launcher.result)

  # Standard error a pipe whose reader has gone: the launcher's lines are
  # lost, and nothing else is.
  mute = scenario(scratch, "closed-stderr")
  reader, writer = IO.pipe
  reader.close
  pid = Process.spawn({ "CM2_EMU" => FAKE_EMU, "CM2_QEMU" => nil,
                        "FAKE_EMU_LOG" => mute.emu_log },
                      RbConfig.ruby, LAUNCHER_UNDER_TEST,
                      *run_arguments(mute), in: File::NULL, out: File::NULL,
                      err: writer)
  writer.close
  launcher = LauncherProcess.new(pid, File.join(mute.dir, "none"),
                                 mute.run_dir)
  launcher.wait
  check("a launcher whose standard error is a closed pipe runs to the end",
        launcher.status.exitstatus.zero? &&
        launcher.result&.fetch("end") == "exit" &&
        session_state(mute.session) == "clean",
        [launcher.status, launcher.result])

  # ---- Launch failures ----------------------------------------------------

  def launch_failed?(launcher)
    launcher.result && launcher.result["end"] == "launch-failed" &&
      launcher.status.exitstatus == 1
  end

  early = scenario(scratch, "fail-before-ready")
  launcher = launch(early, emu_mode: "fail-before-ready")
  check("a machine that fails before ready gives launch-failed with " \
        "machine.err's last lines",
        launch_failed?(launcher) &&
        launcher.result["message"].include?("cannot build the machine"),
        [launcher.result, launcher.stderr])
  check("no QEMU is spawned when the machine fails before ready",
        launcher.qemu_report.nil?)
  check("a session the failed run created is removed",
        !File.exist?(early.session) &&
        temporary_sessions(early.dir).empty?,
        Dir.children(early.dir))

  version = scenario(scratch, "bad-version")
  launcher = launch(version, emu_mode: "bad-version")
  check("another version line gives launch-failed, naming the line, " \
        "before QEMU starts",
        launch_failed?(launcher) &&
        launcher.result["message"].include?("cm2-control 2") &&
        launcher.qemu_report.nil?,
        [launcher.result, launcher.stderr])

  hash = scenario(scratch, "bad-hash")
  launcher = launch(hash, emu_mode: "bad-hash")
  check("another configuration hash in ready gives launch-failed, naming " \
        "both, before QEMU starts",
        launch_failed?(launcher) &&
        launcher.result["message"].include?("cd" * 32) &&
        launcher.result["message"].include?(CONFIG_SHA_OF_SHIPPED) &&
        launcher.qemu_report.nil?,
        [launcher.result, launcher.stderr])
  check("the machine was sent end after the refused ready",
        emu_log(hash.emu_log).any? { |event| event["request"] == "end" })

  refused = scenario(scratch, "bad-config")
  launcher = launch(refused, emu_mode: "bad-config")
  check("settings the machine refuses end the run before anything starts, " \
        "after the file's path",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?(
          "#{refused.config}: the machine refused its settings"
        ) &&
        launcher.stderr.include?("7 is not a CM clock") &&
        !File.exist?(refused.session),
        launcher.stderr)

  unknown = scenario(scratch, "unknown-firmware",
                     firmware: "some other firmware\n")
  launcher = launch(unknown)
  unknown_sha256 = Digest::SHA256.hexdigest("some other firmware\n")
  check("an unknown firmware is refused, naming its hash",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("sha256 #{unknown_sha256} is no firmware"),
        launcher.stderr)

  no_hello = scenario(scratch, "exit-before-hello",
                      qemu_mode: "exit-before-hello")
  launcher = launch(no_hello)
  check("a QEMU that exits before HELLO gives launch-failed with " \
        "qemu.err's last line",
        launch_failed?(launcher) &&
        launcher.result["qemu-status"] == "exit 1" &&
        launcher.stderr.include?("cannot open the disk"),
        [launcher.result, launcher.stderr])
  check("a QEMU that exits before HELLO ran no guest: the session it was " \
        "creating is removed",
        !File.exist?(no_hello.session) &&
        temporary_sessions(no_hello.dir).empty?,
        Dir.children(no_hello.dir))
  mode_file = File.join(no_hello.installation, "share/cm2-qemu/fake-mode")
  File.write(mode_file, "yields 3\n")
  no_hello.run_dir = make_run_dir(no_hello.dir, "run2")
  launch(no_hello)
  before = session_file(no_hello.session)
  File.write(mode_file, "exit-before-hello\n")
  no_hello.run_dir = make_run_dir(no_hello.dir, "run3")
  launcher = launch(no_hello, blank: false)
  check("a QEMU that exits before HELLO leaves an existing session's file " \
        "byte for byte as it was",
        launch_failed?(launcher) && !before.empty? &&
        session_file(no_hello.session) == before,
        [before, session_file(no_hello.session)])

  # Step 10's rewrite of an existing session fails only at its last step,
  # the directory's flush, with the new file already in place: the failed
  # launch still writes back the file step 3 read.
  File.write(mode_file, "yields 3\n")
  no_hello.run_dir = make_run_dir(no_hello.dir, "run4")
  launcher = launch(no_hello, blank: false,
                              env: { "CM2_TEST_DIRECTORY_FLUSH_FAILS" => "1" })
  check("a step-10 rewrite that fails at the directory's flush leaves the " \
        "session's file as it was",
        launch_failed?(launcher) &&
        launcher.result["message"].include?("flush the directory") &&
        session_file(no_hello.session) == before,
        [launcher.result, session_file(no_hello.session)])

  broken_qemu = scenario(scratch, "qemu-not-executable")
  qemu_program = File.join(broken_qemu.installation, "bin/qemu-system-sparc")
  File.chmod(0o644, qemu_program)
  launcher = launch(broken_qemu)
  check("a QEMU that cannot be executed gives launch-failed and removes " \
        "the new session",
        launch_failed?(launcher) && launcher.result["qemu-status"] == "none" &&
        !File.exist?(broken_qemu.session),
        [launcher.result, launcher.stderr])
  File.chmod(0o755, qemu_program)
  broken_qemu.run_dir = make_run_dir(broken_qemu.dir, "run2")
  launch(broken_qemu)
  before = session_file(broken_qemu.session)
  File.chmod(0o644, qemu_program)
  broken_qemu.run_dir = make_run_dir(broken_qemu.dir, "run3")
  launcher = launch(broken_qemu, blank: false)
  check("an existing session's file is byte for byte as before a QEMU " \
        "that cannot be executed",
        launch_failed?(launcher) && session_file(broken_qemu.session) == before,
        session_file(broken_qemu.session))

  # A run that ends before QEMU's spawn ran no guest, however it ended: it
  # ends launch-failed and leaves the session as it found it.
  late = scenario(scratch, "malformed-with-ready")
  launcher = launch(late, emu_mode: "malformed-with-ready")
  check("a malformed report in ready's write gives launch-failed and " \
        "removes the new session",
        launch_failed?(launcher) && !File.exist?(late.session) &&
        temporary_sessions(late.dir).empty?,
        [launcher.result, launcher.stderr])

  gated = scenario(scratch, "gated-ready")
  gate = File.join(gated.dir, "gate")
  waiting = start_launcher(gated.dir, run_arguments(gated),
                           env: { "FAKE_EMU_MODE" => "gated-ready",
                                  "FAKE_EMU_LOG" => gated.emu_log,
                                  "FAKE_EMU_READY_GATE" => gate },
                           run_dir: gated.run_dir)
  begin
    logged = lambda do |key, value|
      emu_log(gated.emu_log).any? { |event| event[key] == value }
    end
    wait_until { logged.call("gate", "waiting") }
    waiting.signal("INT")
    wait_until { logged.call("request", "end") }
    File.write(gate, "")
    wait_until { logged.call("ready", "sent") }
    # The launcher reads the ready within one pass of its loop.
    sleep 0.5
    waiting.signal("INT")
    waiting.wait
  ensure
    waiting.kill_everything
  end
  check("a ready read after a SIGINT, and a second SIGINT before QEMU's " \
        "spawn, give launch-failed and remove the new session",
        launch_failed?(waiting) && !File.exist?(gated.session) &&
        temporary_sessions(gated.dir).empty?,
        [waiting.result, waiting.stderr])

  refused_ready = scenario(scratch, "bad-hash-then-time")
  launch(refused_ready)
  before = session_file(refused_ready.session)
  refused_ready.run_dir = make_run_dir(refused_ready.dir, "run2")
  launcher = launch(refused_ready, blank: false,
                                   emu_mode: "bad-hash-then-time")
  check("a time report in a refused ready's write leaves an existing " \
        "session's file as it was",
        launch_failed?(launcher) &&
        session_file(refused_ready.session) == before,
        [session_file(refused_ready.session), launcher.stderr])

  # Only a run directory the run admitted is the run's: a refused one
  # keeps its files and gets no result.
  refused_dir = scenario(scratch, "refused-run-dir")
  leftovers = { "overlay.qcow2" => "the caller's overlay\n",
                "vmstate" => "the caller's vmstate\n" }
  leftovers.each do |name, text|
    File.write(File.join(refused_dir.run_dir, name), text)
  end
  launcher = launch(refused_dir)
  kept = leftovers.all? do |name, text|
    path = File.join(refused_dir.run_dir, name)
    File.exist?(path) && File.read(path) == text
  end
  check("a run directory refused as not empty keeps its files and gets " \
        "no result",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("is not empty") && kept &&
        !File.exist?(File.join(refused_dir.run_dir, "result")),
        [Dir.children(refused_dir.run_dir), launcher.stderr])

  linked_lock = scenario(scratch, "lock-symlink")
  launch(linked_lock)
  lock_path = File.join(linked_lock.session, "lock")
  File.unlink(lock_path)
  File.symlink("session", lock_path)
  linked_lock.run_dir = make_run_dir(linked_lock.dir, "run2")
  launcher = launch(linked_lock, blank: false)
  check("a session lock that is a symbolic link is refused",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("lock") &&
        launcher.stderr.include?("symbolic link"),
        launcher.stderr)

  # Every way out runs the same finalization: the result, the session
  # left consistent, every child reaped.
  ready_fault = scenario(scratch, "fault-before-ready")
  launcher = launch(ready_fault,
                    env: { "CM2_TEST_RAISE_IN" => "read_reports" })
  check("a launcher error in every read of the reports, before QEMU's " \
        "spawn, gives launch-failed and removes the new session",
        launch_failed?(launcher) && !File.exist?(ready_fault.session) &&
        temporary_sessions(ready_fault.dir).empty? &&
        launcher.recorded_pids.none? { |pid| process_exists?(pid) },
        [launcher.result, launcher.stderr])
  serving_fault = scenario(scratch, "fault-serving",
                           qemu_mode: "until-term")
  launcher = launch(serving_fault,
                    env: { "CM2_TEST_RAISE_AFTER_QEMU" => "read_reports",
                           "CM2_TEST_RAISE_COUNT" => "2" })
  check("a second launcher error while serving still writes the result " \
        "and reaps every child",
        launcher.status.exitstatus == 1 && launcher.result &&
        launcher.recorded_pids.none? { |pid| process_exists?(pid) } &&
        session_state(serving_fault.session) == "running",
        [launcher.result, launcher.stderr])
  finish_fault = scenario(scratch, "fault-in-finish")
  launcher = launch(finish_fault,
                    env: { "CM2_TEST_RAISE_IN" =>
                             "remove_temporary_run_files" })
  check("a launcher error inside the finalization still writes the result " \
        "and records the clock's end, and exits 1",
        launcher.status.exitstatus == 1 &&
        launcher.result&.fetch("end") == "exit" &&
        session_state(finish_fault.session) == "clean" &&
        launcher.stderr.include?("launcher error"),
        [launcher.result, launcher.stderr])

  busy = scenario(scratch, "busy")
  launch(busy)
  File.open(File.join(busy.session, "lock")) do |lock|
    lock.flock(File::LOCK_EX)
    busy.run_dir = make_run_dir(busy.dir, "run2")
    launcher = launch(busy, blank: false)
    check("a second run on a locked session is refused, before a run " \
          "directory is used",
          launcher.status.exitstatus == 1 &&
          launcher.stderr.include?("session is in use") &&
          launcher.result.nil?,
          launcher.stderr)
  end

  backed = scenario(scratch, "backing-file")
  launch(backed)
  disk = File.join(backed.session, "disk.qcow2")
  header = File.binread(disk)
  header[8, 8] = [0x210].pack("Q>")
  header[16, 4] = [0x10].pack("N")
  File.binwrite(disk, header)
  backed.run_dir = make_run_dir(backed.dir, "run2")
  launcher = launch(backed, blank: false)
  check("a session disk whose header names a backing file is refused " \
        "before QEMU opens it",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("names a backing file"),
        launcher.stderr)

  fifo = scenario(scratch, "fifo-session")
  launch(fifo)
  File.unlink(File.join(fifo.session, "session"))
  File.mkfifo(File.join(fifo.session, "session"))
  fifo.run_dir = make_run_dir(fifo.dir, "run2")
  launcher = launch(fifo, blank: false, limit: 20)
  check("a FIFO in place of the session file refuses the launch at once",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("not a regular file"),
        launcher.stderr)

  rundir = scenario(scratch, "run-dir")
  File.write(File.join(rundir.run_dir, "stray"), "x")
  launcher = launch(rundir)
  check("a run directory that is not empty is refused",
        launcher.stderr.include?("is not empty"), launcher.stderr)
  File.unlink(File.join(rundir.run_dir, "stray"))
  File.chmod(0o755, rundir.run_dir)
  launcher = launch(rundir)
  check("a run directory of mode 0755 is refused",
        launcher.stderr.include?("mode 0755"), launcher.stderr)
  check("a refused run directory leaves no session behind",
        !File.exist?(rundir.session))

  existing_blank = scenario(scratch, "blank-twice")
  launch(existing_blank)
  existing_blank.run_dir = make_run_dir(existing_blank.dir, "run2")
  launcher = launch(existing_blank)
  check("-B for a session that exists is refused",
        launcher.stderr.include?("-B is for a new session"), launcher.stderr)

  picture = scenario(scratch, "picture")
  Dir.mkdir(File.join(picture.dir, "sub"))
  launcher = launch(picture, "-G", File.join(picture.dir, "sub", "..",
                                             "final.ppm"))
  serve_args = emu_log(picture.emu_log).find { |event| event["args"] }&.
               fetch("args") || []
  check("-G passes cm2-emu serve the picture's path made absolute",
        launcher.status.exitstatus.zero? &&
        argument_after(serve_args, "-G") ==
        File.join(File.realpath(picture.dir), "final.ppm"),
        [launcher.stderr, serve_args])
  File.write(File.join(picture.dir, "taken.ppm"), "x")
  picture.run_dir = make_run_dir(picture.dir, "run2")
  launcher = launch(picture, "-G", File.join(picture.dir, "taken.ppm"),
                    blank: false)
  check("-G of a path that exists is refused before anything starts",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("picture") &&
        launcher.stderr.include?("already exists") &&
        File.read(File.join(picture.dir, "taken.ppm")) == "x",
        launcher.stderr)

  missing = scenario(scratch, "no-session")
  launcher = launch(missing, blank: false)
  check("a run on a session that does not exist, without -B, is refused",
        launcher.stderr.include?("does not exist") &&
        !File.exist?(missing.session),
        launcher.stderr)

  # ---- cm2-launcher session-import ------------------------------------

  imported = scenario(scratch, "import")
  source = File.join(imported.dir, "source.qcow2")
  launch(imported)
  FileUtils.cp(File.join(imported.session, "disk.qcow2"), source)
  File.chmod(0o444, source)
  source_sha256 = Digest::SHA256.file(source).hexdigest
  source_mtime = File.stat(source).mtime
  target = File.join(imported.dir, "imported")
  clock = EPOCH_S + 172_800
  import = run_import(imported, target, source, clock)
  check("session-import makes a session with the clock given and no image",
        import.status.exitstatus.zero? &&
        Dir.children(target).sort == %w[disk.qcow2 lock session] &&
        session_clock(target) == clock &&
        session_file(target).include?("image-dir none\n"),
        import.stderr)
  check("session-import leaves its source as it was: contents, time and mode",
        Digest::SHA256.file(source).hexdigest == source_sha256 &&
        File.stat(source).mtime == source_mtime &&
        File.stat(source).mode & 0o777 == 0o444)
  imported.session = target
  imported.run_dir = make_run_dir(imported.dir, "run2")
  launcher = launch(imported, blank: false)
  check("a run on an imported session starts at the clock given",
        launcher.status.exitstatus.zero? &&
        launcher.result["clock-base"] == clock.to_s,
        launcher.stderr)

  import = run_import(imported, target, source, clock)
  check("session-import refuses a session that exists",
        import.status.exitstatus == 1 &&
        import.stderr.include?("already exists"),
        import.stderr)
  early_clock = File.join(imported.dir, "early")
  import = run_import(imported, early_clock, source, EPOCH_S - 1)
  check("session-import refuses a clock before the front-end epoch",
        import.status.exitstatus == 1 &&
        import.stderr.include?("before the front-end epoch") &&
        !File.exist?(early_clock),
        import.stderr)
  # A chain: the source names its backing file by an absolute path, and
  # that file names its own by a relative one.
  chain_dir = File.realpath(imported.dir)
  write_layer = lambda do |path, **options|
    FileUtils.mkdir_p(File.dirname(path))
    File.binwrite(path, qcow2_layer(**options))
    path
  end
  base = write_layer.call("#{chain_dir}/b/base.qcow2")
  mid = write_layer.call("#{chain_dir}/a/mid.qcow2",
                         backing: "../b/base.qcow2")
  top = write_layer.call("#{chain_dir}/top.qcow2", backing: mid)
  fingerprints = lambda do
    [top, mid, base].map do |path|
      [Digest::SHA256.file(path).hexdigest, File.stat(path).mtime]
    end
  end
  before_import = fingerprints.call
  chained = File.join(imported.dir, "chained")
  import = run_import(imported, chained, top, clock)
  announced = "cm2-launcher: session-import reads #{top}\n" \
              "cm2-launcher:   backed by #{mid}\n" \
              "cm2-launcher:   backed by #{base}\n"
  check("session-import copies a three-level chain, printing every file " \
        "it reads first",
        import.status.exitstatus.zero? && import.stderr == announced &&
        Dir.children(chained).sort == %w[disk.qcow2 lock session],
        import.stderr)
  check("session-import leaves every file of the chain as it was",
        fingerprints.call == before_import)

  # qemu-img leaves its copy in the drive's cache, so the import flushes
  # it before it writes the session file, and flushes the directory that
  # holds the session once the session has its name.
  flush_log = File.join(imported.dir, "import-flushes.log")
  durable = File.join(imported.dir, "durable")
  import = run_import(imported, durable, top, clock,
                      env: { "CM2_TEST_FLUSH_LOG" => flush_log })
  flushes = File.exist?(flush_log) ? File.readlines(flush_log, chomp: true) : []
  copy_flush = flushes.index { |path| path.end_with?("/disk.qcow2") }
  file_flush = flushes.index do |path|
    File.basename(path).start_with?(".session.")
  end
  check("session-import flushes the copy before it writes the session " \
        "file, and the session's parent directory last",
        import.status.exitstatus.zero? && copy_flush && file_flush &&
        copy_flush < file_flush && flushes.last == imported.dir,
        flushes)

  # A chain the walk refuses is refused before qemu-img runs, so no file
  # past the refused name is opened; the fake qemu-img logs every run.
  img_log = File.join(imported.installation, "qemu-img.log")
  private_file = File.join(chain_dir, "private.txt")
  File.write(private_file, "SECRET-BYTES-FROM-A-PRIVATE-FILE\n" * 8)
  write_layer.call("#{chain_dir}/data/lowest.qcow2", incompatible: 4)
  write_layer.call("#{chain_dir}/data/mid.qcow2", backing: "lowest.qcow2")
  write_layer.call("#{chain_dir}/loop/a.qcow2", backing: "b.qcow2")
  write_layer.call("#{chain_dir}/loop/b.qcow2", backing: "a.qcow2")
  write_layer.call("#{chain_dir}/deep/17.qcow2")
  16.downto(2) do |level|
    write_layer.call("#{chain_dir}/deep/#{level}.qcow2",
                     backing: "#{level + 1}.qcow2")
  end
  {
    "an external data file in its source" =>
      [{ incompatible: 4 }, "level 0 of the chain", "an external data file"],
    "a raw private file as its backing file" =>
      [{ backing: private_file }, "level 1 of the chain, #{private_file}",
       "magic"],
    "a json: backing name" =>
      [{ backing: %(json:{"driver":"file","filename":"#{private_file}"}) },
       "level 0 of the chain", "is a json: name"],
    "a protocol backing name" =>
      [{ backing: "nbd:localhost:10809" }, "level 0 of the chain",
       "protocol prefix \"nbd:\""],
    "an external data file two levels down" =>
      [{ backing: "data/mid.qcow2" }, "level 2 of the chain",
       "an external data file"],
    "a loop" =>
      [{ backing: "loop/a.qcow2" }, "level 3 of the chain",
       "the file of level 1 again"],
    "17 images" =>
      [{ backing: "deep/2.qcow2" }, "level 15 of the chain",
       "at most 16 images"]
  }.each do |what, (options, level, reason)|
    hostile = write_layer.call(File.join(chain_dir, "hostile.qcow2"),
                               **options)
    refused_target = File.join(imported.dir, "refused")
    FileUtils.rm_f(img_log)
    import = run_import(imported, refused_target, hostile, clock)
    check("session-import refuses a chain with #{what}, naming the level, " \
          "before qemu-img runs",
          import.status.exitstatus == 1 &&
          import.stderr.include?(level) && import.stderr.include?(reason) &&
          !import.stderr.include?("reads") && !File.exist?(img_log) &&
          !File.exist?(refused_target) &&
          temporary_sessions(imported.dir).empty?,
          import.stderr)
    File.unlink(hostile)
  end

  # A signal ends an import while qemu-img copies: qemu-img is ended and
  # nothing is left in the session's place.
  File.write(File.join(imported.installation, "share/cm2-qemu/fake-img-mode"),
             "hang\n")
  img_pid_path = File.join(imported.installation, "qemu-img.pid")
  interrupted_target = File.join(imported.dir, "interrupted")
  importing = start_launcher(imported.dir,
                             ["session-import", "-q", imported.installation,
                              "-S", interrupted_target, top, clock.to_s])
  begin
    img_pid = wait_for_pid(img_pid_path)
    importing.signal("INT")
    importing.wait(30)
  ensure
    importing.kill_everything
    Process.kill("KILL", img_pid) if img_pid && process_exists?(img_pid)
  end
  check("a SIGINT during the copy ends qemu-img and the import, leaving " \
        "nothing in the session's place",
        importing.status.exitstatus == 1 &&
        importing.stderr.include?("interrupted by SIGINT") &&
        img_pid && !process_exists?(img_pid) &&
        !File.exist?(interrupted_target) &&
        temporary_sessions(imported.dir).empty?,
        importing.stderr)
  FileUtils.rm_f(img_pid_path)

  # An error no step of the import expects is a launcher error: one line,
  # escaped, exit status 1, and nothing left in the session's place.
  unexpected_target = File.join(imported.dir, "unexpected")
  import = run_import(imported, unexpected_target, top, clock,
                      env: { "CM2_TEST_IMPORT_RAISE_IN" => "copy" })
  prefixed = import.stderr.lines.all? do |line|
    line.start_with?("cm2-launcher: ")
  end
  check("an unexpected error in the import is one launcher error line, " \
        "exit 1, leaving nothing in the session's place",
        import.status.exitstatus == 1 &&
        import.stderr.lines.last&.start_with?("cm2-launcher: launcher " \
                                              "error: Errno::EIO: ") &&
        prefixed &&
        !File.exist?(unexpected_target) &&
        temporary_sessions(imported.dir).empty?,
        import.stderr)

  File.write(File.join(imported.installation, "share/cm2-qemu/fake-img-mode"),
             "fail\n")
  failed = File.join(imported.dir, "failed")
  import = run_import(imported, failed, source, clock)
  check("a failed copy leaves nothing in the session's place",
        import.status.exitstatus == 1 && !File.exist?(failed) &&
        temporary_sessions(imported.dir).empty?,
        import.stderr)
end

finish("test-launcher-run")

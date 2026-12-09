#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of how cm2-launcher run ends against the fakes of launcher-support.rb:
#
# - a first SIGINT sends "end" to the machine and SIGTERM to QEMU, and the
#   run ends interrupted with a clean clock once QEMU's BYE comes;
#   SIGTERM, SIGHUP and SIGQUIT act as SIGINT; SIGUSR1 is ignored with a
#   message;
# - a second SIGINT sends SIGKILL to children that ignore the first;
# - a SIGINT while qemu-img hangs before the loop sends it SIGTERM and
#   ends the run launch-failed, naming the signal, and a second sends
#   SIGKILL to one that ignores SIGTERM;
# - an unexpected exception before QEMU's spawn fails the launch; one
#   after it ends the run through "end" and the loop goes on; a second
#   kills both children and exits 1;
# - a launcher started with SIGCHLD ignored still reaps its children;
# - a launcher killed after a time report leaves that report's mark in the
#   session file, and QEMU, which holds the session's lock as descriptor
#   4, keeps a second run out until it has gone.
#
#     ruby tests/frontend-tools/test-launcher-signals.rb

require_relative "launcher-support"

Case = Struct.new(:dir, :installation, :run_dir, :session, :config, :emu_log)

def new_case(scratch, name, qemu_mode: "until-term", img_mode: nil,
             config_changes: {})
  dir = File.join(scratch, name)
  Dir.mkdir(dir)
  installation = make_installation(File.join(dir, "inst"),
                                   qemu_mode: qemu_mode, img_mode: img_mode)
  config = write_config(File.join(dir, "launcher.conf"), config_changes)
  Case.new(dir, installation, make_run_dir(dir), File.join(dir, "sess"), config,
           File.join(dir, "emu.log"))
end

def start(test_case, emu_mode: "normal", env: {}, blank: true)
  arguments = ["run", *(blank ? ["-B", "64"] : []), "-S", test_case.session,
               "-c", test_case.config, "-q", test_case.installation,
               "-w", test_case.run_dir]
  fake_env = { "FAKE_EMU_MODE" => emu_mode,
               "FAKE_EMU_LOG" => test_case.emu_log }
  start_launcher(test_case.dir, arguments, env: fake_env.merge(env),
                 run_dir: test_case.run_dir)
end

# Wait until the fake QEMU is serving: its HELLO has been accepted, which
# it marks only once it has set how it takes SIGTERM, and it has had time
# for a few yields.
def wait_for_qemu(launcher)
  hello = File.join(launcher.run_dir, "fake-qemu.hello")
  wait_until { File.exist?(hello) } && sleep(0.2)
end

def end_requested?(test_case)
  emu_log(test_case.emu_log).any? { |event| event["request"] == "end" }
end

def kill_pid_file(path)
  return unless File.exist?(path)

  Process.kill("KILL", Integer(File.read(path).strip, 10))
rescue Errno::ESRCH, ArgumentError
  nil
end

Dir.mktmpdir("cm2-ls", SCRATCH_PARENT) do |scratch|
  # ---- The first signal -------------------------------------------------

  %w[INT TERM HUP QUIT].each do |signal|
    test_case = new_case(scratch, "first-#{signal}")
    launcher = start(test_case)
    wait_for_qemu(launcher)
    launcher.signal(signal)
    launcher.wait
    result = launcher.result
    check("a first SIG#{signal} ends the run interrupted, the clock clean " \
          "after QEMU's BYE",
          result &&
          result.values_at("end", "clock-end", "qemu-status") ==
          ["interrupted", "clean", "exit 0"] &&
          result["message"] == "interrupted by SIG#{signal}" &&
          result["final-ns"] != "none",
          [result, launcher.stderr])
    check("a first SIG#{signal} sends end to the machine",
          end_requested?(test_case))
    check("after SIG#{signal} the session's clock ends cleanly",
          session_state(test_case.session) == "clean" &&
          session_clock(test_case.session) < EPOCH_S + 10,
          session_file(test_case.session))
    check("a run interrupted by SIG#{signal} exits 1",
          launcher.status.exitstatus == 1)
  end

  usr1 = new_case(scratch, "usr1")
  launcher = start(usr1)
  wait_for_qemu(launcher)
  launcher.signal("USR1")
  ignored = wait_until(10) { launcher.stderr.include?("SIGUSR1 ignored") }
  sleep 0.3
  alive = launcher.alive? && !end_requested?(usr1)
  launcher.signal("INT")
  launcher.wait
  check("SIGUSR1 is ignored with a message, and the run goes on",
        ignored && alive, launcher.stderr)

  # ---- The second signal --------------------------------------------------

  stubborn = new_case(scratch, "second-INT", qemu_mode: "ignore-term")
  launcher = start(stubborn, emu_mode: "ignore-end")
  wait_for_qemu(launcher)
  launcher.signal("INT")
  sleep 0.5
  children = launcher.recorded_pids
  first_ignored = launcher.alive? && children.size == 2 &&
                  children.all? { |pid| process_exists?(pid) }
  launcher.signal("INT")
  launcher.wait
  result = launcher.result
  check("children that ignore the first SIGINT outlive it", first_ignored,
        children)
  check("a second SIGINT sends SIGKILL to both, and the run ends interrupted",
        result &&
        result.values_at("end", "qemu-status", "machine-status") ==
        ["interrupted", "signal 9", "signal 9"],
        result)
  check("after the kill the clock ends uncleanly, the mark left at B + A",
        result && result["clock-end"] == "unclean" &&
        session_clock(stubborn.session) == EPOCH_S + ALLOWANCE_S)

  # ---- Signals before the loop ----------------------------------------------

  hanging = new_case(scratch, "img-hang", img_mode: "hang")
  launcher = start(hanging)
  img_pid_path = File.join(hanging.installation, "qemu-img.pid")
  img_pid = wait_for_pid(img_pid_path)
  temporary = Dir.children(hanging.dir).grep(/\A\.cm2-session\./)
  check("a session being created is named .cm2-session. and six random " \
        "characters",
        temporary.size == 1 &&
        temporary.first.match?(/\A\.cm2-session\.[A-Za-z0-9]{6}\z/),
        temporary)
  launcher.signal("INT")
  launcher.wait
  result = launcher.result
  check("a SIGINT while qemu-img hangs ends the run launch-failed, naming " \
        "the signal",
        img_pid && result && result["end"] == "launch-failed" &&
        result["message"] == "interrupted by SIGINT" &&
        result["machine-status"] == "none",
        [result, launcher.stderr])
  check("the session the interrupted run was creating is removed",
        Dir.children(hanging.dir).none? do |name|
          name.start_with?(".cm2-session.")
        end &&
        !File.exist?(hanging.session),
        Dir.children(hanging.dir))
  check("the hung qemu-img was ended and reaped",
        img_pid && !process_exists?(img_pid))

  stubborn_img = new_case(scratch, "img-hang-term",
                          img_mode: "hang-ignore-term")
  launcher = start(stubborn_img)
  stubborn_img_pid = File.join(stubborn_img.installation, "qemu-img.pid")
  stubborn_pid = wait_for_pid(stubborn_img_pid)
  launcher.signal("INT")
  sleep 0.5
  outlived = launcher.alive? && stubborn_pid && process_exists?(stubborn_pid)
  launcher.signal("INT")
  launcher.wait
  check("a qemu-img that ignores SIGTERM outlives the first SIGINT and " \
        "dies at the second",
        outlived && launcher.result&.fetch("end") == "launch-failed",
        [launcher.result, launcher.stderr])
  kill_pid_file(File.join(stubborn_img.installation, "qemu-img.pid"))

  # ---- A reaped child gets no signal ------------------------------------

  # The fake QEMU exits after its BYE; the fake machine then stays,
  # ignoring "end". A first SIGINT must send QEMU nothing and a second
  # must kill only the machine.
  reaped = new_case(scratch, "reaped", qemu_mode: "yields 2")
  kill_log = File.join(reaped.dir, "kills")
  launcher = start(reaped, emu_mode: "linger",
                           env: { "CM2_TEST_KILL_LOG" => kill_log })
  bye = wait_until do
    emu_log(reaped.emu_log).any? { |event| event["felink"] == "bye" }
  end
  qemu_pid = launcher.qemu_report&.fetch("pid")
  # QEMU has exited after its BYE; the loop reaps it within a pass.
  qemu_gone = wait_until { qemu_pid && !process_exists?(qemu_pid) }
  sleep 0.3
  launcher.signal("INT")
  sleep 0.5
  launcher.signal("INT")
  launcher.wait
  kills = File.exist?(kill_log) ? File.readlines(kill_log, chomp: true) : []
  machine_pid = launcher.recorded_pids.first
  check("once QEMU has been reaped, the launcher's signals send it nothing",
        bye && qemu_gone &&
        kills.none? { |line| line.end_with?(" #{qemu_pid}") },
        [kills, qemu_pid])
  check("the second SIGINT kills the machine that ignored the first",
        kills == ["KILL #{machine_pid}"] &&
        launcher.result&.fetch("machine-status") == "signal 9",
        [kills, launcher.result])

  # ---- Unexpected exceptions ----------------------------------------------

  early = new_case(scratch, "raise-before-qemu")
  launcher = start(early, env: { "CM2_TEST_RAISE_IN" => "build_vector" })
  launcher.wait
  result = launcher.result
  check("an exception before QEMU's spawn ends the run launch-failed, " \
        "the exception in the message",
        result && result["end"] == "launch-failed" &&
        result["message"]&.include?(
          "launcher error: RuntimeError: injected failure in build_vector"
        ),
        result)
  check("the session that run was creating is removed",
        !File.exist?(early.session))

  # The failures are injected at a time report, once the stream has begun.
  timed = { "frontend.time-report-s" => "frontend.time-report-s 60" }
  one_second = { "FAKE_EMU_QUANTUM_NS" => "1000000000" }
  late = new_case(scratch, "raise-after-qemu", config_changes: timed)
  launcher = start(late, env: one_second.merge(
    "CM2_TEST_RAISE_AFTER_QEMU" => "raise_running_mark"
  ))
  launcher.wait
  result = launcher.result
  check("an exception after QEMU's spawn ends the run through end, and " \
        "the loop goes on",
        result && result["end"] == "interrupted" &&
        result["clock-end"] == "clean" &&
        result["message"]&.include?("injected failure in raise_running_mark") &&
        end_requested?(late),
        [result, launcher.stderr])

  twice = new_case(scratch, "raise-twice", qemu_mode: "ignore-term",
                                           config_changes: timed)
  raise_twice = { "CM2_TEST_RAISE_AFTER_QEMU" => "raise_running_mark",
                  "CM2_TEST_RAISE_COUNT" => "2" }
  launcher = start(twice, emu_mode: "ignore-end",
                          env: one_second.merge(raise_twice))
  launcher.wait
  result = launcher.result
  check("a second exception kills both children, writes the result and " \
        "exits 1",
        launcher.status.exitstatus == 1 && result &&
        result.values_at("qemu-status", "machine-status") ==
        ["signal 9", "signal 9"] &&
        result["message"]&.include?("injected failure"),
        [result, launcher.stderr])

  # ---- A machine that floods the channel ---------------------------------

  # Each pass of the loop reads at most one buffer's worth of reports, so
  # a machine writing time reports nonstop cannot keep a signal waiting:
  # the launcher prints that the signal ended the run within a pass. A
  # pass rewrites the session file once, for the last time report it
  # read, so neither the signal nor the drain of the reports the flood
  # left in the socket waits behind a durable flush per report; a
  # launcher that read until the machine paused would never act at all.
  flooded = new_case(scratch, "flood")
  launcher = start(flooded, emu_mode: "flood")
  begin
    wait_for_qemu(launcher)
    sleep 0.5
    signalled = Process.clock_gettime(Process::CLOCK_MONOTONIC)
    launcher.signal("INT")
    acted = wait_until(30) do
      launcher.stderr.include?("interrupted by SIGINT")
    end
    elapsed = Process.clock_gettime(Process::CLOCK_MONOTONIC) - signalled
    begin
      launcher.wait(30)
    rescue RuntimeError
      # A launcher that never acted on the signal; the check says so.
      nil
    end
  ensure
    launcher.kill_everything
  end
  check("a SIGINT is acted on while the machine floods the channel with " \
        "time reports",
        acted && elapsed < time_bound(30) && end_requested?(flooded) &&
        launcher.result&.fetch("end") == "interrupted",
        [elapsed, launcher.result, launcher.stderr.chars.last(500).join])

  # ---- SIGCHLD ignored by the launcher's parent --------------------------

  ignoring = new_case(scratch, "chld-ignored", qemu_mode: "yields 3")
  stderr_path = File.join(ignoring.dir, "launcher.err")
  arguments = ["run", "-B", "64", "-S", ignoring.session,
               "-c", ignoring.config, "-q", ignoring.installation,
               "-w", ignoring.run_dir]
  pid = Process.spawn({ "CM2_EMU" => FAKE_EMU }, RbConfig.ruby, "-e",
                      "Signal.trap('CHLD', 'IGNORE'); exec(*ARGV)",
                      RbConfig.ruby, LAUNCHER_UNDER_TEST, *arguments,
                      in: File::NULL, out: File::NULL, err: stderr_path)
  launcher = LauncherProcess.new(pid, stderr_path, ignoring.run_dir)
  launcher.wait
  check("a launcher started with SIGCHLD ignored reaps its children and " \
        "ends cleanly",
        launcher.status.exitstatus.zero? &&
        launcher.result&.fetch("qemu-status") == "exit 0",
        launcher.stderr)

  # ---- The launcher's death ----------------------------------------------

  orphan = new_case(scratch, "launcher-killed", config_changes: timed)
  launcher = start(orphan, env: one_second)
  raised_mark = wait_until do
    (session_clock(orphan.session) || 0) > EPOCH_S + ALLOWANCE_S
  end
  launcher.signal("KILL")
  launcher.wait
  mark = session_clock(orphan.session)
  check("a launcher killed after a time report leaves that report's mark",
        raised_mark && mark >= EPOCH_S + 60 + ALLOWANCE_S &&
        session_state(orphan.session) == "running",
        session_file(orphan.session))
  second = new_case(scratch, "launcher-killed-2")
  second.session = orphan.session
  blocked = run_launcher(second.dir,
                         ["run", "-S", orphan.session, "-c", second.config,
                          "-q", second.installation, "-w", second.run_dir],
                         run_dir: second.run_dir)
  check("while the orphaned QEMU lives, it holds the session's lock",
        blocked.stderr.include?("session is in use"), blocked.stderr)
  kill_pid_file(File.join(orphan.run_dir, "qemu.pid"))
  kill_pid_file(File.join(orphan.run_dir, "machine.pid"))
  freed = wait_until do
    File.open(File.join(orphan.session, "lock")) do |lock|
      got = lock.flock(File::LOCK_EX | File::LOCK_NB)
      lock.flock(File::LOCK_UN) if got
      got
    end
  end
  check("the lock is free once the orphaned QEMU has gone", freed)
end

finish("test-launcher-signals")

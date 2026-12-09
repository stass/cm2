#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of the launcher's front-panel part, panel.rb, and of cm2-launcher
# run -P:
#
# - the report's fixed form, line by line, and where the viewer is found;
# - a viewer started directly as the launcher starts it, running the
#   stand-in viewer (fake-panel-viewer.rb) with shortened limits: a valid
#   report; a report that breaks the form while the viewer runs; an exit
#   before the report; silence, bounded by the report limit; a line whose
#   pipe is kept open; a report read only after the limit; a viewer lost
#   during the run, by its own exit or a signal, also one taken just
#   before the launcher's SIGKILL; the end wait, which signals a viewer
#   that does not exit, and a late pass in it; a late report, from which
#   the end wait begins; the descriptors, arguments, environment and
#   process group the viewer gets; and the result's panel word and the
#   closing line in each case;
# - cm2-launcher run -P against the fake cm2-emu and fake QEMU: with the real
#   viewer, panel.url, the page's model and events at the URL, and the
#   result; with the stand-in, a bad report, an early exit acted on once
#   the machine is ready, a machine that fails first (also when the
#   viewer's failure is read before the machine's), silence, a viewer
#   lost during the run, one that does not exit after it, a second
#   SIGINT during the end wait, a viewer whose spawn fails, a machine.err
#   that cannot be opened, the run directory kept for a lost viewer, a
#   failure while the run ends, a report that gates QEMU after ready, and
#   the viewer reaped before or after the machine, each with its message
#   and its result; and -P's operand refusals.
#
# Every stand-in is accounted for, whatever ends the test: the launcher
# logs each child it reaps, and clean_up_children kills only a stand-in
# the launcher left unreaped, never a process ID that may have been
# reused.
#
#     ruby tests/frontend-tools/test-launcher-panel.rb

require_relative "launcher-support"
require "cm2fe/panel"

Panel = Cm2fe::Panel
REPO_DIR = File.realpath(File.expand_path("../..", __dir__))
FAKE_VIEWER = File.expand_path("fake-panel-viewer.rb", __dir__)

# The limits the tests run with. A stand-in that should report gets
# time_bound(5) s, room for a Ruby start on a heavily loaded host, so
# only the tests of the report limit itself depend on it, and they use
# 0.2 s, by which time no stand-in that never reports can have reported.
# The end wait gives 0.1 s before SIGTERM and 0.1 s more before SIGKILL,
# unless a test says otherwise. A test whose stand-in exits by itself at
# the channel's end uses EXIT_LIMITS, whose exit limit is a bound on
# that exit, so the end wait does not signal the stand-in first.
SHORT_LIMITS = Panel::Limits.new(report_s: time_bound(5), exit_s: 0.1,
                                 term_s: 0.1)
REPORT_LIMITS = Panel::Limits.new(report_s: 0.2, exit_s: 0.1, term_s: 0.1)
EXIT_LIMITS = Panel::Limits.new(report_s: time_bound(5),
                                exit_s: time_bound(5), term_s: 1)

# The limits as CM2_TEST_PANEL_LIMITS gives them to the launcher.
def limits_env(limits)
  limits.to_a.join(",")
end

TOKEN = "0123456789abcdef" * 2
GOOD_LINE = "http://127.0.0.1:54321/#{TOKEN}/\n"

def now
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

# A stand-in viewer script at path running steps (fake-panel-viewer.rb).
# It writes its process ID to path + ".pid" first, so a test can find a
# stand-in the launcher left behind.
def write_fake_viewer(path, steps)
  File.write(path, <<~SCRIPT)
    File.write(#{"#{path}.pid".inspect}, Process.pid.to_s)
    $fake_viewer_steps = #{steps.inspect}.freeze
    load #{FAKE_VIEWER.inspect}
  SCRIPT
  path
end

# ---- The report's form ----------------------------------------------------

{
  "the fixed form" => [GOOD_LINE, 0, true],
  "the requested port" => [GOOD_LINE, 54_321, true],
  "port 1" => ["http://127.0.0.1:1/#{TOKEN}/\n", 0, true],
  "port 65535" => ["http://127.0.0.1:65535/#{TOKEN}/\n", 0, true],
  "another port than -P's" => [GOOD_LINE, 8080, false],
  "another host" => ["http://localhost:54321/#{TOKEN}/\n", 0, false],
  "https" => ["https://127.0.0.1:54321/#{TOKEN}/\n", 0, false],
  "port 0" => ["http://127.0.0.1:0/#{TOKEN}/\n", 0, false],
  "a port with a leading zero" => ["http://127.0.0.1:054321/#{TOKEN}/\n", 0,
                                   false],
  "port 65536" => ["http://127.0.0.1:65536/#{TOKEN}/\n", 0, false],
  "a token of 31 digits" => ["http://127.0.0.1:54321/#{TOKEN[1..]}/\n", 0,
                             false],
  "a token of 33 digits" => ["http://127.0.0.1:54321/#{TOKEN}0/\n", 0, false],
  "an uppercase hex digit" => ["http://127.0.0.1:54321/A#{TOKEN[1..]}/\n", 0,
                               false],
  "no trailing slash" => ["http://127.0.0.1:54321/#{TOKEN}\n", 0, false],
  "no line feed" => [GOOD_LINE.chomp, 0, false],
  "a carriage return" => ["#{GOOD_LINE.chomp}\r\n", 0, false],
  "a second line" => ["#{GOOD_LINE}#{GOOD_LINE}", 0, false],
  "a byte after the line" => ["#{GOOD_LINE}x", 0, false],
  "a byte before the line" => [" #{GOOD_LINE}", 0, false],
  "a path after the token" => ["http://127.0.0.1:54321/#{TOKEN}/x\n", 0,
                               false],
  "an empty report" => ["", 0, false]
}.each do |name, (report, port, accepted)|
  result = Panel.accepted_report(report.b, port)
  check("the report form #{accepted ? 'accepts' : 'refuses'} #{name}",
        accepted ? result == report : result.nil?, result.inspect)
end

# ---- Finding the viewer ----------------------------------------------------

programs = Panel.locate
check("the viewer, three.js and the interpreter are found from the tree, " \
      "by real paths",
      programs.viewer == File.join(REPO_DIR, "tools", "panel", "cm2-panel") &&
      programs.threejs_dir == File.join(REPO_DIR, "third_party", "threejs") &&
      programs.ruby == File.realpath(RbConfig.ruby),
      programs.to_h)
refusal = raised(Panel::Refused) { Panel.locate("/nonexistent") }
check("a tree without the viewer is refused before anything starts",
      refusal&.message&.start_with?("cannot find the front-panel viewer"),
      refusal&.message)

# ---- A viewer started directly ---------------------------------------------

# Start the stand-in with steps as Panel::Viewer.start starts the viewer,
# listening at port, with limits. Returns the viewer and the stand-in's
# script.
def start_viewer(scratch, name, steps, port: 0, limits: SHORT_LIMITS)
  script = write_fake_viewer(File.join(scratch, "#{name}.rb"), steps)
  programs = Panel.locate
  programs.viewer = script
  viewer = File.open(File.join(scratch, "#{name}.log"), "w") do |log|
    Panel::Viewer.start(programs, port: port, log: log, limits: limits)
  end
  $direct_viewers << viewer
  [viewer, script]
end

# Every viewer the tests started directly, and every launcher case: the
# children clean_up_children ends, whatever ended the test.
$direct_viewers = []
$launcher_cases = []

# Run the launcher's loop steps for viewer until the block is true, at
# most time_bound(limit) seconds: wait on the report pipe no longer than
# the next deadline, reap, read the report, and, once machine_ended,
# follow the end wait. Returns whether the block became true, and every
# value read_report returned that was not nil.
def drive(viewer, machine_ended: false, limit: 5)
  deadline = now + time_bound(limit)
  returned = []
  until yield
    return [false, returned] if now > deadline

    wait_s = [0.02, viewer.seconds_to_deadline || 0.02].min
    IO.select([viewer.report_io].compact, nil, nil, wait_s)
    viewer.reap
    value = viewer.read_report
    returned << value if value
    viewer.follow_end_wait(machine_ended: machine_ended)
  end
  [true, returned]
end

# ---- cm2-launcher run -P -----------------------------------------------

# One launcher case: a fresh installation, configuration and run
# directory under scratch/name, and the file in which the launcher logs
# each child it reaps.
LauncherCase = Struct.new(:dir, :installation, :config, :run_dir,
                          :emu_log, :viewer_script, :reap_log)

def launcher_case(scratch, name, qemu_mode: "yields 3", viewer_steps: nil)
  dir = File.join(scratch, name)
  Dir.mkdir(dir)
  installation = make_installation(File.join(dir, "inst"),
                                   qemu_mode: qemu_mode)
  config = write_config(File.join(dir, "launcher.conf"))
  script = viewer_steps &&
           write_fake_viewer(File.join(dir, "viewer.rb"), viewer_steps)
  lcase = LauncherCase.new(dir, installation, config, make_run_dir(dir),
                           File.join(dir, "emu.log"), script,
                           File.join(dir, "reaped"))
  $launcher_cases << lcase
  lcase
end

# The process IDs the launcher of lcase reaped, in the order reaped.
def reaped_pids(lcase)
  return [] unless File.exist?(lcase.reap_log)

  File.readlines(lcase.reap_log).map { |line| Integer(line, 10) }
end

# Whether the launcher of lcase left its stand-in unreaped: it exited, or
# was killed, without reaping it. A stand-in the launcher reaped is never
# signalled, since another process may hold its ID by now. One it left
# is killed if it still runs, which the stand-in's command line, naming
# its own script, shows; a process that only took its ID is left alone.
def stand_in_left?(lcase)
  pid = pid_in("#{lcase.viewer_script}.pid")
  return false if pid.nil? || reaped_pids(lcase).include?(pid)

  command = IO.popen(["ps", "-o", "command=", "-p", pid.to_s],
                     err: File::NULL, &:read)
  Process.kill("KILL", pid) if command.include?(lcase.viewer_script)
  true
rescue Errno::ESRCH
  true
end

# End every child the tests left, on every way out of the test: the
# direct viewers, which are this process's own children, killed and
# reaped unless reaped already; and the launchers' stand-ins, as
# stand_in_left? decides.
def clean_up_children
  $direct_viewers.each { |viewer| viewer.kill_and_reap(:startup) }
  $launcher_cases.each do |lcase|
    stand_in_left?(lcase) if lcase.viewer_script
  end
end

def launcher_arguments(lcase, *extra)
  ["run", "-B", "64", "-S", File.join(lcase.dir, "sess"),
   "-c", lcase.config, "-q", lcase.installation, "-w", lcase.run_dir,
   *extra]
end

# The launcher's environment for lcase: the fake machine in emu_mode and,
# with a stand-in, the stand-in and limits, the short ones by default. The
# real viewer keeps the real limits, since it serves 1 s past its
# channel's end before it exits.
def launcher_env(lcase, emu_mode, limits: SHORT_LIMITS)
  env = { "FAKE_EMU_MODE" => emu_mode, "FAKE_EMU_LOG" => lcase.emu_log,
          "CM2_TEST_KILL_LOG" => File.join(lcase.dir, "kills"),
          "CM2_TEST_REAP_LOG" => lcase.reap_log }
  if lcase.viewer_script
    env["CM2_TEST_PANEL_VIEWER"] = lcase.viewer_script
    env["CM2_TEST_PANEL_LIMITS"] = limits_env(limits)
  end
  env
end

# Run cm2-launcher run for lcase with extra arguments, at most limit
# seconds; env adds to launcher_env's. A launcher that outlives the limit
# is killed, with the children its run directory names, so the case's
# check fails instead of the test; clean_up_children ends a stand-in it left.
def run_panel_case(lcase, *extra, emu_mode: "normal",
                   limits: SHORT_LIMITS, env: {}, limit: RUN_LIMIT_S)
  launcher = start_launcher(lcase.dir, launcher_arguments(lcase, *extra),
                            env: launcher_env(lcase, emu_mode,
                                              limits: limits).merge(env),
                            run_dir: lcase.run_dir)
  begin
    launcher.wait(limit)
  rescue LauncherTimeout
    nil
  end
  launcher
end

# Whether the launcher exited, within its limit, with status.
def exited_with?(launcher, status)
  launcher.status&.exited? && launcher.status.exitstatus == status
end

# Send an HTTP/1.1 GET for path to 127.0.0.1:port and read the answer
# until the server closes the connection or until stop matches, within
# limit seconds. Returns the bytes read.
def http_get(port, path, stop: nil, limit: 10)
  socket = TCPSocket.new("127.0.0.1", port)
  socket.write("GET #{path} HTTP/1.1\r\nHost: 127.0.0.1:#{port}\r\n\r\n")
  # Without stop, a pattern that never matches: read to the close.
  read_until(socket, stop || /(?!)/, limit)
ensure
  socket&.close
end

# The 1,200 bytes of a header and a HELLO, which the stand-in only counts.
STAND_IN_HELLO = ("\0" * 1200).b

scratch = Dir.mktmpdir("cm2-lp", SCRATCH_PARENT)
begin
  # A valid report, and an exit 0 at the channel's end of file.
  viewer, = start_viewer(scratch, "valid", %w[hello url close eof])
  viewer.machine_end.write(STAND_IN_HELLO)
  decided, returned = drive(viewer) { !viewer.report_io }
  check("a valid report is accepted, and read_report says so once",
        decided && viewer.accepted? && returned == [:accepted] &&
        viewer.report == GOOD_LINE,
        [decided, returned, viewer.report])
  viewer.close_machine_end
  ended, = drive(viewer, machine_ended: true) { !viewer.running? }
  check("a viewer that exits 0 at the channel's end reads panel ok, and " \
        "has no closing line",
        ended && viewer.outcome == "ok" && viewer.closing_line.nil?,
        [ended, viewer.status, viewer.closing_line])

  # A report that breaks the form while the viewer runs: each is decided
  # without waiting for the limit, and the viewer killed.
  {
    "a line naming another host" =>
      ["write #{"http://localhost:54321/#{TOKEN}/\n".to_json}", "close"],
    "no line feed" => ["write #{GOOD_LINE.chomp.to_json}", "close"],
    "a second line" => ["url", "url", "close"],
    "a byte after the line" => ["url", 'write "x"'],
    "129 bytes" => ["write #{('x' * 129).to_json}"],
    "a line naming another port than -P's" => ["url 8081", "close"]
  }.each do |name, steps|
    viewer, = start_viewer(scratch, "bad", steps + ["hang"], port: 54_321)
    started = now
    decided, = drive(viewer) { viewer.report_failed? }
    decided_s = now - started
    message = viewer.stop_failed_start
    check("a report with #{name} fails, the viewer killed: did not report " \
          "its URL, panel killed",
          decided && message ==
            "panel: viewer did not report its URL; see panel.log" &&
          viewer.outcome == "killed" && !viewer.running? &&
          viewer.closing_line.nil?,
          [decided, message, viewer.status])
    check("a report with #{name} is decided without waiting for the " \
          "report limit", decided_s < SHORT_LIMITS.report_s, decided_s)
  end
  check("a failed start's message is given once",
        viewer.stop_failed_start.nil?)

  # An exit before the report, with or without part of a line.
  {
    "at once" => ["exit 1"],
    "after part of a line" => ['write "http://127.0"', "exit 1"]
  }.each do |name, steps|
    viewer, = start_viewer(scratch, "early", steps)
    decided, = drive(viewer) { viewer.report_failed? && !viewer.running? }
    message = viewer.stop_failed_start
    check("a viewer that exits #{name} with status 1: exited during startup " \
          "with status 1, panel lost",
          decided && message == "panel: viewer exited during startup with " \
                                "status 1; see panel.log" &&
          viewer.outcome == "lost",
          [decided, message, viewer.status])
  end

  # Silence, and a line whose pipe is kept open: the report limit, not an
  # unbounded wait, decides.
  { "never writes" => ["hang"],
    "writes the line and keeps descriptor 4 open" => %w[url hang] }
    .each do |name, steps|
    started = now
    viewer, = start_viewer(scratch, "silent", steps, limits: REPORT_LIMITS)
    decided, = drive(viewer) { viewer.report_failed? }
    decided_s = now - started
    message = viewer.stop_failed_start
    check("a viewer that #{name} fails at the report limit, and is killed: " \
          "not ready within 0.2 s, panel killed",
          decided && decided_s >= REPORT_LIMITS.report_s &&
          message == "panel: viewer not ready within 0.2 s" &&
          viewer.outcome == "killed" && !viewer.running?,
          [decided, decided_s, message, viewer.status])
  end

  # A viewer that another's SIGTERM has ended, but that the launcher has
  # not reaped when it sends its SIGKILL: the SIGKILL goes out, to a
  # process that has already exited, and the reaped status names the
  # SIGTERM, so the viewer ended by itself.
  # The SIGTERM goes out once the stand-in sleeps in its last step, which
  # Ruby leaves by dying of the signal; earlier, during Ruby's own start,
  # it can end with status 1 instead.
  hanging_path = File.join(scratch, "foreign.hanging")
  viewer, = start_viewer(scratch, "foreign", ["record #{hanging_path}", "hang"])
  hanging = wait_until(10) { File.size?(hanging_path) }
  sleep 0.1
  Process.kill("TERM", viewer.pid)
  # The pipe's end of file shows that the stand-in has exited; nothing
  # here reaps it.
  wait_until(10) do
    IO.select([viewer.report_io], nil, nil, 0.05)
    viewer.read_report
    viewer.report_failed?
  end
  message = viewer.stop_failed_start
  check("a viewer killed by another's signal before the launcher's SIGKILL " \
        "reads panel lost, and its message names that signal",
        hanging &&
        message == "panel: viewer was killed by signal 15 during startup; " \
                   "see panel.log" &&
        viewer.outcome == "lost",
        [message, viewer.status])

  # A viewer lost during the run, by its own exit or by a signal the
  # launcher did not send.
  viewer, = start_viewer(scratch, "lost", ["url", "close", "sleep 0.05",
                                           "exit 1"])
  drive(viewer) { !viewer.running? }
  check("a viewer that exits 1 after its report reads panel lost, and its " \
        "closing line gives the status",
        viewer.accepted? && viewer.outcome == "lost" &&
        viewer.closing_line ==
          "panel: viewer exited with status 1; see panel.log",
        [viewer.status, viewer.closing_line])

  viewer, = start_viewer(scratch, "shot", %w[url close hang])
  drive(viewer) { viewer.accepted? }
  Process.kill("KILL", viewer.pid)
  drive(viewer) { !viewer.running? }
  check("a viewer that a signal from elsewhere kills reads panel lost, and " \
        "its closing line gives the signal",
        viewer.outcome == "lost" &&
        viewer.closing_line ==
          "panel: viewer killed by signal 9; see panel.log",
        [viewer.status, viewer.closing_line])

  # The end wait: SIGTERM after the exit limit, SIGKILL after the term
  # limit more, for a viewer that ignores both its end of file and
  # SIGTERM.
  viewer, = start_viewer(scratch, "stubborn",
                         %w[ignore-term url close eof hang])
  drive(viewer) { viewer.accepted? }
  viewer.close_machine_end
  started = now
  ended, = drive(viewer, machine_ended: true) { !viewer.running? }
  ended_s = now - started
  check("a viewer that ignores its end of file and SIGTERM is killed after " \
        "both limits: panel killed, and it did not exit after the run",
        ended && ended_s >= SHORT_LIMITS.exit_s + SHORT_LIMITS.term_s &&
        viewer.status.termsig == 9 && viewer.outcome == "killed" &&
        viewer.closing_line ==
          "panel: viewer did not exit after the run; see panel.log",
        [ended, ended_s, viewer.status, viewer.closing_line])

  viewer, = start_viewer(scratch, "end-1", ["url", "close", "eof", "exit 1"])
  drive(viewer) { viewer.accepted? }
  viewer.close_machine_end
  drive(viewer, machine_ended: true) { !viewer.running? }
  check("a viewer that exits 1 at the channel's end reads panel lost",
        viewer.outcome == "lost" && viewer.status.exitstatus == 1,
        viewer.status)

  # A pass that comes late in the end wait, after both limits have passed
  # since the wait's start: it sends SIGTERM only, and SIGKILL comes the
  # term limit after SIGTERM went out, not at once.
  late_pass_limits = Panel::Limits.new(report_s: time_bound(5), exit_s: 0.1,
                                       term_s: 0.5)
  viewer, = start_viewer(scratch, "late-pass",
                         %w[ignore-term url close eof hang],
                         limits: late_pass_limits)
  drive(viewer) { viewer.accepted? }
  viewer.close_machine_end
  viewer.follow_end_wait(machine_ended: true)
  sleep 0.8
  viewer.follow_end_wait(machine_ended: true)
  term_sent = now
  sleep 0.1
  viewer.reap
  alive_after_term = viewer.running?
  kill_due_s = viewer.seconds_to_deadline
  drive(viewer, machine_ended: true) { !viewer.running? }
  killed_after_s = now - term_sent
  check("a late pass in the end wait sends SIGTERM alone, and SIGKILL the " \
        "term limit after it",
        alive_after_term && kill_due_s && kill_due_s > 0.2 &&
        killed_after_s >= late_pass_limits.term_s &&
        viewer.status.termsig == 9 && viewer.outcome == "killed",
        [alive_after_term, kill_due_s, killed_after_s, viewer.status])

  # A report already in the pipe when a late pass reads it, after the
  # report limit: refused, not accepted, whenever the viewer wrote it.
  report_late_limits = Panel::Limits.new(report_s: 0.3, exit_s: 0.1,
                                         term_s: 0.1)
  viewer, = start_viewer(scratch, "read-late", %w[url close hang],
                         limits: report_late_limits)
  in_pipe = IO.select([viewer.report_io], nil, nil, time_bound(5))
  sleep 0.4
  returned = viewer.read_report
  message = viewer.stop_failed_start
  check("a report the launcher reads only after the report limit is " \
        "refused: not ready within 0.3 s",
        in_pipe && returned.nil? && !viewer.accepted? &&
        message == "panel: viewer not ready within 0.3 s",
        [in_pipe, returned, message])

  # A late report: the machine has ended before the viewer reports, 1.2 s
  # after its start, and the viewer exits 0 0.2 s after its report, with
  # an exit limit of 1 s. Had the end wait begun at the machine's end,
  # SIGTERM would have gone out at the report, the limit having passed.
  late_limits = Panel::Limits.new(report_s: time_bound(5), exit_s: 1,
                                  term_s: 1)
  viewer, = start_viewer(scratch, "late", ["sleep 1.2", "url", "close",
                                           "sleep 0.2", "exit 0"],
                         limits: late_limits)
  viewer.close_machine_end
  drive(viewer, machine_ended: true) { !viewer.running? }
  check("a report after the machine's end is accepted, and the end wait " \
        "begins at the report: panel ok",
        viewer.accepted? && viewer.outcome == "ok", viewer.status)

  # What the viewer gets.
  facts_path = File.join(scratch, "spawn.json")
  viewer, = start_viewer(scratch, "spawn", ["record #{facts_path}", "url",
                                            "close", "eof"])
  drive(viewer) { viewer.accepted? }
  viewer.close_machine_end
  drive(viewer, machine_ended: true) { !viewer.running? }
  facts = File.exist?(facts_path) ? JSON.parse(File.read(facts_path)) : {}
  check("the viewer gets exactly descriptors 0 to 4: /dev/null, its log " \
        "twice, a socket and a pipe",
        facts["descriptors"] == [[0, "characterSpecial"], [1, "file"],
                                 [2, "file"], [3, "socket"], [4, "pipe"]],
        facts["descriptors"])
  check("the viewer's arguments are the fixed vector, with no token",
        facts["argv"] == ["--channel-fd", "3", "--report-fd", "4",
                          "--port", "0", "--threejs-dir",
                          File.realpath(File.join(REPO_DIR, "third_party",
                                                  "threejs"))],
        facts["argv"])
  # macOS's CoreFoundation adds __CF_USER_TEXT_ENCODING inside the child
  # itself, so it is no variable the launcher passed.
  env = facts.fetch("env", {}).reject do |key, _|
    key == "__CF_USER_TEXT_ENCODING"
  end
  check("the viewer's environment is exactly LC_ALL=C",
        env == { "LC_ALL" => "C" }, env)
  check("the viewer leads a process group of its own", facts["group_leader"])

  # The real viewer: -P 0 -R, with a QEMU that runs until SIGTERM, so the
  # page can be fetched while the run goes on. The report limit and the
  # wait for panel.url are bounds on the launcher's and the viewer's
  # starts, which together took over 20 s at a load average near 150;
  # the exit limit is the viewer's 1 s linger after the channel's end
  # plus a bound on its exit.
  lcase = launcher_case(scratch, "real", qemu_mode: "until-term")
  real_limits = Panel::Limits.new(report_s: time_bound(6),
                                  exit_s: 1 + time_bound(1), term_s: 2)
  launcher = start_launcher(lcase.dir, launcher_arguments(lcase, "-P", "0",
                                                          "-R"),
                            env: launcher_env(lcase, "normal").merge(
                              "CM2_TEST_PANEL_LIMITS" => limits_env(real_limits)
                            ),
                            run_dir: lcase.run_dir)
  url_path = File.join(lcase.run_dir, "panel.url")
  wait_until(9) { File.exist?(url_path) && File.size(url_path).positive? }
  url = File.exist?(url_path) ? File.read(url_path) : ""
  match = url.match(%r{\Ahttp://127\.0\.0\.1:(\d+)/([0-9a-f]{32})/\n\z})
  check("cm2-launcher run -P 0 writes panel.url, mode 0600, with the " \
        "viewer's line",
        match && (File.stat(url_path).mode & 0o777) == 0o600, url.inspect)
  if match
    port = Integer(match[1], 10)
    token = match[2]
    model_answer = http_get(port, "/#{token}/model.json")
    model_json = model_answer.split("\r\n\r\n", 2)[1]
    model = begin
      JSON.parse(model_json.to_s)
    rescue JSON::ParserError
      nil
    end
    check("the viewer serves model.json at the URL, with the HELLO the " \
          "machine wrote: the configuration's machine, paced",
          model_answer.start_with?("HTTP/1.1 200") && model &&
          model["machine"].values_at("model", "processors", "chip",
                                     "paced") ==
            ["cm-2", 8192, "beta", true],
          model_answer[0, 300])
    events = http_get(port, "/#{token}/events", stop: /event: state\n/)
    check("the viewer's event stream at the URL gives the machine's state",
          events.include?("event: state\ndata: {\"state\":\"running\""),
          events[0, 300])
  end
  wait_until(60) { File.exist?(File.join(lcase.run_dir, "fake-qemu.hello")) }
  launcher.signal("INT")
  launcher.wait
  result = launcher.result
  check("the run with the real viewer ends interrupted, with panel ok",
        result && result.values_at("end", "panel") == %w[interrupted ok],
        [result, launcher.stderr])
  stderr = launcher.stderr
  check("the launcher prints the URL before QEMU starts",
        match && stderr.include?("cm2-launcher: panel at #{url.chomp}\n") &&
        stderr.index("cm2-launcher: panel at") <
          stderr.index("QEMU waits for a console client").to_i,
        stderr)
  serve_event = emu_log(lcase.emu_log).find { |event| event["args"] }
  serve_args = serve_event ? serve_event["args"] : []
  machine_fds = serve_event ? serve_event["descriptors"] : []
  check("cm2-emu gets -R and -P 5, and descriptors 0 to 5",
        serve_args.include?("-R") &&
        serve_args.each_cons(2).include?(["-P", "5"]) &&
        machine_fds.map(&:first) == [0, 1, 2, 3, 4, 5],
        [serve_args, machine_fds])
  check("the viewer's own output is in panel.log, and the run's end " \
        "prints no viewer line",
        File.exist?(File.join(lcase.run_dir, "panel.log")) &&
        !stderr.include?("cm2-launcher: panel: "),
        stderr)

  # A bad report: the run fails before QEMU, the machine is sent "end",
  # the viewer is killed.
  lcase = launcher_case(scratch, "bad-report",
                        viewer_steps: ["hello", 'write "garbage\n"', "close",
                                       "eof"])
  launcher = run_panel_case(lcase, "-P", "0")
  result = launcher.result
  requests = emu_log(lcase.emu_log).filter_map { |event| event["request"] }
  check("a bad report fails the launch: did not report its URL, panel " \
        "killed, QEMU never started, end sent to the machine",
        launcher.status.exitstatus == 1 && result &&
        result.values_at("end", "message", "panel", "qemu-status") ==
          ["launch-failed",
           "panel: viewer did not report its URL; see panel.log",
           "killed", "none"] &&
        !File.exist?(File.join(lcase.run_dir, "fake-qemu.report")) &&
        requests.include?("end") &&
        launcher.stderr.include?("cm2-launcher: panel: viewer did not " \
                                 "report its URL"),
        [result, requests, launcher.stderr])
  check("no panel.url after a bad report",
        !File.exist?(File.join(lcase.run_dir, "panel.url")))
  check("no stand-in outlives a run whose report failed",
        !stand_in_left?(lcase))

  # An exit before the report, while the machine has not yet reported
  # ready: the launcher has reaped the viewer, and acts on its failure
  # once ready comes.
  lcase = launcher_case(scratch, "early-exit", viewer_steps: ["exit 1"])
  gate = File.join(lcase.dir, "gate")
  launcher = start_launcher(lcase.dir, launcher_arguments(lcase, "-P", "0"),
                            env: launcher_env(lcase, "gated-ready").merge(
                              "FAKE_EMU_READY_GATE" => gate
                            ),
                            run_dir: lcase.run_dir)
  pid_path = "#{lcase.viewer_script}.pid"
  viewer_reaped = wait_until(60) do
    viewer_pid = pid_in(pid_path)
    viewer_pid && !process_exists?(viewer_pid)
  end
  sleep 0.2
  File.write(gate, "")
  timeout = raised(LauncherTimeout) { launcher.wait(60) }
  result = launcher.result
  check("a viewer that exits at once fails the launch once the machine is " \
        "ready: exited during startup with status 1, panel lost",
        viewer_reaped && timeout.nil? && result &&
        result.values_at("end", "message", "panel", "qemu-status") ==
          ["launch-failed", "panel: viewer exited during startup with " \
                            "status 1; see panel.log", "lost", "none"],
        [viewer_reaped, result, launcher.stderr])

  # The machine fails first, without HELLO; the stand-in then exits 1 for
  # want of it, but the run's failure is the machine's: also when the
  # machine closes the panel channel 0.3 s before its exit, so that the
  # viewer's exit and the pipe's end of file come before the control
  # channel's end.
  { "fail-before-ready" => "a machine that fails before ready",
    "fail-before-ready-late" => "a machine that fails before ready after " \
                                "its viewer" }.each do |emu_mode, name|
    lcase = launcher_case(scratch, emu_mode, viewer_steps: ["hello"])
    launcher = run_panel_case(lcase, "-P", "0", emu_mode: emu_mode)
    result = launcher.result
    check("#{name} gives the run its failure: panel lost",
          result && result["end"] == "launch-failed" &&
          result["message"].start_with?("the machine ended before it was " \
                                        "ready") &&
          result["panel"] == "lost" &&
          !launcher.stderr.include?("viewer exited during startup"),
          [result, launcher.stderr])
    check("no stand-in outlives #{name}",
          !stand_in_left?(lcase))
  end

  # Silence: the report limit ends the wait.
  lcase = launcher_case(scratch, "silent", viewer_steps: ["hang"])
  launcher = run_panel_case(lcase, "-P", "0", limits: REPORT_LIMITS)
  result = launcher.result
  check("a viewer that never reports fails the launch at the report " \
        "limit: not ready within 0.2 s, panel killed",
        result &&
        result.values_at("end", "message", "panel") ==
          ["launch-failed", "panel: viewer not ready within 0.2 s",
           "killed"],
        [result, launcher.stderr])
  check("no stand-in outlives a silent one's run",
        !stand_in_left?(lcase))

  # A viewer lost during the run: the run goes on, and the line comes once
  # every child has been reaped.
  lcase = launcher_case(scratch, "lost",
                        viewer_steps: ["hello", "url", "close", "exit 1"])
  launcher = run_panel_case(lcase, "-P", "0", limits: EXIT_LIMITS)
  result = launcher.result
  check("a viewer lost during the run leaves the run's end alone, reads " \
        "panel lost, and gets its line",
        result && result.values_at("end", "panel") == %w[exit lost] &&
        launcher.stderr.include?(
          "cm2-launcher: panel: viewer exited with status 1; see panel.log\n"
        ),
        [result, launcher.stderr])

  # A viewer that does not exit after the run: SIGTERM, then SIGKILL.
  facts_path = File.join(scratch, "launcher-spawn.json")
  lcase = launcher_case(scratch, "stubborn",
                        viewer_steps: ["ignore-term", "record #{facts_path}",
                                       "hello", "url", "close", "eof", "hang"])
  launcher = run_panel_case(lcase, "-P", "0")
  result = launcher.result
  viewer_pid = pid_in("#{lcase.viewer_script}.pid")
  kills_path = File.join(lcase.dir, "kills")
  kills = File.exist?(kills_path) ? File.readlines(kills_path, chomp: true) : []
  check("a viewer that does not exit after the run gets SIGTERM, then " \
        "SIGKILL: panel killed, and its line",
        viewer_pid && result &&
        result.values_at("end", "panel") == %w[exit killed] &&
        kills.select { |line| line.end_with?(" #{viewer_pid}") } ==
          ["TERM #{viewer_pid}", "KILL #{viewer_pid}"] &&
        launcher.stderr.include?("cm2-launcher: panel: viewer did not exit " \
                                 "after the " \
                                 "run; see panel.log\n"),
        [result, kills, launcher.stderr])
  facts = File.exist?(facts_path) ? JSON.parse(File.read(facts_path)) : {}
  check("the launcher's viewer gets descriptors 0 to 4, with panel.log as " \
        "1 and 2",
        facts["descriptors"]&.map(&:first) == [0, 1, 2, 3, 4] &&
        File.exist?(File.join(lcase.run_dir, "panel.log")),
        facts["descriptors"])

  # A second SIGINT during the end wait, here time_bound(5) s before
  # SIGTERM: SIGKILL to the viewer at once, well before the exit limit.
  lcase = launcher_case(scratch, "escalated", qemu_mode: "until-term",
                        viewer_steps: ["ignore-term", "hello", "url", "close",
                                       "eof", "hang"])
  launcher = start_launcher(lcase.dir, launcher_arguments(lcase, "-P", "0"),
                            env: launcher_env(lcase, "normal",
                                              limits: EXIT_LIMITS),
                            run_dir: lcase.run_dir)
  wait_until(60) { File.exist?(File.join(lcase.run_dir, "fake-qemu.hello")) }
  machine_pid = wait_for_pid(File.join(lcase.run_dir, "machine.pid"), 60)
  launcher.signal("INT")
  # The machine is the launcher's child, so it exists until the launcher
  # reaps it, which starts the end wait.
  machine_reaped = machine_pid &&
                   wait_until(60) { !process_exists?(machine_pid) }
  launcher.signal("INT")
  started = now
  launcher.wait
  ended_s = now - started
  result = launcher.result
  viewer_pid = pid_in("#{lcase.viewer_script}.pid")
  kills_path = File.join(lcase.dir, "kills")
  kills = File.exist?(kills_path) ? File.readlines(kills_path, chomp: true) : []
  check("a second SIGINT during the end wait sends the viewer SIGKILL at " \
        "once: panel killed",
        machine_reaped && viewer_pid && ended_s < time_bound(3) && result &&
        result["panel"] == "killed" &&
        kills.select { |line| line.end_with?(" #{viewer_pid}") } ==
          ["KILL #{viewer_pid}"],
        [machine_reaped, ended_s, result, kills])

  # A step between the channels and the machine's spawn that fails, here
  # the viewer's spawn: the machine's ends of the channels are closed all
  # the same, so the run ends at once rather than waiting for a machine
  # that never ran.
  lcase = launcher_case(scratch, "viewer-spawn-fails")
  launcher = run_panel_case(lcase, "-P", "0", limit: 60,
                                              env: { "CM2_TEST_RAISE_IN" =>
                                                     "spawn_viewer" })
  result = launcher.result
  check("a viewer whose spawn fails ends the launch at once: exit 1, " \
        "launch-failed, panel none",
        exited_with?(launcher, 1) && result &&
        result.values_at("end", "panel", "machine-status") ==
          %w[launch-failed none none],
        [launcher.status, result, launcher.stderr])

  # A machine.err that cannot be opened: no machine runs, the viewer reads
  # end of file before HELLO at once and exits, and is reaped.
  lcase = launcher_case(scratch, "machine-err-fails", viewer_steps: ["hello"])
  launcher = run_panel_case(lcase, "-P", "0", limit: 60,
                                              env: { "CM2_TEST_CREATE_FAILS" =>
                                                     "machine.err" })
  result = launcher.result
  check("a machine.err that cannot be opened fails the launch; the viewer " \
        "reads end of file at once and is reaped: panel lost",
        exited_with?(launcher, 1) && result &&
        result.values_at("end", "panel", "machine-status") ==
          %w[launch-failed lost none] &&
        result["message"].include?("machine.err"),
        [launcher.status, result, launcher.stderr])
  check("no stand-in outlives a machine that never ran",
        !stand_in_left?(lcase))

  # A run directory the launcher makes is kept when the viewer was lost,
  # since the viewer's line points at its panel.log, and removed after a
  # clean run whose viewer exited 0.
  { "lost" => ["hello", "url", "close", "exit 1"],
    "ok" => %w[hello url close eof] }.each do |outcome, steps|
    lcase = launcher_case(scratch, "own-dir-#{outcome}", viewer_steps: steps)
    tmpdir = File.join(lcase.dir, "tmp")
    Dir.mkdir(tmpdir, 0o700)
    arguments = ["run", "-B", "64", "-S", File.join(lcase.dir, "sess"),
                 "-c", lcase.config, "-q", lcase.installation, "-P", "0"]
    launcher = run_launcher(lcase.dir, arguments,
                            env: launcher_env(lcase, "normal",
                                              limits: EXIT_LIMITS).merge(
                                                "TMPDIR" => tmpdir
                                              ))
    left = Dir.children(tmpdir)
    kept_log = left.size == 1 &&
               File.exist?(File.join(tmpdir, left[0], "panel.log"))
    expected = outcome == "lost" ? kept_log : left.empty?
    check("a run directory the launcher made is " \
          "#{outcome == 'lost' ? 'kept, with panel.log' : 'removed'} after a " \
          "clean run whose viewer reads panel #{outcome}",
          exited_with?(launcher, 0) && expected,
          [launcher.status, left, launcher.stderr])
  end

  # A viewer that fails while the run is already ending, here after a
  # SIGINT before the machine's "ready": the run keeps its own cause, and
  # the viewer's message comes once every child has been reaped.
  lcase = launcher_case(scratch, "failed-while-ending",
                        viewer_steps: ["exit 1"])
  gate = File.join(lcase.dir, "gate")
  launcher = start_launcher(lcase.dir, launcher_arguments(lcase, "-P", "0"),
                            env: launcher_env(lcase, "gated-ready").merge(
                              "FAKE_EMU_READY_GATE" => gate
                            ),
                            run_dir: lcase.run_dir)
  waiting = wait_until(60) do
    emu_log(lcase.emu_log).any? { |event| event["gate"] == "waiting" }
  end
  launcher.signal("INT")
  wait_until(60) { launcher.stderr.include?("interrupted by SIGINT") }
  File.write(gate, "")
  timeout = raised(LauncherTimeout) { launcher.wait(60) }
  result = launcher.result
  check("a viewer that fails while the run is ending leaves the run's " \
        "cause, and its message comes at the end",
        waiting && timeout.nil? && result &&
        result.values_at("end", "message", "panel") ==
          ["launch-failed", "interrupted by SIGINT", "lost"] &&
        launcher.stderr.include?("cm2-launcher: panel: viewer exited " \
                                 "during startup " \
                                 "with status 1; see panel.log\n"),
        [result, launcher.stderr])

  # QEMU waits for the viewer's report even when "ready" has come first:
  # the stand-in reports 0.5 s after HELLO.
  lcase = launcher_case(scratch, "late-report",
                        viewer_steps: ["hello", "sleep 0.5", "url", "close",
                                       "eof"])
  launcher = run_panel_case(lcase, "-P", "0", limits: EXIT_LIMITS)
  stderr = launcher.stderr
  url_at = stderr.index("cm2-launcher: panel at")
  qemu_at = stderr.index("cm2-launcher: QEMU waits for a console client")
  check("a report that comes after ready still comes before QEMU starts",
        exited_with?(launcher, 0) && url_at && qemu_at && url_at < qemu_at &&
        launcher.result&.fetch("panel") == "ok",
        stderr)

  # The viewer reaped before or after the machine: panel ok either way.
  # Each order is forced by a gate the test opens once the launcher's reap
  # log shows the first child reaped: the fake machine that closes the
  # panel channel first ends its control channel only at its gate, and
  # the stand-in that lingers exits only at its own.
  %w[before after].each do |order|
    gate = File.join(scratch, "gate-#{order}")
    steps = %w[hello url close eof]
    steps += ["wait-for #{gate}"] if order == "after"
    emu_mode = order == "before" ? "panel-closes-first" : "normal"
    lcase = launcher_case(scratch, "reaped-#{order}", viewer_steps: steps)
    lingering_limits = Panel::Limits.new(report_s: time_bound(5),
                                         exit_s: time_bound(20), term_s: 1)
    launcher = start_launcher(lcase.dir, launcher_arguments(lcase, "-P", "0"),
                              env: launcher_env(lcase, emu_mode,
                                                limits: lingering_limits).merge(
                                                  "FAKE_EMU_PANEL_GATE" => gate
                                                ),
                              run_dir: lcase.run_dir)
    first_pid_file = if order == "before"
                       "#{lcase.viewer_script}.pid"
                     else
                       File.join(lcase.run_dir, "machine.pid")
                     end
    first_reaped = wait_until(30) do
      reaped_pids(lcase).include?(pid_in(first_pid_file))
    end
    File.write(gate, "")
    timeout = raised(LauncherTimeout) { launcher.wait(30) }
    viewer_pid = pid_in("#{lcase.viewer_script}.pid")
    machine_pid = pid_in(File.join(lcase.run_dir, "machine.pid"))
    reaped = reaped_pids(lcase)
    viewer_first = reaped.index(viewer_pid).to_i <
                   reaped.index(machine_pid).to_i
    check("a viewer reaped #{order} the machine reads panel ok, with no line",
          first_reaped && timeout.nil? && exited_with?(launcher, 0) &&
          reaped.include?(viewer_pid) && reaped.include?(machine_pid) &&
          viewer_first == (order == "before") &&
          launcher.result&.fetch("panel") == "ok" &&
          !launcher.stderr.include?("cm2-launcher: panel: "),
          [reaped, viewer_pid, machine_pid, launcher.result, launcher.stderr])
  end

  # -y: the path made absolute and passed to cm2-emu after -P 5.
  lcase = launcher_case(scratch, "symbols",
                        viewer_steps: %w[hello url close eof])
  given = File.join(lcase.dir, "sub", "..", "symbols.mis")
  launcher = run_panel_case(lcase, "-P", "0", "-y", given)
  serve_event = emu_log(lcase.emu_log).find { |event| event["args"] }
  serve_args = serve_event ? serve_event["args"] : []
  check("cm2-launcher run -P 0 -y passes cm2-emu -y with the path made " \
        "absolute",
        exited_with?(launcher, 0) &&
        serve_args.each_cons(2).include?(
          ["-y", File.join(lcase.dir, "symbols.mis")]
        ),
        [serve_args, launcher.stderr])
  launcher = run_launcher(scratch, ["run", "-B", "64", "-S", "/nonexistent",
                                    "-c", SHIPPED_CONFIG, "-y", given])
  check("cm2-launcher run refuses -y without -P",
        launcher.status.exitstatus == 1 &&
        launcher.stderr.include?("-y needs -P"), launcher.stderr)

  # -y's default: the image directory's paris-ucode.mis when it holds one.
  image_dir = File.join(scratch, "image-with-symbols")
  Dir.mkdir(image_dir)
  check("without -y and without an image, cm2-emu gets no symbol file",
        Panel.symbols_path(nil, nil).nil? &&
        Panel.symbols_path(nil, image_dir).nil?,
        Panel.symbols_path(nil, image_dir))
  File.write(File.join(image_dir, "paris-ucode.mis"), "")
  check("without -y, cm2-emu gets the image directory's paris-ucode.mis, " \
        "and -y overrides it",
        Panel.symbols_path(nil, image_dir) ==
          File.join(image_dir, "paris-ucode.mis") &&
        Panel.symbols_path("x.mis", image_dir) == File.expand_path("x.mis"),
        [Panel.symbols_path(nil, image_dir),
         Panel.symbols_path("x.mis", image_dir)])

  # -P's operand.
  %w[012 65536 -1 x].each do |operand|
    launcher = run_launcher(scratch, ["run", "-B", "64", "-S", "/nonexistent",
                                      "-c", SHIPPED_CONFIG, "-P", operand])
    check("cm2-launcher run refuses -P #{operand}",
          launcher.status.exitstatus == 1 &&
          launcher.stderr.include?("is not a number from 0 to 65535"),
          launcher.stderr)
  end
ensure
  clean_up_children
  FileUtils.rm_rf(scratch)
end

finish("test-launcher-panel")

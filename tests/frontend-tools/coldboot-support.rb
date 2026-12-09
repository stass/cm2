# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What the cold-boot end-to-end tests, test-launcher-coldboot*.rb,
# share: the original CM software cold boots cm2-emu's CM-2 from SunOS
# on the real QEMU, through the launcher, and the control store
# it downloads equals the one cm2-emu's own loader builds (plan gate
# G2a).
#
# Each test names one ColdBootScenario: a shipped launcher configuration,
# the options cmattach is given, the banner and the memory line cmattach
# must print, the program it runs attached and the sequencers it attaches.
# run_cold_boot_scenario then runs it. "cm2-launcher session-import"
# copies the disk that CM2_COLDBOOT_DISK names into a session, and
# "cm2-launcher run -1" boots it single-user with the scenario's
# configuration. At the root shell the run checks the file systems and
# mounts them, installs the configuration.lisp that the launcher's guest
# configuration generator makes for that configuration, so that the guest
# describes the machine cm2-emu models, lists it with cmlist, puts the
# attached program in place when it is not already there, and runs
# "cmattach OPTIONS PROGRAM": cmattach attaches, coldboot-paris cold boots
# the attached sequencers, and the program runs in the attached
# environment. Most tests run env, a harmless SunOS program (EnvProgram,
# below); the WTL3132 test runs a Paris program it compiles in the guest.
# Then the guest halts and powers off. The checks:
#
# - cmattach prints exactly the lines of a healthy attachment with the
#   scenario's banner and memory line, which report the cold boot and
#   the attached machine: its processors, sequencers, microcode
#   version, memory and FPUs; anything else it prints, a warning, an
#   error or a timeout report, fails the check; the attached program's
#   own lines pass its check, and cmattach exits 0;
# - the run ends cleanly: the result file reads "end exit", a clean
#   clock and both programs exiting 0, the launcher exits 0, and the
#   session's clock ends at the import's mark plus BYE's clock;
# - G2a: the result file gives one control-store digest per configured
#   sequencer, and each attached sequencer's is that of "cm2-emu boot" of
#   the runtime's control-store image for the same machine settings, with
#   address 13 as the end of a cold boot rewrites it (below); a sequencer
#   left out of the attachment holds neither store cm2-emu boot builds;
# - the run's recording replays, and no file of the disk's chain has
#   changed.
#
# The guest scenarios of the image builder run on images it makes from
# the user's media; these tests run on the research disk below and stand
# in for none of them. They check no SPRINT revision, which cmattach does
# not print.
#
# Which store G2a compares. coldboot-paris downloads the image's layout
# with address 13 as the image holds it, entering the dispatch cycle at
# 16, and at the end of a cold boot that completes it rewrites address
# 13 to enter the cycle at 15 (manual section 16.4, step 8, "Dispatch
# cycle"). "cm2-emu boot" builds the first store, which a cold boot that
# stops before step 8 leaves, and "cm2-emu boot -D 15" the second, which
# a completed cold boot leaves. The result file's digests are the stores'
# when the run ended, in sequencer order.
#
# The tests need CM2_QEMU (e2e-support.rb), CM2_COLDBOOT_DISK and
# CM2_RUNTIME_DIR, and skip themselves, with a message, unless all three
# are set. CM2_COLDBOOT_DISK names a qcow2 disk, or the top of a chain,
# of a SunOS 4.1.4 installation with the CMFE kernel and the CMSS 6.1.1
# runtime installed as research survey section 11 installed it, written
# by the research tools, whose guests' clocks start at the front-end
# epoch (IMPORT_CLOCK_S), such as historical/qemu/runs/cmsw/sd3.qcow2:
# cmattach and cmlist in /usr/local/bin, and the base system
# configuration's CM configuration file at
# /cm/configuration/configuration.lisp on a file system with room for
# it. The run works on the session's copy, so the disk itself is never
# written. CM2_RUNTIME_DIR names the cm-runtime-6104 directory of the
# cmss611 archive, whose microcode-cm2/paris-ucode.cs is the image the
# guest's coldboot-paris downloads. The guest's console and the run's
# files are kept as e2e-support.rb says: a failed check of the run prints
# the console's tail once, escaped, and no check prints the guest's
# output itself.
#
# The guest network's scenarios (network-support.rb) boot the same disk
# and share the parts of this file that are not about the cold boot:
# finish_unless_runnable, generated_guest_files, type_file, halt and
# single_user_run.

require_relative "e2e-support"
require "stringio"
require "cm2fe/config"
require "cm2fe/console"
require "cm2fe/emu"
require "cm2fe/guest_config"

# One cold boot end to end:
#
#   test_name            the name finish() reports
#   config_path          the shipped launcher configuration the run uses
#   attach_options       cmattach's options before the program, such as
#                        ["-p64k"]
#   banner               the line cmattach prints of the attached
#                        processors, sequencers and microcode version
#   memory_line          the line cmattach prints after it, of the
#                        memory per processor and the FPUs, such as
#                        NO_FPU_MEMORY_LINE
#   attached_program     the program cmattach runs attached, an
#                        AttachedProgram (below), such as ATTACHED_ENV
#   attached_sequencers  the sequencers cmattach attaches and cold boots
ColdBootScenario = Data.define(:test_name, :config_path, :attach_options,
                               :banner, :memory_line, :attached_program,
                               :attached_sequencers)

# What the run needs of a launcher configuration: its machine settings
# as "KEY=VALUE" flags for cm2-emu, its sequencer count and its guest
# host name.
ConfiguredMachine = Data.define(:flags, :sequencers, :hostname)

# Host-time bounds, in seconds, of a cold-boot test's own steps. On an
# idle primary host SunOS 4.1.4 reaches the single-user shell in about
# 8 s (historical/qemu/runs/coldboot-spike-1), each shell command below
# takes a second or two, and "cmattach /usr/bin/env" took 61 s on the
# machine of 8,192 processors (historical/qemu/runs/coldboot-spike-4),
# most of it the control store's download and verification, about
# 920,000 felink round trips (historical/qemu/runs/coldboot-spike-2),
# which a gang takes once for all its members (research survey section
# 52, finding 13).
#
# The shell steps and cmattach together took 40 s on the machine of
# 8,192 processors, 60 s on the machine of 65,536 with a plain cmattach
# and 77 s with cmattach -p64k; the halt took 14 s, 17 s and 162 s, the
# last beside an idle gang of four (one run each, primary host, load
# averages 15 to 60). The whole test on the machine of 32,768
# processors with cmattach -p32k, a gang of two, took 113 s (one run,
# primary host, load averages 44 to 20). On the machine of 8,192
# processors with WTL3132 FPUs, typing and compiling the Paris program
# took 3.5 s and 9 s, cmattach, which cold boots the machine and runs
# the program, 46 s and 92 s, and the whole test 70 s and 181 s (two
# runs, primary host, load averages 33 to 92 and 180 to 96). The bounds
# are for an idle host; time_bound gives them room for a heavily loaded
# one.
#
# At the default scale, with e2e-support.rb's, they keep each test,
# failures included, within make check's hour per job
# (CHECK_JOB_TIMEOUT): three cm2-emu runs of TOOL_LIMIT_S (90 s), the
# import (300 s), the console (240 s), the boot (420 s), four shell steps
# of COMMAND_LIMIT_S (480 s), the attached program's installation when
# it has one (PROGRAM_INSTALL_LIMIT_S, 60 s), the cold boot with the
# attached program (900 s), the halt (480 s), the launcher's end
# (120 s), the 10 s that kill_everything waits for the killed children,
# and the replay (480 s) come to 3,580 s, which leaves time to hash the
# disk's chain twice: about a second each for the 530 MB chain of
# historical/qemu/runs/cmsw/sd3.qcow2 on the primary host.
BOOT_LIMIT_S = 42
COMMAND_LIMIT_S = 12
PROGRAM_INSTALL_LIMIT_S = 6
COLDBOOT_LIMIT_S = 90
HALT_LIMIT_S = 48
TOOL_LIMIT_S = 3
REPLAY_LIMIT_S = 48

# The guest's programs and files, where research survey section 11
# installed them: the CM programs in /usr/local/bin, and the CM
# configuration file the base system configuration names
# (CM-CONFIGURATION-FILE), which is also the generator's path for it.
CMATTACH = "/usr/local/bin/cmattach"
CMLIST = "/usr/local/bin/cmlist"
CM_CONFIGURATION_FILE = "/cm/configuration/configuration.lisp"

# The dispatch cycle at whose entry a completed cold boot leaves address
# 13 (manual section 16.4, step 8).
COLDBOOT_DISPATCH = 15

# What cmattach itself prints when it attaches and cold boots the
# machine, as historical/qemu/runs/coldboot-spike-1's cmattach.out holds
# it: the CM and its interface, the cold boot, the banner, and the memory
# and FPUs (manual section 16.3; UG61 p. 37). The header's machine name
# is the one the generated configuration.lisp gives every shipped
# configuration, cm2emu. The memory line is the scenario's;
# NO_FPU_MEMORY_LINE is that of a machine with 64K bits of memory per
# processor and no FPU, as every shipped configuration but the WTL3132
# machine's gives. Then come the attached program's output and cmattach's
# line when it detaches. A healthy attachment prints nothing else, so
# any other line, such as coldboot-paris's warnings that the probed
# machine differs from the configuration or that the scratch RAM's size
# is unusual [ARC611 etc.sun4/coldboot-paris, its strings], fails the
# check.
ATTACH_HEADER = ["Attached to CM2EMU, a CM2 on interface 0",
                 "cold booting..."].freeze
NO_FPU_MEMORY_LINE = "64K of memory with no floating point. Paris safety " \
                     "is off."
DETACH_LINE = "Detaching... done."

# The lines cmattach prints before the attached program's output: the
# header, the banner and the memory line.
ATTACH_LEADING_LINES = ATTACH_HEADER.size + 2

# An AttachedProgram is the program a scenario's cmattach runs once it
# has cold booted the machine. It is any object that answers:
#
#   path                       the program's path in the guest, which
#                              cmattach is given
#   install(console, deadline) puts the program in the guest at path, if
#                              it is not there already, all within
#                              deadline, a StepDeadline of
#                              PROGRAM_INSTALL_LIMIT_S; makes its own
#                              checks and returns whether the program is
#                              in place. The cold boot runs only if it is.
#   check_output(lines)        checks the lines that lie between
#                              cmattach's memory line and its detach line
#                              (split_attach_output); called only when
#                              cmattach ran, whose exit status
#                              check_attach checks itself.
#
# check_output must judge every line it is given: a line that cmattach
# prints out of place lands among them, and the program's check is then
# what fails. EnvProgram and the WTL3132 test's ParisFloatProgram are
# the two.

# SunOS's env as the attached program: it is on every SunOS disk, so
# there is nothing to install, and it prints the attached environment,
# one variable a line.
class EnvProgram
  PATH = "/usr/bin/env"

  # A line of env's output: a variable of the attached environment.
  ENVIRONMENT_LINE = /\A[A-Za-z_][A-Za-z0-9_]*=/

  # The line env prints of the device cmattach attached it to. The 1988
  # design passes the program the device's name in CMDEVICE (manual
  # section 16.3; OS88 p. 6), and the 6.1.1 cmattach does the same with
  # the CM device node /dev/cm (research survey section 10), as the
  # console log of historical/qemu/runs/coldboot-spike-4's env shows.
  ATTACHED_DEVICE = "CMDEVICE=/dev/cm"

  def path = PATH

  # Nothing to put in place; the install always succeeds.
  def install(_console, _deadline) = true

  # Every line is a variable, and one names the device env was attached
  # to.
  def check_output(lines)
    other_count = lines.count { |line| !line.match?(ENVIRONMENT_LINE) }
    check("env runs attached to /dev/cm and prints only its variables",
          other_count.zero? && lines.include?(ATTACHED_DEVICE),
          "lines that are not variables: #{other_count}")
  end
end

ATTACHED_ENV = EnvProgram.new

# The launcher configuration's settings as the run needs them.
def configured_machine(config_path)
  config = Cm2fe::Config.read(config_path)
  sequencers = config.machine_settings.find do |setting|
    setting.key == "sequencers"
  end
  ConfiguredMachine.new(flags: config.machine_settings.map(&:flag),
                        sequencers: Integer(sequencers.value, 10),
                        hostname: config.hostname)
end

def setting_args(flags)
  flags.flat_map { |flag| ["-s", flag] }
end

# Run cm2-emu with args, its standard output and standard error going to
# files of scratch named after name; returns whether it exited 0 and the
# text of each.
def emu_output(scratch, name, args)
  out = File.join(scratch, "#{name}.out")
  err = File.join(scratch, "#{name}.err")
  passed = run_tool(EMU, args, TOOL_LIMIT_S, out: out, err: err)
  [passed, File.exist?(out) ? File.read(out) : "",
   File.exist?(err) ? File.read(err) : ""]
end

# Every file the launcher's guest configuration generator makes for the
# machine, from its keys as cm2-emu config prints them, as a hash from
# the file's name to its contents; nil, after a failed check, when
# either refuses.
def generated_guest_files(scratch, machine)
  passed, out, err = emu_output(scratch, "config",
                                ["config", *setting_args(machine.flags)])
  check("cm2-emu config accepts the configured settings", passed, err)
  return nil unless passed

  keys = Cm2fe::Emu.parse_config(out).keys
  files = Cm2fe::GuestConfig.generate(keys, machine.hostname).files
  files.to_h { |file| [file.name, file.contents] }
rescue Cm2fe::Emu::Refused, Cm2fe::GuestConfig::Refused => e
  check("the generator makes the guest's files", false, e.message)
  nil
end

# The digest of the store "cm2-emu boot" builds from image, the
# runtime's control-store image, for the machine's settings, with
# address 13 entering the dispatch cycle at dispatch, or as the image
# holds it when dispatch is nil; nil after a failed check. cm2-emu boot
# prints one digest, having checked that every sequencer's store agrees.
def booted_store_digest(scratch, image, machine, dispatch)
  rewrite = dispatch ? ["-D", dispatch.to_s] : []
  name = dispatch ? "boot-D#{dispatch}" : "boot"
  passed, out, err = emu_output(scratch, name,
                                ["boot", *rewrite,
                                 *setting_args(machine.flags), image])
  digest = out[/^store (\h{64})$/, 1]
  check("cm2-emu #{['boot', *rewrite].join(' ')} loads the runtime's " \
        "control-store image", passed && digest, [out, err])
  digest
end

# One bound shared by a step of several console actions: the step's
# name, its limit in seconds, already scaled by time_bound, and the
# monotonic clock's time at which it ends. start takes the limit as
# written. seconds_left gives the time the step has left, and raises the
# console's Timeout once none is, so that a spent step is reported as
# such.
StepDeadline = Data.define(:step, :limit_s, :ends_at) do
  def self.start(step, limit_s)
    bound_s = time_bound(limit_s)
    new(step: step, limit_s: bound_s,
        ends_at: Process.clock_gettime(Process::CLOCK_MONOTONIC) + bound_s)
  end

  def seconds_left
    left = ends_at - Process.clock_gettime(Process::CLOCK_MONOTONIC)
    return left if left.positive?

    raise Cm2fe::Console::Timeout, "#{step} did not end within #{limit_s} s"
  end
end

# The byte that stands in for a tab while type_file types a file with
# tabs: the console types printable ASCII only, and tr(1) in the guest
# turns the stand-in back into a tab.
TAB_STAND_IN = "|"

# Type text at the shell as a here-document into the guest file path,
# all of it within deadline, a step the caller shares, or else a step of
# its own bounded by COMMAND_LIMIT_S, and wait for the shell's prompt
# (Console#wait_for_prompt), so that a run_command may follow.
# Each line waits for the shell's secondary prompt, so typing never runs
# ahead of the guest. The text must be printable ASCII, as the console
# types it, and hold no line equal to the terminator; the generator's
# text and the attached programs' sources are. Only with tabs: true may
# it hold tabs, which are typed as TAB_STAND_IN, so the text must then
# not hold TAB_STAND_IN itself; ArgumentError otherwise, before anything
# is typed.
def type_file(console, path, text, deadline: nil, tabs: false)
  if tabs && text.include?(TAB_STAND_IN)
    raise ArgumentError, "#{path}'s text holds #{TAB_STAND_IN.inspect}"
  end

  deadline ||= StepDeadline.start("typing #{path}", COMMAND_LIMIT_S)
  writer = tabs ? "tr '#{TAB_STAND_IN}' '\\011'" : "cat"
  lines = text.each_line(chomp: true).map do |line|
    tabs ? line.tr("\t", TAB_STAND_IN) : line
  end
  ["#{writer} > #{path} <<'CM2EOF'", *lines].each do |line|
    console.type_line(line, timeout: deadline.seconds_left)
    console.expect(/> \z/, timeout: deadline.seconds_left)
  end
  console.type_line("CM2EOF", timeout: deadline.seconds_left)
  console.wait_for_prompt(timeout: deadline.seconds_left)
end

# Halt the guest, within the bound limit_s; SunOS then powers the
# machine off, which ends QEMU.
def halt(console, limit_s = HALT_LIMIT_S)
  deadline = StepDeadline.start("the halt", limit_s)
  console.type_line("sync; sync; halt", timeout: deadline.seconds_left)
  console.expect(/^Halted/, timeout: deadline.seconds_left)
end

# ---- a Lisp band at the console ---------------------------------------------

# A band's top-level prompt: one or more ">", each led by any number of
# "-", then a space, at the start of a line. Lucid's debugger levels add
# a "-" or a ">", so an error's prompt matches too and the form's output
# check is what fails.
LISP_PROMPT = /(?:\A|\n)(?:-*>)+ \z/

# One form typed at a band's prompt: the check's name, the form, and the
# output it must print, nil where only its return to the prompt is
# checked.
LispStep = Data.define(:name, :form, :output)

QUIT_BAND = "(lcl:quit)"

# A Lisp form's output: what the band printed between the echo of the
# form and its next prompt, without the line feed that ends the echo.
def lisp_output(found)
  found.before.delete_prefix("\n")
end

# Type each of steps at the band's prompt and check its output, run the
# block if one is given while the band still runs, then quit the band
# and wait for the shell, all within deadline. A form whose prompt does
# not come raises the console's Timeout, which ends the run.
def run_lisp_steps(console, steps, deadline)
  steps.each do |step|
    console.type_line(step.form, timeout: deadline.seconds_left)
    found = console.expect(LISP_PROMPT, timeout: deadline.seconds_left)
    next if step.output.nil?

    check("the band prints #{step.name}", lisp_output(found) == step.output,
          "expected #{step.output.inspect}")
  end
  yield if block_given?
  console.type_line(QUIT_BAND, timeout: deadline.seconds_left)
  console.wait_for_prompt(timeout: deadline.seconds_left)
end

# Check the file systems and mount them at the single-user shell, the
# run named run_name. Returns whether that worked.
def mount_file_systems(console, run_name)
  mounted = console.run_command("fsck -p > /dev/null && mount -a",
                                timeout: time_bound(COMMAND_LIMIT_S))
  check("#{run_name}: the single-user shell checks and mounts the file " \
        "systems", mounted.status.zero?, "status #{mounted.status}")
  mounted.status.zero?
end

# One single-user run of session with the launcher configuration at
# config_path and the extra launcher arguments, named name for its run
# directory and its checks: boot to the root shell, check and mount the
# file systems, yield the console if that worked, then halt within
# halt_limit_s, which powers the machine off and ends QEMU. The
# console's bytes go to transcript. Returns the launcher, which has
# exited or been killed. A step that fails or times out ends the run:
# the launcher and its children are killed, and the checks then report
# the console's tail.
def single_user_run(scratch, session, name:, config_path:, extra:,
                    transcript:, halt_limit_s: HALT_LIMIT_S)
  run_dir = make_run_dir(scratch, name)
  launcher = start_cm2(scratch, ["run", "-1", *extra, "-S", session,
                                 "-c", config_path, "-w", run_dir],
                       run_dir: run_dir)
  begin
    socket = connect_console(run_dir, CONSOLE_LIMIT_S)
    check("#{name}: QEMU listens on the console socket", socket,
          launcher.stderr)
    if socket
      console = Cm2fe::Console.new(socket, transcript: StringIO.new(transcript),
                                           terminal: Cm2fe::Console::SUNOS)
      # Single-user SunOS asks for no password and starts /bin/sh, whose
      # prompt is root's (historical/qemu/runs/coldboot-spike-1,
      # console.log).
      console.wait_for_prompt(timeout: time_bound(BOOT_LIMIT_S))
      yield console if mount_file_systems(console, name)
      halt(console, halt_limit_s)
      console.check_transcript
      launcher.wait(END_LIMIT_S)
    end
  rescue Cm2fe::Console::Error, LauncherTimeout => e
    check("#{name}: the console reaches each step and the launcher exits",
          false, e.message)
  ensure
    console&.close
    launcher.kill_everything if launcher.status.nil?
  end
  launcher
end

# At the single-user shell, with the file systems mounted: describe the
# machine to the guest, list it, put the attached program in place, and
# cold boot the machine with cmattach and the scenario's options,
# running the program. Returns the CommandResult of cmattach, or nil
# when an earlier step failed its check. The checks show a command's
# status only; its output is in the console's tail, which the run's
# checks print.
def cold_boot_from_shell(console, scenario, configuration_lisp)
  type_file(console, CM_CONFIGURATION_FILE, configuration_lisp)
  written = console.run_command("cat #{CM_CONFIGURATION_FILE}",
                                timeout: time_bound(COMMAND_LIMIT_S))
  check("the guest's CM configuration file is the generator's",
        written.status.zero? && written.output == configuration_lisp,
        "status #{written.status}")

  listed = console.run_command(CMLIST,
                               timeout: time_bound(COMMAND_LIMIT_S))
  check("cmlist lists the configured machine",
        listed.status.zero? && listed.output.match?(/^CM2EMU$/),
        "status #{listed.status}")

  program = scenario.attached_program
  install_deadline = StepDeadline.start("installing #{program.path}",
                                        PROGRAM_INSTALL_LIMIT_S)
  return nil unless program.install(console, install_deadline)

  attach = [CMATTACH, *scenario.attach_options, program.path].join(" ")
  console.run_command(attach, timeout: time_bound(COLDBOOT_LIMIT_S))
end

# cmattach's output split by position, as a healthy attachment lays it
# out: cmattach's own lines, its first ATTACH_LEADING_LINES and its last,
# and the attached program's lines between them. The console's command
# output holds neither the echoed command nor carriage returns.
#
# Nothing is classified by its text, so nothing out of place can hide. A
# line cmattach prints where it does not belong lands in one of the two
# lists or shifts a line from one into the other: a warning among the
# leading lines pushes the memory line among the program's, and a report
# after the program's output lands among its lines. Both lists are
# compared exactly, cmattach's with its expected lines by check_attach
# and the program's by its own check_output, so either way a check
# fails. The detach line is required by the same comparison.
def split_attach_output(output)
  lines = output.split("\n")
  leading = lines.first(ATTACH_LEADING_LINES)
  program_lines = lines[ATTACH_LEADING_LINES...-1] || []
  last = lines.size > ATTACH_LEADING_LINES ? [lines.last] : []
  [leading + last, program_lines]
end

# cmattach's cold boot and attachment, from what it printed and its
# status, then the attached program's output; attached is nil when the
# run never got as far as cmattach, and then the program's output is
# not checked, since there is none. The lines that differ are named, so
# the report shows which part of the attachment differs, without
# printing what the guest printed instead, which the console's tail
# holds.
def check_attach(scenario, attached)
  output = attached ? attached.output : ""
  expected = [*ATTACH_HEADER, scenario.banner, scenario.memory_line,
              DETACH_LINE]
  printed, program_lines = split_attach_output(output)
  missing = expected - printed
  extra_count = (printed - expected).size
  command = ["cmattach", *scenario.attach_options].join(" ")
  check("#{command} cold boots the machine and attaches to it, printing " \
        "exactly the healthy attachment's lines with the banner " \
        "#{scenario.banner.inspect} and the memory line " \
        "#{scenario.memory_line.inspect}",
        printed == expected,
        [*missing.map { |line| "missing: #{line}" },
         "lines printed besides the expected ones: #{extra_count}"])
  check("cmattach exits 0", attached&.status&.zero?,
        attached && "status #{attached.status}")
  return if attached.nil?

  scenario.attached_program.check_output(program_lines)
end

# The cold boot's run, a single_user_run that cold boots from the shell,
# recorded into recording. Returns the launcher and cmattach's result
# (nil when the run did not get that far).
def run_cold_boot(scratch, scenario, session, recording, configuration_lisp,
                  transcript)
  attached = nil
  launcher = single_user_run(scratch, session,
                             name: "coldboot",
                             config_path: scenario.config_path,
                             extra: ["-o", recording],
                             transcript: transcript) do |console|
    attached = cold_boot_from_shell(console, scenario, configuration_lisp)
  end
  [launcher, attached]
end

# G2a on the result file's control-store digests, one per configured
# sequencer. Each attached sequencer's store is one cm2-emu boot builds,
# with address 13 as downloaded or as step 8 of cold boot rewrites it,
# and since the cold boot completed, the rewritten one. Every sequencer
# left out holds neither store: a download that reached one would leave
# a booted store there, though a partial download would not show.
def check_stores(scenario, stores, sequencers, downloaded, rewritten)
  booted = [downloaded, rewritten]
  detail = "result: #{stores.join(',')}\ncm2-emu boot: #{downloaded}\n" \
           "cm2-emu boot -D #{COLDBOOT_DISPATCH}: #{rewritten}"
  check("the result file gives one control-store digest for each of the " \
        "#{sequencers} sequencers", stores.size == sequencers, detail)
  return unless stores.size == sequencers

  attached_stores = stores.values_at(*scenario.attached_sequencers)
  check("G2a: the store of each attached sequencer, " \
        "#{scenario.attached_sequencers.join(', ')}, at the run's end is " \
        "one cm2-emu boot builds from the same image for the same " \
        "settings, with address 13 as downloaded or as step 8 of cold " \
        "boot rewrites it",
        attached_stores.all? { |store| booted.include?(store) }, detail)
  check("the completed cold boot leaves address 13 entering the dispatch " \
        "cycle at #{COLDBOOT_DISPATCH} in every attached sequencer",
        attached_stores.all?(rewritten), detail)

  left_out = (0...sequencers).to_a - scenario.attached_sequencers
  return if left_out.empty?

  one_left_out = left_out.size == 1
  noun = one_left_out ? "sequencer" : "sequencers"
  verb = one_left_out ? "holds" : "hold"
  check("#{noun} #{left_out.join(', ')}, which the attachment leaves " \
        "out, #{verb} no fully downloaded store",
        stores.values_at(*left_out).none? { |store| booted.include?(store) },
        detail)
end

# Whether the scenario's attached sequencers can describe an attachment
# on a machine of sequencers: at least one, each a sequencer of the
# machine, none twice. Without this, check_stores could pass on an empty
# list.
def check_scenario(scenario, sequencers)
  attached = scenario.attached_sequencers
  valid = !attached.empty? && attached.uniq == attached &&
          attached.all? { |sequencer| (0...sequencers).cover?(sequencer) }
  check("the scenario attaches sequencers #{attached.inspect} of the " \
        "machine's #{sequencers}", valid)
  valid
end

# The inputs a cold boot needs: each variable, and what is not done
# without it.
COLDBOOT_INPUTS = {
  "CM2_QEMU" => "no front end runs",
  "CM2_COLDBOOT_DISK" => "no disk with the CM software is booted",
  "CM2_RUNTIME_DIR" => "no control-store image is at hand for G2a"
}.freeze

# Finish the test, skipping it with a message naming the variable,
# unless every input of inputs, a hash such as COLDBOOT_INPUTS, is
# given, and finish it failed unless cm2-emu is built. Returns only when
# the run can go ahead.
def finish_unless_runnable(test_name, inputs = COLDBOOT_INPUTS)
  inputs.each do |variable, consequence|
    next unless ENV.fetch(variable, "").empty?

    puts "skip: #{variable} is unset, so #{consequence}; #{test_name} is " \
         "not run end to end"
    finish(test_name)
  end
  return if File.executable?(EMU)

  check("cm2-emu is built at #{EMU}", false)
  finish(test_name)
end

# What the run is compared with, made before it: the stores cm2-emu boot
# builds, as downloaded and as a completed cold boot leaves them, and the
# guest's configuration.lisp. nil, after a failed check, when any of them
# cannot be made.
Expectations = Data.define(:downloaded_store, :rewritten_store,
                           :configuration_lisp)

def prepare_expectations(scratch, machine)
  image = File.join(ENV.fetch("CM2_RUNTIME_DIR"), "microcode-cm2",
                    "paris-ucode.cs")
  downloaded = booted_store_digest(scratch, image, machine, nil)
  rewritten = booted_store_digest(scratch, image, machine, COLDBOOT_DISPATCH)
  configuration_lisp = generated_guest_files(scratch, machine)
                       &.fetch("configuration.lisp")
  return nil if [downloaded, rewritten, configuration_lisp].any?(&:nil?)

  Expectations.new(downloaded_store: downloaded, rewritten_store: rewritten,
                   configuration_lisp: configuration_lisp)
end

# The run's end: what cmattach printed, a clean exit from the import's
# mark, the stores of G2a, and the session's clock.
def check_run_end(scenario, machine, expected, session, launcher, attached)
  result = launcher.result
  check_attach(scenario, attached)
  check("the run starts its clock at the import's mark and ends exit " \
        "with a clean clock, both programs exiting 0",
        result&.fetch("clock-base", nil) == IMPORT_CLOCK_S.to_s &&
        clean_exit?(launcher), [result, launcher.stderr])
  stores = result&.fetch("control-store", nil).to_s.split(",")
  check_stores(scenario, stores, machine.sequencers,
               expected.downloaded_store, expected.rewritten_store)
  mark = clean_end_mark(IMPORT_CLOCK_S, result)
  check("the session's clock ends at the import's mark plus BYE's clock " \
        "and one second",
        mark && session_state(session) == "clean" &&
        session_clock(session) == mark, [result, session_file(session)])
end

# Run the scenario end to end and finish the test: prepare what the run
# is compared with, import the disk, run the cold boot and check its end,
# then replay the recording and check that the disk is unchanged.
def run_cold_boot_scenario(scenario)
  finish_unless_runnable(scenario.test_name)
  disk = ENV.fetch("CM2_COLDBOOT_DISK")
  machine = configured_machine(scenario.config_path)
  finish(scenario.test_name) unless check_scenario(scenario,
                                                   machine.sequencers)

  Dir.mktmpdir("cm2-coldboot", SCRATCH_PARENT) do |scratch|
    expected = prepare_expectations(scratch, machine)
    chain = chain_files(disk)
    finish(scenario.test_name) if expected.nil? || chain.nil?
    before = fingerprints(chain)

    session = File.join(scratch, "imported")
    finish(scenario.test_name) unless import_session(scratch, session, disk)

    recording = File.join(scratch, "coldboot.rec")
    transcript = +"".b
    checking_run("the cold boot's run", transcript) do
      launcher, attached = run_cold_boot(scratch, scenario, session,
                                         recording,
                                         expected.configuration_lisp,
                                         transcript)
      check_run_end(scenario, machine, expected, session, launcher, attached)
    end

    passed, diagnostic = replays(scratch, recording, REPLAY_LIMIT_S)
    check("the cold boot's recording replays", passed, diagnostic)
    check("no file of the disk's chain has changed",
          fingerprints(chain) == before, chain)
  end

  finish(scenario.test_name)
end

# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-mkimage end to end: it builds an image for the shipped machine of
# 8,192 processors from the SunOS 4.1.4 CD that CM2_SUNOS_CD names and
# the three CMSS archives that CM2_CMSS61_ZIP, CM2_CMSS611_ZIP and
# CM2_CMSS612_ZIP name, with the real launcher, the build's cm2-emu and
# the patched QEMU of the installation CM2_QEMU names. The test checks
# that the tool exits 0 and leaves the image directory alone beside it,
# holding the image, its manifest, build-info, the symbol file and the
# console and setup logs, read-only.
#
# Then the acceptance run: a batch run of the image (cm2 run -g) boots
# multi-user, logs in as root, types a Paris program,
# research/qemu/guest/router-narrow-rt.c, compiles it against the
# installed Paris library, and runs it under cmattach, which cold boots
# the machine. cmattach must print the healthy attachment's lines, the
# program the lines its header gives for an 8K machine, and the run must
# end cleanly.
#
# The test is skipped when any of the five variables is unset. It takes
# several minutes.
#
# The image and the guest's console are historical material. The output
# lies in a private temporary directory under /tmp, which the test
# removes at its end; when a check fails, the test prints the tail of
# the console transcript, escaped, as e2e-support.rb says.

require_relative "coldboot-support"

TEST_NAME = "test-mkimage-build"
MKIMAGE = File.join(TOOLS_DIR, "cm2-mkimage")
CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")
INPUTS = {
  "-s" => "CM2_SUNOS_CD", "-b" => "CM2_CMSS61_ZIP",
  "-t" => "CM2_CMSS611_ZIP", "-d" => "CM2_CMSS612_ZIP"
}.freeze

# The tool bounds its guest steps, 105 minutes in all; this is the guard
# above that, after which the tool gets SIGTERM, which stops its
# launcher, and then SIGKILL.
MKIMAGE_LIMIT_S = 120 * 60
TERM_LIMIT_S = 60

# The image directory's files and logs (design-frontend.md section 5.4).
IMAGE_FILES = %w[build-info image.qcow2 logs manifest paris-ucode.mis].freeze
GUEST_STEPS = %w[install customize verify].freeze
LOG_FILES = (%w[setup.log] +
             GUEST_STEPS.map { |step| "#{step}.console.log" }).sort.freeze

# The acceptance run's bounds, before time_bound scales them: a
# multi-user boot of the image, the program's typing and compiling, and
# its run under cmattach, which cold boots the machine first.
LOGIN_LIMIT_S = 300
TYPE_AND_COMPILE_LIMIT_S = 120
ATTACHED_RUN_LIMIT_S = 120

PROGRAM_SOURCE = File.expand_path("../../research/qemu/guest/router-narrow-rt.c",
                                  __dir__)
GUEST_SOURCE = "/usr/tmp/rts.c"
GUEST_PROGRAM = "/usr/tmp/rts"
COMPILE = "cc -Bstatic -o #{GUEST_PROGRAM} #{GUEST_SOURCE} -L/usr/local/lib " \
          "-lparis -lm"

# What router-narrow-rt prints on the machine of 8,192 processors, from
# its header: the processor count and cube address length; then at
# processors 0, 1, 2, 37 and 8191 each one's send address, the value it
# sends (0x10000 plus its address), what a send to itself delivers, its
# address plus 1 modulo 8,192, and what a send to that address delivers.
PROGRAM_LINES = [
  "procs 8192 cube-address-length 13",
  "self: 0=0 1=1 2=2 37=25 8191=1fff",
  "val: 0=10000 1=10001 2=10002 37=10025 8191=11fff",
  "send to self",
  "got: 0=10000 1=10001 2=10002 37=10025 8191=11fff",
  "addr: 0=1 1=2 2=3 37=26 8191=0",
  "send to self+1",
  "got: 0=11fff 1=10000 2=10001 37=10024 8191=11ffe",
  "done"
].freeze
# cmattach's own lines for the machine (coldboot-support.rb).
CMATTACH_LINES = [*ATTACH_HEADER,
                  "Attached to 8192 CM2 processors on sequencer 0, " \
                  "microcode version 6104",
                  NO_FPU_MEMORY_LINE, DETACH_LINE].freeze

finish_unless_runnable(
  TEST_NAME,
  { "CM2_QEMU" => "no front end runs",
    "CM2_SUNOS_CD" => "SunOS cannot be installed",
    "CM2_CMSS61_ZIP" => "the base programs are missing",
    "CM2_CMSS611_ZIP" => "the runtime is missing",
    "CM2_CMSS612_ZIP" => "the driver kit is missing" }
)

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

# The last console transcript the build wrote, in the logs of dir, for a
# failed check's report.
def last_transcript(dir)
  return "" unless dir

  GUEST_STEPS.reverse_each do |step|
    path = File.join(dir, "logs", "#{step}.console.log")
    return File.binread(path) if File.exist?(path)
  end
  ""
end

# Build the image at output; returns whether the build succeeded.
def build_image(scratch, output)
  started = Process.clock_gettime(Process::CLOCK_MONOTONIC)
  inputs = INPUTS.flat_map { |option, variable| [option, ENV.fetch(variable)] }
  mkimage = start_launcher(scratch, ["-q", QEMU_DIR, "-c", CONFIG, "-o", output,
                                     *inputs],
                           env: { "CM2_EMU" => EMU, "CM2_QEMU" => nil },
                           program: MKIMAGE)
  status = wait_for_mkimage(mkimage)
  elapsed_s = Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
  puts "cm2-mkimage ran for #{elapsed_s.round} s"
  mkimage.stderr.each_line do |line|
    puts "    #{line}" if line.include?(": done in ")
  end

  left = Dir.children(scratch).reject { |name| name.start_with?("launcher-") }
  failed = left.find { |name| name.start_with?("image.failed.") }
  transcript = last_transcript(failed ? File.join(scratch, failed) : output)
  checking_run("cm2-mkimage", transcript) do
    check("cm2-mkimage exits 0", status&.success?, mkimage.stderr)
    check("only the output is left beside it", left == ["image"], left.inspect)
    check_image_directory(output) if File.directory?(output)
  end
  status&.success? && File.directory?(output)
end

# The image directory holds its files and logs, read-only, and
# build-info names no host path.
def check_image_directory(output)
  check("the image directory holds the image's files and the logs",
        Dir.children(output).sort == IMAGE_FILES, Dir.children(output).inspect)
  logs = File.join(output, "logs")
  names = File.directory?(logs) ? Dir.children(logs).sort : []
  check("the logs are each step's", names == LOG_FILES, names.inspect)
  writable = [*IMAGE_FILES.reject { |name| name == "logs" }.map { |name| File.join(output, name) },
              *names.map { |name| File.join(logs, name) }].select do |path|
    File.exist?(path) && (File.stat(path).mode & 0o222).nonzero?
  end
  check("every file is read-only", writable.empty?, writable.inspect)
  build_info = File.join(output, "build-info")
  check("build-info names no host path",
        File.file?(build_info) && !File.read(build_info).include?(SCRATCH_PARENT))
end

# At the root shell of the acceptance run: type the program, compile it
# and run it under cmattach. Returns cmattach's CommandResult, or nil
# when the program did not build.
def run_paris_program(console)
  deadline = StepDeadline.start("installing #{GUEST_PROGRAM}",
                                TYPE_AND_COMPILE_LIMIT_S)
  type_file(console, GUEST_SOURCE, File.read(PROGRAM_SOURCE),
            deadline: deadline, tabs: true)
  compiled = console.run_command(COMPILE, timeout: deadline.seconds_left)
  check("the guest's cc builds router-narrow-rt against the Paris library",
        compiled.status.zero?, "status #{compiled.status}")
  return nil unless compiled.status.zero?

  console.run_command("#{CMATTACH} #{GUEST_PROGRAM}",
                      timeout: time_bound(ATTACHED_RUN_LIMIT_S))
end

# The acceptance run: a batch run of the image, multi-user.
def acceptance_run(scratch, image)
  run_dir = make_run_dir(scratch, "acceptance")
  launcher = start_cm2(scratch, ["run", "-g", image, "-c", CONFIG, "-w", run_dir],
                       run_dir: run_dir)
  transcript = +""
  attached = nil
  begin
    socket = connect_console(run_dir, time_bound(CONSOLE_LIMIT_S))
    check("acceptance: QEMU listens on the console socket", socket,
          launcher.stderr)
    if socket
      console = Cm2fe::Console.new(socket, transcript: StringIO.new(transcript),
                                           terminal: Cm2fe::Console::SUNOS)
      console.expect(/login: \z/, timeout: time_bound(LOGIN_LIMIT_S))
      console.type_line("root", timeout: time_bound(COMMAND_LIMIT_S))
      console.expect(/# \z/, timeout: time_bound(COMMAND_LIMIT_S))
      console.exec_shell(timeout: time_bound(COMMAND_LIMIT_S))
      attached = run_paris_program(console)
      halt(console)
      console.check_transcript
      launcher.wait(END_LIMIT_S)
    end
  rescue Cm2fe::Console::Error, LauncherTimeout => e
    check("acceptance: the console reaches each step and the launcher exits",
          false, e.message)
  ensure
    console&.close
    launcher.kill_everything if launcher.status.nil?
  end
  checking_run("acceptance", transcript) do
    check_attached_program(attached)
    # A batch run keeps no session, so its result has no clock end.
    check("acceptance: the run ends cleanly",
          launcher.status&.success? &&
            launcher.result&.values_at("end", "clock-end", "qemu-status",
                                       "machine-status") ==
              ["exit", "none", "exit 0", "exit 0"],
          launcher.result.inspect)
  end
end

# cmattach cold boots the machine, prints exactly the healthy
# attachment's lines, and the program prints exactly its expected lines.
def check_attached_program(attached)
  return check("cmattach ran the program", false) unless attached

  printed, program_lines = split_attach_output(attached.output)
  check("cmattach prints the healthy attachment's lines",
        printed == CMATTACH_LINES, printed.inspect)
  check("router-narrow-rt prints the 8K machine's sends",
        program_lines == PROGRAM_LINES, program_lines.inspect)
  check("cmattach exits 0", attached.status.zero?, "status #{attached.status}")
  puts "router-narrow-rt printed:"
  program_lines.each { |line| puts "    #{line}" }
end

scratch = Dir.mktmpdir("mkimage-", SCRATCH_PARENT)
begin
  output = File.join(scratch, "image")
  acceptance_run(scratch, output) if build_image(scratch, output)
ensure
  FileUtils.rm_rf(scratch)
end

finish(TEST_NAME)

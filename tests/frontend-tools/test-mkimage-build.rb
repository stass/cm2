# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-mkimage end to end: it builds an image for the shipped machine of
# 8,192 processors from the media directory CM2_MEDIA_DIR names, which
# holds the SunOS 4.1.4 CD image and the three CMSS archives (or symbolic
# links to them), with the real launcher, the build's cm2-emu and the
# QEMU of the installation CM2_QEMU names. The test checks that the tool
# exits 0 and leaves the image directory alone beside it, holding the
# image, its manifest, build-info, which names each input, the symbol
# file and the console and setup logs, read-only.
#
# Then the acceptance run: a batch run of the image (cm2-launcher run -g)
# boots multi-user, logs in as root, types a Paris program,
# research/qemu/guest/router-narrow-rt.c, compiles it against the
# installed Paris library, and runs it under cmattach, which cold boots
# the machine. cmattach must print the healthy attachment's lines and
# the program the lines its header gives for an 8K machine. Then *Lisp:
# the image's starlisp-ts band, started by its name, the one command
# README.md gives, attaches the machine, cold boots it, sums the
# processors' addresses, and runs TMC's cellular automaton example
# from the image's /cm tree, whose two grid sums must be those the
# research runs measured.
#
# When the media directory also holds the optional tapes, the image has
# C*, CM Graphics and Prism, and the run checks them: TMC's maze
# example compiles and prints research run A's maze; TMC's julia.cs
# links against CMSR; cs -g links a C* program with Prism's library,
# and prism -C runs it on the machine. With C* and the third-party
# programs' files it builds and runs ANU's exercises 1 and 2, UIC's
# prime sieve and PARAGENESIS, and checks what each prints against what
# research survey section 66 measured, as facts recomputed here or read
# from the program's own README. Each is skipped, with a message, when
# the image lacks its package. With CM2_XVFB naming an Xvfb
# program, such as Homebrew's /opt/homebrew/bin/Xvfb from xorg-server,
# the test starts a private Xvfb with one 8-bit screen, runs the
# acceptance run with the guest network (-N), and checks the pictures
# julia and *Graphics' test-draw-circles draw there, read from the
# screen file Xvfb writes; the Xvfb is stopped at the end. Without
# CM2_XVFB the pictures are skipped with a message. The run must end
# cleanly.
#
# The test is skipped when CM2_QEMU or CM2_MEDIA_DIR is unset. It takes
# about 12 minutes on the primary host with every optional tape and
# CM2_XVFB, most of it the build and julia's picture.
#
# The image and the guest's console are historical material. The output
# lies in a private temporary directory under /tmp, which the test
# removes at its end; when a check fails, the test prints the tail of
# the console transcript, escaped, as e2e-support.rb says.

require_relative "coldboot-support"
require "digest"
require "socket"

TEST_NAME = "test-mkimage-build"
MKIMAGE = File.join(TOOLS_DIR, "cm2-mkimage")
CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")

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
    "CM2_MEDIA_DIR" => "no media directory holds the inputs" }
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
  mkimage = start_launcher(scratch, ["-q", QEMU_DIR, "-c", CONFIG, "-o", output,
                                     "-m", ENV.fetch("CM2_MEDIA_DIR")],
                           env: { "CM2_EMU" => EMU, "CM2_QEMU" => nil },
                           program: MKIMAGE)
  status = wait_for_mkimage(mkimage)
  elapsed_s = Process.clock_gettime(Process::CLOCK_MONOTONIC) - started
  puts "cm2-mkimage ran for #{elapsed_s.round} s"
  mkimage.stderr.each_line do |line|
    puts "    #{line}" if line.match?(/: done in |: installed from |: not installed: /)
  end

  left = Dir.children(scratch).reject { |name| name.start_with?("launcher-") }
  failed = left.find { |name| name.start_with?("image.failed.") }
  transcript = last_transcript(failed ? File.join(scratch, failed) : output)
  checking_run("cm2-mkimage", transcript) do
    check("cm2-mkimage exits 0", status&.success?, mkimage.stderr)
    check("only the output is left beside it", left == ["image"], left.inspect)
    check_image_directory(output) if File.directory?(output)
  end
  image = File.join(output, "image.qcow2")
  puts "image.qcow2 is #{File.size(image)} bytes" if File.file?(image)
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
  inputs = built_from(output)
  check("build-info names the four required inputs, and each input once",
        (%w[sunos-cd cmss61 cmss611 cmss612] - inputs).empty? &&
          inputs.uniq.size == inputs.size,
        inputs.inspect)
  puts "built from: #{inputs.join(' ')}"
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

# *Lisp as a user starts it on the image (README.md, "Building an
# image"): the time-sharing band by the name of its link in
# /usr/local/bin, which root's login shell searches (setup step 10), in
# that shell, whose HOME the band needs.
START_STARLISP = "starlisp-ts"
CA_EXAMPLE = "/cm/starlisp/interpreter/f6101/cellular-automata-example.lisp"

# The forms and what the starlisp-ts band prints for them on the machine
# of 8,192 processors without an FPU, as research run B5 measured them
# (historical/qemu/runs/apps-1, B5-sl8k/console.log): (cm:attach)
# attaches the 8,192 processors in single-user mode, (*cold-boot) loads
# the microcode's entry points and reports the machine's grid of 128 by
# 64, and the processors' addresses sum to 0 + 1 + ... + 8,191. Then
# TMC's cellular automaton example, the same file as run B5's
# ca-exmpl.lisp: 9life with von Neumann's and then Moore's
# neighbourhood, set up and run for 51 steps, leaves grids whose sums
# are 41 and 6911 (B5-sl8k/console.log; checks/ca-ts.txt compared run
# B5's grids with a recomputation on the host).
STARLISP_STEPS = [
  LispStep.new(name: "*Lisp's package", form: "(*lisp)", output: nil),
  LispStep.new(name: "the attachment of 8,192 processors",
               form: "(cm:attach)", output: "8192\n:SINGLE-USER"),
  LispStep.new(name: "the cold boot of 8,192 processors in a grid of 128 " \
                     "by 64",
               form: "(*cold-boot)",
               output: "\n;;; Loading microcode entrypoints hash table for " \
                       "CM2 ...\n;;; Microcode entrypoints set for CM2.\n" \
                       "8192\n(128 64)"),
  LispStep.new(name: "the sum of the 8,192 processors' addresses",
               form: "(*sum (self-address!!))", output: "33550336"),
  LispStep.new(name: "TMC's cellular automaton example, loaded",
               form: "(load \"#{CA_EXAMPLE}\")", output: nil),
  *%i[neumann moore].flat_map do |neighbourhood|
    [LispStep.new(name: "9life #{neighbourhood}", form: "(setup 9life :#{neighbourhood})",
                  output: nil),
     LispStep.new(name: "a step", form: "(run)", output: nil),
     LispStep.new(name: "50 steps", form: "(run 50)", output: nil),
     LispStep.new(name: "the #{neighbourhood} grid's sum after 51 steps",
                  form: "(*sum *automata-grid*)",
                  output: neighbourhood == :neumann ? "41" : "6911")]
  end
].freeze

# The band's session, from its start to its quit, for an idle host: run
# B5's session up to the automaton took a minute at a load average near
# 10 on the primary host (B5-sl8k/steps.log), its cold boot 42 s.
STARLISP_LIMIT_S = 120

# At the root shell of the acceptance run: start *Lisp and run
# STARLISP_STEPS at its prompt.
def run_starlisp(console)
  deadline = StepDeadline.start("the *Lisp session", STARLISP_LIMIT_S)
  console.type_line(START_STARLISP, timeout: deadline.seconds_left)
  console.expect(LISP_PROMPT, timeout: deadline.seconds_left)
  run_lisp_steps(console, STARLISP_STEPS, deadline)
end

# ---- the optional packages ------------------------------------------------

# The media build-info names as inputs (design-frontend.md section 6.9),
# by name.
def built_from(output)
  path = File.join(output, "build-info")
  return [] unless File.file?(path)

  File.read(path).lines.grep(/\Ainput /).map { |line| line.split[1] }
end

# The C* driver by its name, which root's login shell finds in
# /usr/local/bin, TMC's examples as the image installs them, and where
# the checks build their programs.
CS = "cs"
CS_EXAMPLES = "/home/cs/examples"
CS_WORK = "/usr/tmp"
# A compile and link of one of TMC's examples took under 10 s on the
# primary host (measured with this test's commands); the bound is for
# a loaded host.
CS_COMPILE_LIMIT_S = 120

# TMC's maze example, run on its own maze, prints the attach banner and
# the 128 lines of the 128 by 128 maze with the shortest path from (0,0)
# to (15,15) marked: 132 lines in all, each ended by a line feed. They
# are research run A's maze.out without its first two lines, the run
# time's notice that it updated the configuration database
# (historical/qemu/runs/apps-1, A-cs8k/out/r/maze.out; research survey
# section 66, finding 2, checked the path against a breadth-first search
# on the host). Those 132 lines are byte for byte run A's mazealt.out,
# from TMC's other version of the program, whose SHA-256 MAZE_SHA256 is.
# It runs in about 30 s.
MAZE_LINES = 132
MAZE_SHA256 = "44c4a4cf7bb4b7d67006a084d2f15c5d8e474e1079a10f95d364b47f73227c2d"
MAZE_RUN_LIMIT_S = 300

# Run cs with args in CS_WORK and return its CommandResult.
def run_cs(console, args)
  console.run_command("cd #{CS_WORK} && #{CS} #{args}", timeout: time_bound(CS_COMPILE_LIMIT_S))
end

# C*: TMC's maze example compiles and prints its maze; with CM Graphics,
# TMC's julia.cs links against CMSR and TMC's Xlib with the command its
# header gives; with Prism, a C* program compiled with -g links Prism's
# library, and prism -C runs it on the machine. Returns whether julia was
# built.
def run_cstar(console, media)
  maze = run_cs(console, "-o maze #{CS_EXAMPLES}/maze.cs")
  check("cs compiles TMC's maze example", maze.status.zero?, maze.output)
  if maze.status.zero?
    # TMC's main ends without a return value, so the program's status is
    # not judged beyond its ending by exit rather than by a signal.
    ran = console.run_command("./maze < #{CS_EXAMPLES}/themaze > maze.out 2>&1",
                              timeout: time_bound(MAZE_RUN_LIMIT_S))
    shown = console.run_command("cat maze.out", timeout: time_bound(COMMAND_LIMIT_S))
    lines = shown.output.lines(chomp: true)
    check("maze prints research run A's maze and path",
          ran.status < 128 && shown.status.zero? && lines.size == MAZE_LINES &&
            Digest::SHA256.hexdigest(lines.map { |line| "#{line}\n" }.join) == MAZE_SHA256,
          "status #{ran.status}: #{lines.first(6).inspect}")
  end
  run_prism(console) if media.include?("prism12")
  return false unless media.include?("graphics20")

  julia = run_cs(console, "-o julia #{CS_EXAMPLES}/julia.cs -lcmsr-cs -lX11")
  check("cs links TMC's julia.cs with -lcmsr-cs -lX11", julia.status.zero?, julia.output)
  julia.status.zero?
end

# A C* program of ours for Prism: the sum of the coordinates of a shape
# of 8,192 positions, 0 + 1 + ... + 8,191, which Prism runs.
PRISM_PROGRAM = <<~CSTAR
  #include <stdio.h>
  shape [8192]s;
  main() { int:s x; with (s) { x = pcoord(0); printf("%d%c", (+= x), 10); } return 0; }
CSTAR
PRISM_SUM = "33550336"
PRISM_LIMIT_S = 120

# cs -g links Prism's library into the program, and Prism's command
# mode, given "run" and "quit" on its standard input, runs it on the
# machine: it prints the program's sum and the program's exit. Its help
# database is found where the image's resources point
# (Payload::PRISM_HELP_DIR), so it prints nothing about it; with the
# shipped resources Prism prints "Cannot open help database file:" and
# the file at every start. It also reports that it cannot restore a
# terminal its input is not, which this check does not judge.
def run_prism(console)
  type_file(console, "#{CS_WORK}/sum.cs", PRISM_PROGRAM)
  linked = run_cs(console, "-g -o sum sum.cs")
  check("cs -g links a C* program with Prism's library", linked.status.zero?, linked.output)
  return unless linked.status.zero?

  ran = console.run_command("(echo run; echo quit) | prism -C sum",
                            timeout: time_bound(PRISM_LIMIT_S))
  lines = ran.output.lines(chomp: true)
  check("prism -C starts, runs the program on the machine and quits",
        ran.status.zero? && lines.include?("Welcome to Prism, Version 1.2.") &&
          lines.include?(PRISM_SUM) && lines.include?("program exited with 0"),
        ran.output)
  check("prism finds its help database", !ran.output.include?("help database"), ran.output)
end

# ---- the third-party programs -----------------------------------------------

# The third-party programs as the image installs them (design-frontend.md
# section 6.9), each built and run in CS_WORK as research survey section
# 66 ran it. The runs on the primary host took 15 s or less of guest time
# each; the bound is for a loaded host.
EXAMPLES = "/home/examples"
EXAMPLE_RUN_LIMIT_S = 300

# The lines a C* program prints after the run time's attach banner,
# whose second line names the machine.
def after_banner(output)
  lines = output.lines(chomp: true)
  attached = lines.index { |line| line.start_with?("* Attached to ") }
  attached ? lines.drop(attached + 2) : []
end

# Compile ANU's exercise number as exN.cs in CS_WORK, with extra cs
# arguments, run it, and return the CommandResult of the run, or nil
# when it did not compile.
def run_anu_exercise(console, number, extra = "")
  source = "ex#{number}.cs"
  console.run_command("cp #{EXAMPLES}/anu-cstar/EX#{number}.CSTAR #{CS_WORK}/#{source}",
                      timeout: time_bound(COMMAND_LIMIT_S))
  built = run_cs(console, "#{extra} -o ex#{number} #{source}")
  check("cs compiles ANU's exercise #{number}", built.status.zero?, built.output)
  return unless built.status.zero?

  console.run_command("cd #{CS_WORK} && ./ex#{number}", timeout: time_bound(EXAMPLE_RUN_LIMIT_S))
end

# ANU's exercise 1 makes a 512 by 512 shape holding i + j at position
# (i, j) and prints its total, maximum and minimum, where they are, and
# for each value v the number of positions that hold it, v + 1 up to 511
# and 1023 - v above. These lines follow from the program's source; the
# CM printed them in research run A (research survey section 66,
# finding 2). Its total starts from a scalar the program does not set,
# which was 0 there but need not be, so the first line is compared
# without its total (EX1_TOTAL_LINE). Its main returns no value, so its
# status says nothing; its output is the check.
EX1_TOTAL_LINE = /\ATotal = -?\d+, maximum = 1022, minimum = 0\z/

def ex1_lines
  ["The coordinates of the min value are 0 0",
   "The coordinates of the max value are 511 511",
   *(0..1022).map { |value| "#{value}    #{value <= 511 ? value + 1 : 1023 - value}" }]
end

# ANU's exercises 2 and 3 include frandom.h, ANU's own header, which did
# not survive. Ours, written for research run A (research survey section
# 66, finding 2), gives each position p a deterministic value on the
# n-th call, ((p * 7919 + n * 104729) mod 65521) / 65521, so that the
# host can recompute a run.
FRANDOM_H = <<~CSTAR
  static int frandom_calls = 0;
  double:current frandom(void)
  {
      int:current k;
      frandom_calls++;
      k = (pcoord(0) * 7919 + frandom_calls * 104729) % 65521;
      return (double:current)k / 65521.0;
  }
CSTAR

# The n-th frandom value of position p.
def frandom(position, call)
  ((position * 7919) + (call * 104_729)) % 65_521 / 65_521.0
end

# Exercise 2 draws a point (x, y) at each of 65,536 positions, x and y
# frandom's first and second values, and prints four times the share of
# them within distance 1 of the origin, with %g; the host count was
# 53,655 in research run A.
def ex2_line
  inside = (0...65_536).count do |position|
    x = frandom(position, 1)
    y = frandom(position, 2)
    Math.sqrt((x * x) + (y * y)) <= 1
  end
  format("%g is the value of pi", inside * 4.0 / 65_536)
end

# The primes from 16,000 to UIC's sieve's limit, 16,384.
def uic_primes
  (16_000..16_384).select { |n| (2..Integer.sqrt(n)).none? { |d| (n % d).zero? } }
end

# UIC's sieve over 16,384 positions, written for a CM-5, includes
# cm/timers.h, which C* 6.0.3 for the CM-2 lacks; the tape's cstimer.h
# declares its timer functions. With that one include changed, as in
# research run B5 (research survey section 66, finding 4), it prints
# "The next prime number is N" for each prime N from 16,000 to 16,384,
# 38 of them, then its timers' comparison, which shows it ran to its
# end. Its main returns no value, so its status says nothing.
def check_uic_primes(console)
  changed = console.run_command(
    "sed 's,<cm/timers.h>,<cstimer.h>,' #{EXAMPLES}/uic-primes/primes.cs > #{CS_WORK}/uprimes.cs",
    timeout: time_bound(COMMAND_LIMIT_S)
  )
  built = run_cs(console, "-o uprimes uprimes.cs")
  check("cs compiles UIC's sieve with cstimer.h", changed.status.zero? && built.status.zero?,
        built.output)
  return unless built.status.zero?

  ran = console.run_command("cd #{CS_WORK} && ./uprimes", timeout: time_bound(EXAMPLE_RUN_LIMIT_S))
  printed = ran.output.scan(/^The next prime number is (\d+)\r?$/).flatten.map(&:to_i)
  check("UIC's sieve prints the 38 primes from 16,000 to 16,384",
        printed == uic_primes && printed.size == 38 &&
          ran.output.include?("Comparison of CM Elapsed (Wall) and Unix Wall Timers:"),
        printed.inspect)
end

# A row of a MEAN table of PARAGENESIS's report: generations, trials,
# lost, converged, bias, online, offline, best and average.
MEAN_ROW = /\A\s*\d+\s+\d+\s+\d+\s+\d+\s+[\d.]+(?:\s+[\d.e+-]+){4}\s*\z/

# The rows of the first MEAN table in text, as lists of fields.
def mean_table(text)
  lines = text.lines(chomp: true).map { |line| line.delete("\r") }
  start = lines.index { |line| line.strip == "MEAN" }
  return [] unless start

  lines.drop(start + 2).take_while { |line| MEAN_ROW.match?(line) }.map(&:split)
end

# PARAGENESIS's setup answers of its README's sample run: no file
# suffix; "n", a binary rather than a floating-point representation; an
# empty line, which setup reads after that answer without asking for it
# (research survey section 66, finding 2); one experiment, the default;
# 50,000 trials; a population of 8,192; and the defaults for the rest.
PARAGENESIS_ANSWERS = ["", "n", "", "", "50000", "8192", *([""] * 13)].freeze
PARAGENESIS_BUILD_LIMIT_S = 600
PARAGENESIS_RUN_LIMIT_S = 600

# PARAGENESIS, built with its own makefile from a copy of its tree, for
# its test function f6, and run with its README's sample answers: its
# report's MEAN table must be the README's, all seven rows, as in
# research run A. Both tables are read in the guest, from the image's
# copy of the README.
def check_paragenesis(console)
  dir = "#{CS_WORK}/pg"
  copied = console.run_command("rm -rf #{dir} && cp -r #{EXAMPLES}/paragenesis/PARAGENESIS #{dir}",
                               timeout: time_bound(COMMAND_LIMIT_S))
  type_file(console, "#{dir}/answers", PARAGENESIS_ANSWERS.map { |answer| "#{answer}\n" }.join)
  # The steps, each in the copy, up to the first that fails; built is the
  # last step's result. setup's main returns no value, so its status says
  # nothing; it must write its parameter file, in.
  built = copied
  ["cp test.fns/f6.cs . && make setup report", "rm -f in; ./setup < answers; test -s in",
   "make f=f6 ga.f6"].each do |command|
    break unless built.status.zero?

    built = console.run_command("cd #{dir} && #{command}",
                                timeout: time_bound(PARAGENESIS_BUILD_LIMIT_S))
  end
  check("PARAGENESIS builds with its makefile and is set up for f6", built.status.zero?,
        built.output)
  return unless built.status.zero?

  # Neither ga's main nor report's returns a value, so their statuses
  # say nothing; the report's table is the check.
  ran = console.run_command("cd #{dir} && ./ga.f6 < /dev/null > ga.log 2>&1; ./report",
                            timeout: time_bound(PARAGENESIS_RUN_LIMIT_S))
  readme = console.run_command("cat #{dir}/README", timeout: time_bound(COMMAND_LIMIT_S))
  want = mean_table(readme.output)
  got = mean_table(ran.output)
  same = want.size == 7 && got == want
  # On a mismatch, what ga logged and the report's end, since the guest's
  # files go with the image.
  log = console.run_command("tail -20 #{dir}/ga.log", timeout: time_bound(COMMAND_LIMIT_S)) unless same
  check("PARAGENESIS's report has its README's MEAN table", same,
        "#{got.inspect}, README #{want.inspect}\nreport: #{ran.output.lines.last(20).join}" \
        "ga.log: #{log&.output}")
end

# The third-party programs with a result in research survey section 66,
# on an image with C*: ANU's exercises 1 and 2, UIC's sieve and
# PARAGENESIS, each skipped, with a message, without its medium.
THIRD_PARTY_CHECKS = [
  ["anu-ex1", "ANU's exercise 1", :check_anu_ex1],
  ["anu-ex2", "ANU's exercise 2", :check_anu_ex2],
  ["uic-primes", "UIC's sieve", :check_uic_primes],
  ["paragenesis", "PARAGENESIS", :check_paragenesis]
].freeze

def run_third_party(console, media)
  THIRD_PARTY_CHECKS.each do |name, program, method|
    if media.include?(name)
      send(method, console)
    else
      puts "#{TEST_NAME}: skipping #{program}: the image has no #{name}"
    end
  end
end

def check_anu_ex1(console)
  ran = run_anu_exercise(console, 1)
  return unless ran

  total, *rest = after_banner(ran.output)
  check("ANU's exercise 1 prints its maximum, minimum and each value's count",
        EX1_TOTAL_LINE.match?(total.to_s) && rest == ex1_lines,
        [total, *rest.first(3)].inspect)
  puts "ANU's exercise 1 printed: #{total}" if total
end

def check_anu_ex2(console)
  type_file(console, "#{CS_WORK}/frandom.h", FRANDOM_H)
  ran = run_anu_exercise(console, 2, "-I.")
  return unless ran

  check("ANU's exercise 2 prints the host's pi for our frandom.h",
        after_banner(ran.output) == [ex2_line], after_banner(ran.output).inspect)
end

# ---- pictures on a private Xvfb ---------------------------------------------

# The X server of the picture checks: Xvfb, the program CM2_XVFB names,
# with one 8-bit screen, PseudoColor by default, as *Graphics needs
# (research survey section 69), listening on TCP so that the guest
# reaches it through the guest network as host:D, and writing its
# screen to a file in XWD format. Started without -auth, it admits
# connections from this computer's own addresses, 127.0.0.1 among them,
# where QEMU opens the guest's (research survey section 69, finding 1,
# for the same server code in Xephyr; measured with Xvfb): the guest
# and any local program can use it while the test runs, other hosts
# cannot. It holds only the test's pictures. The display number is the
# first free one from XVFB_FIRST_DISPLAY.
XVFB_SCREEN = "1152x900x8"
XVFB_WIDTH = 1152
XVFB_HEIGHT = 900
XVFB_FIRST_DISPLAY = 37
XVFB_DISPLAYS = 20
XVFB_START_LIMIT_S = 10

Xvfb = Data.define(:pid, :display, :screen_path)

# Start Xvfb on the first free display; returns its Xvfb, or nil. A
# server that ended, or whose screen file is missing, did not start:
# another one may hold the display. A server started is stopped again
# unless it is returned, whatever ends the wait.
def start_xvfb(scratch)
  fbdir = File.join(scratch, "xvfb")
  Dir.mkdir(fbdir, 0o700)
  program = ENV.fetch("CM2_XVFB")
  XVFB_DISPLAYS.times do |offset|
    display = XVFB_FIRST_DISPLAY + offset
    next if File.exist?("/tmp/.X#{display}-lock") || port_open?(6000 + display)

    pid = Process.spawn([program, program], ":#{display}", "-listen", "tcp",
                        "-screen", "0", XVFB_SCREEN, "-fbdir", fbdir,
                        in: File::NULL, out: File::NULL,
                        err: File.join(scratch, "xvfb-#{display}.err"))
    xvfb = Xvfb.new(pid: pid, display: display,
                    screen_path: File.join(fbdir, "Xvfb_screen0"))
    started = false
    begin
      started = wait_until(XVFB_START_LIMIT_S) do
        port_open?(6000 + display) && File.file?(xvfb.screen_path) &&
          Process.wait(pid, Process::WNOHANG).nil?
      end
      return xvfb if started
    ensure
      stop_xvfb(xvfb) unless started
    end
  end
  check("Xvfb starts on a free display", false)
  nil
end

def port_open?(port)
  TCPSocket.new("127.0.0.1", port).close
  true
rescue SystemCallError
  false
end

# Stop xvfb: TERM, then KILL if it has not ended within
# XVFB_START_LIMIT_S.
def stop_xvfb(xvfb)
  Process.kill("TERM", xvfb.pid)
  return if wait_until(XVFB_START_LIMIT_S) { Process.wait(xvfb.pid, Process::WNOHANG) }

  Process.kill("KILL", xvfb.pid)
  Process.wait(xvfb.pid)
rescue Errno::ESRCH, Errno::ECHILD
  nil
end

# The screen file: an XWD dump (X11/XWDFile.h): a header of 25 32-bit
# big-endian words, the first its own length with the window name; the
# colormap, 12 bytes per entry; then the pixels, a row of bytes_per_line
# bytes each. The checks read an 8-bit ZPixmap screen of Xvfb's size and
# take its pixel values, which on a PseudoColor screen are colormap
# indices; returns them as one string, row by row, or nil when the file
# is not such a screen.
XWD_VERSION = 7
XWD_ZPIXMAP = 2

def screen_pixels(path)
  data = File.binread(path)
  return nil if data.bytesize < 100

  words = data.unpack("N25")
  header_bytes, version, format, depth, width, height = words[0, 6]
  bits_per_pixel, bytes_per_line, colors = words[11], words[12], words[19]
  return nil unless version == XWD_VERSION && format == XWD_ZPIXMAP && depth == 8 &&
                    bits_per_pixel == 8 && width == XVFB_WIDTH && height == XVFB_HEIGHT &&
                    bytes_per_line >= width

  start = header_bytes + colors * 12
  return nil if data.bytesize < start + bytes_per_line * height

  Array.new(height) { |row| data.byteslice(start + row * bytes_per_line, width) }.join
end

# What a screen shows, for its check: the number of pixels other than 0,
# the screen's background (measured: Xvfb's empty 8-bit screen is all
# 0), and the SHA-256 of every pixel.
Picture = Data.define(:drawn, :sha256)

def picture(pixels)
  Picture.new(drawn: pixels.bytesize - pixels.count("\0"),
              sha256: Digest::SHA256.hexdigest(pixels))
end

# Read the screen every SCREEN_POLL_S seconds until it shows expected or
# limit_s seconds, already scaled, pass; returns the last Picture seen,
# or nil when the file never held a screen.
SCREEN_POLL_S = 5

def wait_for_picture(xvfb, expected, limit_s)
  ends_at = Process.clock_gettime(Process::CLOCK_MONOTONIC) + limit_s
  seen = nil
  loop do
    pixels = screen_pixels(xvfb.screen_path)
    seen = picture(pixels) if pixels
    return seen if seen == expected ||
                   Process.clock_gettime(Process::CLOCK_MONOTONIC) + SCREEN_POLL_S > ends_at

    sleep SCREEN_POLL_S
  end
end

# julia, run with the X display named, offers it as "D" in CMSR's menu
# and draws its 512 by 512 picture in a window at (1, 1), each pixel the
# low eight bits of its point's iteration count. Measured with this
# test's commands on the primary host, on the machine of CONFIG: the
# picture came about 4.5 minutes after the
# menu's answer; 260,302 pixels are not 0; and the window equals the red
# channel of research run X2's julia on a 24-bit screen
# (historical/qemu/runs/apps-1, X2-gfx8k/host-xwd/julia.xwd.zst) in
# 262,123 of its 262,144 pixels. The program then waits for Return.
JULIA_PICTURE = Picture.new(
  drawn: 260_302,
  sha256: "1635c9b770484fe95c335b31fa4f97effa112cf5619595d5caa04d66fd6e274b"
)
JULIA_MENU = /Choose a display \(`D' or `X'\): \z/
JULIA_LIMIT_S = 900

def draw_julia(console, xvfb)
  deadline = StepDeadline.start("julia", JULIA_LIMIT_S)
  console.type_line("cd #{CS_WORK} && DISPLAY=host:#{xvfb.display} ./julia",
                    timeout: deadline.seconds_left)
  # The program prints its menu only once it reads the answer, which
  # the terminal holds until then.
  console.type_line("D", timeout: deadline.seconds_left)
  console.expect(JULIA_MENU, timeout: deadline.seconds_left)
  seen = wait_for_picture(xvfb, JULIA_PICTURE, deadline.seconds_left)
  check("julia draws its picture on the 8-bit screen", seen == JULIA_PICTURE, seen.inspect)
  console.type_line("", timeout: deadline.seconds_left)
  console.wait_for_prompt(timeout: deadline.seconds_left)
end

# *Graphics: TMC's test-draw-circles draws ten circles, 572 pixels of
# colormap slot 255 on slot 0, in a window of 256 by 256 at (0, 0), as
# research survey section 69 (finding 5) measured on Xephyr and checked
# against the host's single-precision computation; the screen's SHA-256
# was measured with this test's forms on the primary host.
CIRCLES_PICTURE = Picture.new(
  drawn: 572,
  sha256: "dffdfce1385550028fbe1518159e450fd6f8944099fa82831c72be00744dd0f2"
)
GRAPHICS_LIMIT_S = 300

def draw_circles(console, xvfb)
  deadline = StepDeadline.start("the *Graphics session", GRAPHICS_LIMIT_S)
  console.type_line(START_STARLISP, timeout: deadline.seconds_left)
  console.expect(LISP_PROMPT, timeout: deadline.seconds_left)
  steps = [
    LispStep.new(name: "*Lisp's package", form: "(*lisp)", output: nil),
    LispStep.new(name: "the attachment", form: "(cm:attach)", output: "8192\n:SINGLE-USER"),
    LispStep.new(name: "the cold boot in a grid of 256 by 256",
                 form: "(*cold-boot :initial-dimensions (list 256 256))", output: nil),
    LispStep.new(name: "a window of 8 bits on Xvfb",
                 form: "(*g:create-display-window :display-window-type :xwindow " \
                       ":physical-device-pointer \"host:#{xvfb.display}\" " \
                       ":desired-width 256 :desired-height 256)",
                 output: "#<XWINDOW DISPLAY-WINDOW host:#{xvfb.display}.0 " \
                         "\"Generic Display Window 1\" (selected)>\n8\n256\n256"),
    LispStep.new(name: "test-draw-circles", form: "(*lisp-i::test-draw-circles)", output: "NIL")
  ]
  # The window goes when the band quits, so the screen is read first.
  run_lisp_steps(console, steps, deadline) do
    seen = wait_for_picture(xvfb, CIRCLES_PICTURE, time_bound(4 * SCREEN_POLL_S))
    check("*Graphics draws TMC's circles on the 8-bit screen", seen == CIRCLES_PICTURE,
          seen.inspect)
  end
end

# At the root shell of the acceptance run: the checks of the optional
# packages the image was built with, each skipped with a message
# without its medium, and the pictures with xvfb, an Xvfb, or else
# skipped with a message.
def run_optional(console, media, xvfb)
  julia = false
  if media.include?("cstar603")
    julia = run_cstar(console, media)
    run_third_party(console, media)
  else
    puts "#{TEST_NAME}: skipping the C*, CMSR, Prism and third-party checks: " \
         "the image has no C*"
  end
  unless xvfb
    puts "#{TEST_NAME}: skipping the pictures: no Xvfb runs (CM2_XVFB unset, " \
         "or its start failed above)"
    return
  end

  if julia
    draw_julia(console, xvfb)
  else
    puts "#{TEST_NAME}: skipping julia's picture: the image cannot build it"
  end
  draw_circles(console, xvfb)
end

# The acceptance run: a batch run of the image, multi-user, with the
# guest network when an Xvfb serves the picture checks.
def acceptance_run(scratch, image, media, xvfb)
  run_dir = make_run_dir(scratch, "acceptance")
  network = xvfb ? ["-N"] : []
  launcher = start_cm2(scratch, ["run", "-g", image, "-c", CONFIG, "-w", run_dir,
                                 *network],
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
      run_starlisp(console)
      run_optional(console, media, xvfb)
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
xvfb = nil
begin
  output = File.join(scratch, "image")
  if build_image(scratch, output)
    xvfb = start_xvfb(scratch) if ENV.fetch("CM2_XVFB", "") != ""
    acceptance_run(scratch, output, built_from(output), xvfb)
  end
ensure
  stop_xvfb(xvfb) if xvfb
  FileUtils.rm_rf(scratch)
end

finish(TEST_NAME)

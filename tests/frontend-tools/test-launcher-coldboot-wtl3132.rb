#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Cold boot end to end on the first machine with FPUs, the shipped
# cm2-8k-wtl3132.conf: 8,192 processors on one sequencer with a WTL3132
# in every node, and Paris floating point on it, bit for bit. The test
# types the Paris program paris-float
# (tests/data/guest-programs/paris-float.c) into the guest and compiles
# it there against the Paris library. Then a plain "cmattach
# /usr/tmp/paris-float" attaches the one sequencer, cold boots it and
# runs the program, which prints single- and double-precision results at
# five processors and a global sum as hex words; each word must equal
# the one computed below. cmattach's memory line reports "32 bit
# floating point", which follows cold boot's FPU probe rather than the
# configuration file: on a machine whose probe disagrees with the file,
# cold boot warns and the line reports what the probe found
# (historical/qemu/runs/fpu-1, README, "Banner and FPU probe"). The
# control store at the run's end is the one cm2-emu's own loader builds.
# coldboot-support.rb gives the run, its checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-wtl3132.rb

require_relative "coldboot-support"

# The machine's processors, cm2-8k-wtl3132.conf's machine.processors, a
# power of two, and the processors paris-float samples: the first three,
# one past the middle and the last.
PROCESSORS = 8192
SAMPLE_PROCESSORS = [0, 1, 2, 4097, 8191].freeze

# What paris-float prints is compared with IEEE 754 arithmetic, rounding
# to nearest even, computed here. On this machine Paris's single add,
# subtract, multiply and divide, and every double operation, square root
# included, gave the correctly rounded result at every word the FPU
# run's programs printed (historical/qemu/runs/fpu-1,
# analysis/ieee-comparison.txt, on out3132/cmd4.out and cmd20.out).
# *Inference:* the historical machine printed the same words. That run
# measured cm2-emu, which runs TMC's routines on its WTL3132 model; no
# output of a real WTL3132 machine is at hand to compare. Division is
# the operation most in doubt: the WTL3132 divides by a seed table and
# two Newton-Raphson iterations (manual section 6.3), which need not
# round correctly at every operand.
#
# Ruby's Float is an IEEE double, so a double operation here is the IEEE
# one; Math.sqrt is correctly rounded, as IEEE 754 requires. Ruby
# computes a single operation on two singles in double, rounding the
# exact result to double, and single() then rounds that to single. The
# two roundings give the same single as rounding the exact result once,
# for add, subtract, multiply, divide and square root, because a
# double's 53-bit significand has at least 2 * 24 + 2 bits [Figueroa,
# "When is double rounding innocuous?", ACM SIGNUM Newsletter 30(3),
# 1995].

# The single nearest x, and the words of a single and of a double as
# paris-float prints them: lowercase hex, most significant digit first.
def single(x) = [x].pack("g").unpack1("g")
def single_word(x) = format("%08x", [x].pack("g").unpack1("N"))
def double_word(x) = format("%016x", [x].pack("G").unpack1("Q>"))

# The single-precision square root is not IEEE's on this machine. The
# WTL3132 has no square-root operation (manual section 6.3), and the
# words below, which the guest printed for the ten operands paris-float
# takes roots of, are 1 or 2 units in the last place below the correctly
# rounded root at seven of them (historical/qemu/runs/fpu-1,
# out3132/cmd4.out and cmd20.out; analysis/ieee-comparison.txt).
# *Inference:* they are the results of TMC's routine for the WTL3132, a
# cubic approximation of 1/sqrt(x), two Newton steps and a final
# multiply [ARC61 tape 2, cm-optional
# paris/hardware/fp/wtl3132/f6101/float-sqrt.lisp], which cm2-emu runs
# as the historical machine did: that routine simulated on the host,
# with each WTL3132 multiply-add rounded once, after the add, as the
# part does (manual section 6.3 [CMIS p. 9; WTL3132 p. 43]), gives the
# same ten words (historical/qemu/runs/fpu-1, scripts/wtl3132-sqrt-sim.rb
# and analysis/wtl3132-sqrt-sim.txt). No measurement of a real WTL3132
# machine confirms them.
WTL3132_SINGLE_SQRT_WORDS = {
  1.0 => 0x3f7fffff,
  2.0 => 0x3fb504f2,
  3.0 => 0x3fddb3d7,
  4.0 => 0x3fffffff,
  7.0 => 0x402953fd,
  9.0 => 0x40400000,
  4098.0 => 0x428007fe,
  8192.0 => 0x42b504f2,
  16_793_604.0 => 0x45800fff,
  67_108_864.0 => 0x45ffffff
}.freeze

# The machine's single square root of x, one of the operands above.
def wtl3132_single_sqrt(x)
  [WTL3132_SINGLE_SQRT_WORDS.fetch(x)].pack("N").unpack1("g")
end

# Processor id's single a = id + 1 and d = 3 / a.
def single_a(id) = single(id + 1.0)
def single_d(id) = single(3.0 / single_a(id))

# Processor id's single fields, in the order paris-float prints them,
# named as it names them: s and s1 are the same root taken out of place
# and in place, and ctx holds 7, whose root only processor 2 takes.
def single_fields(id)
  a = single_a(id)
  b = 3.0
  q = single(a / b)
  s = wtl3132_single_sqrt(a)
  m = single(q * s)
  c = single(m + q)
  t = single(c - a)
  d = single_d(id)
  sq = single(a * a)
  r = wtl3132_single_sqrt(sq)
  ctx = id == 2 ? wtl3132_single_sqrt(7.0) : 7.0
  { "f_a" => a, "f_b" => b, "f_q" => q, "f_s" => s, "f_s1" => s,
    "f_m" => m, "f_c" => c, "f_t" => t, "f_d" => d, "f_sq" => sq,
    "f_r" => r, "f_ctx" => ctx }
end

# Processor id's double fields, in the order paris-float prints them.
def double_fields(id)
  a = id + 1.0
  b = 3.0
  q = a / b
  s = Math.sqrt(a)
  m = q * s
  c = m + q
  t = c - a
  d = b / a
  { "d_a" => a, "d_b" => b, "d_q" => q, "d_s" => s, "d_m" => m,
    "d_c" => c, "d_t" => t, "d_d" => d }
end

# The global sum of singles, values one per processor in processor
# order, as a binary tree: neighbours in pairs, then neighbouring pairs'
# sums, and so on, each sum rounded to single. TMC's WTL3132 global add
# reduces in that shape. Within a node it combines the 32 values in the
# FPU's register file as a binary tree, register k with register k + 1,
# then k + 2, k + 4, k + 8 and k + 16; across nodes it combines one cube
# dimension at a time, each step exchanging the partial sums over the
# next dimension of the cube [ARC61 tape 2, cm-optional
# paris/hardware/fp/wtl3132/f6101/wtl-float-globals.lisp,
# weitek-register-file-combine and ocmi::wtl3132-global-float-add].
# *Inference:* register k holds the node's processor k, and the
# dimensions follow the send address's bits from the lowest up, which
# makes the tree's leaves processor order. This order gives 41e61dd6,
# the word the guest printed (historical/qemu/runs/fpu-1,
# out3132/cmd4.out).
def pairwise_single_sum(values)
  sums = values
  sums = sums.each_slice(2).map { |x, y| single(x + y) } while sums.size > 1
  sums.first
end

# A line of paris-float's output: its name, then one word per sampled
# processor.
def field_line(name, words) = [name, *words].join(" ")

# Every line paris-float prints, in order: the sampled processors, the
# single fields, the global sum of the single d and the double fields.
def expected_paris_float_lines
  singles = SAMPLE_PROCESSORS.map { |id| single_fields(id) }
  doubles = SAMPLE_PROCESSORS.map { |id| double_fields(id) }
  single_lines = singles.first.keys.map do |name|
    field_line(name, singles.map { |fields| single_word(fields[name]) })
  end
  double_lines = doubles.first.keys.map do |name|
    field_line(name, doubles.map { |fields| double_word(fields[name]) })
  end
  sum_d = pairwise_single_sum((0...PROCESSORS).map { |id| single_d(id) })

  [field_line("procs", SAMPLE_PROCESSORS), *single_lines,
   field_line("f_sum_d", [single_word(sum_d)]), *double_lines]
end

# paris-float as the attached program, an AttachedProgram of
# coldboot-support.rb. The test types its source into the guest and
# compiles it there with the guest's cc, as the FPU run built its Paris
# programs, against the runtime's Paris library, whose header is the
# guest's /usr/include/cm/paris.h and whose archive is in /usr/local/lib
# (research survey section 11; historical/qemu/runs/fpu-1, README, "What
# ran"). Source and program go in /usr/tmp: the research disk's root
# file system fills after two statically linked Paris programs
# (historical/qemu/runs/fpu-1, README, item 6), and every run starts
# from a fresh copy of the disk.
class ParisFloatProgram
  SOURCE_PATH = File.expand_path("../data/guest-programs/paris-float.c",
                                 __dir__)
  GUEST_SOURCE = "/usr/tmp/paris-float.c"
  PATH = "/usr/tmp/paris-float"
  COMPILE = "cc -o #{PATH} #{GUEST_SOURCE} -L/usr/local/lib -lparis -lm"

  def initialize(expected_lines)
    @expected_lines = expected_lines
  end

  def path = PATH

  # Type the source and compile it, both within deadline; whether the
  # program was built. The console types printable ASCII alone, so each
  # tab of the source becomes a space, which changes nothing the
  # compiler reads.
  def install(console, deadline)
    type_file(console, GUEST_SOURCE, File.read(SOURCE_PATH).tr("\t", " "),
              deadline: deadline)
    compiled = console.run_command(COMPILE, timeout: deadline.seconds_left)
    built = compiled.status.zero?
    check("the guest's cc compiles paris-float against the Paris library",
          built, "status #{compiled.status}")
    built
  end

  # Each expected line was printed, word for word, and the lines are
  # exactly the expected ones, in order, with nothing else among them. A
  # differing line is reported by the positions of its differing words,
  # without the words the guest printed, which the console's tail holds.
  def check_output(lines)
    printed_by_name = lines.to_h { |line| [line.split.first, line] }
    @expected_lines.each do |expected|
      name = expected.split.first
      printed = printed_by_name[name]
      check("paris-float prints #{expected}", printed == expected,
            difference(expected, printed))
    end
    check("paris-float prints exactly the expected lines, in order",
          lines == @expected_lines,
          "lines printed: #{lines.size}, expected: #{@expected_lines.size}")
  end

  private

  # Where a printed line differs from the expected one: the positions of
  # its differing words, counted from 1 after the name.
  def difference(expected, printed)
    return "no line of that name" if printed.nil?

    expected_words = expected.split.drop(1)
    printed_words = printed.split.drop(1)
    return "#{printed_words.size} words printed" if
      printed_words.size != expected_words.size

    positions = expected_words.each_index.reject do |index|
      expected_words[index] == printed_words[index]
    end
    "words #{positions.map { |index| index + 1 }.join(', ')} differ"
  end
end

# The banner of the one sequencer's 8,192 processors, as on cm2-8k.conf,
# and the memory line of a machine whose probe found WTL3132s, as the FPU
# run's console holds them (historical/qemu/runs/fpu-1, README, "Banner
# and FPU probe").
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-wtl3132",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-8k-wtl3132.conf"),
    attach_options: [],
    banner: "Attached to 8192 CM2 processors on sequencer 0, microcode " \
            "version 6104",
    memory_line: "64K of memory with 32 bit floating point. Paris safety " \
                 "is off.",
    attached_program: ParisFloatProgram.new(expected_paris_float_lines),
    attached_sequencers: [0]
  )
)

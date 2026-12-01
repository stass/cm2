#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests register-uses.rb on synthetic listing lines, nothing taken from the
# recovered material: each kind of use it tells apart, a field the line
# leaves out read as 0, decimal fields with leading zeros, entry comments
# folded into their routine, a faulty word's explanation line kept apart
# from the routine names, names kept printable, the bounds on the
# listing's size, its lines and its routines, and the program's
# refusals, run bounded (test-support.rb).
#
#   test-register-uses.rb
#
# Each check prints one line. Exit status: 0 when every check passes, 1
# when one fails.

require "tmpdir"
require_relative "test-support"
require_relative "register-uses"

TOOL = File.join(__dir__, "register-uses.rb")

# A word line in cm2-dis's form: address, pool index, four hexadecimal
# words, then the fields given.
def word(address, fields)
  "#{address} [#{address}] 00000000 00000000 00000000 00000000  " \
    "#{fields}\n"
end

LINES = [
  "; DISPATCH-CYCLE-A\n",
  word(0, "DP-SOURCE=5(DA) DP-ALU=4(AND) DP-DESTINATION=11(RAMF) " \
          "DP-A=0x28 DP-B=0x1 DBUS-SRC-SEL=1(IFIFO)"),
  "; SETUP\n",
  word(1, "DP-SOURCE=7(DZ) DP-ALU=3(OR) DP-DESTINATION=11(RAMF) DP-B=0x28 " \
          "DBUS-SRC-SEL=11(LIT)"),
  "; MASKER\n",
  word(2, "DP-SOURCE=5(DA) DP-ALU=4(AND) DP-DESTINATION=11(RAMF) " \
          "DP-A=0x28 DP-B=0x2 DBUS-SRC-SEL=1(IFIFO)"),
  "; MASKER, after the FIFO pops\n",
  word(3, "DP-SOURCE=5(DA) DP-ALU=4(AND) DP-A=0x28 DP-B=0x3"),
  "; READER\n",
  word(4, "DP-SOURCE=3(ZB) DP-ALU=3(OR) DP-DESTINATION=9(NOP) DP-B=0x28"),
  word(5, "DP-SOURCE=5(DA) DP-ALU=3(OR) DP-DESTINATION=9(NOP) DP-A=0x28 " \
          "DBUS-SRC-SEL=1(IFIFO)"),
  "; IDLE\n",
  word(6, "DP-SOURCE=2(ZQ) DP-DESTINATION=9(NOP) DP-A=0x28 DP-B=0x28"),
  word(7, "DP-SOURCE=7(DZ) DP-DESTINATION=8(QREG) DP-B=0x28"),
  "; IMPLICIT\n",
  word(8, "DP-B=0x28"),
  "   9 unmapped\n"
].freeze

def check_uses(checks)
  uses = register_uses(LINES, 40)
  checks.check("a dispatch cycle's mask", uses.masks["DISPATCH-CYCLE-A"] == 1,
               uses.masks.inspect)
  checks.check("an entry comment folds into its routine",
               uses.masks["MASKER"] == 2 &&
               !uses.masks.key?("MASKER, after the FIFO pops"),
               uses.masks.inspect)
  checks.check("an omitted D-bus field is IFIFO-SWAP, a FIFO source",
               uses.masks["MASKER"] == 2, uses.masks.inspect)
  checks.check("reads that are no mask",
               uses.other_reads == { "READER" => 2 }, uses.other_reads.inspect)
  checks.check("writers, an omitted destination being code 0, which loads B",
               uses.writes.keys == %w[SETUP IMPLICIT],
               uses.writes.inspect)
  checks.check("ports a source or destination does not use are no use",
               !uses.writes.key?("IDLE") && !uses.other_reads.key?("IDLE"),
               "#{uses.writes.inspect} #{uses.other_reads.inspect}")
  checks.check("a listing without words is refused",
               register_uses(["; ONLY\n", "   1 unmapped\n"], 40).nil?, "")
  check_line_forms(checks)
  check_routine_bound(checks)
  hostile = ["; BAD\e[2J\xff\n".b, word(0, "DP-B=0x28")]
  checks.check("bytes outside printable ASCII in a name become ?",
               register_uses(hostile, 40).writes.keys == ["BAD?[2J?"],
               register_uses(hostile, 40).writes.inspect)
  lines = report(uses, %w[MASKER IDLE])
  checks.check("the report counts the masks apart from the dispatch cycles",
               lines.include?("other routines masking a FIFO word: 1, 2 " \
                              "words") &&
               lines.include?("MASKER: 2 masking words") &&
               lines.include?("IDLE: 0 masking words"), lines.inspect)
end

# The forms of line cm2-dis prints besides plain words and routine names.
def check_line_forms(checks)
  faulty = ["; WRITER\n", word(0, "DP-B=0x28"), ";   even parity\n",
            word(1, "DP-B=0x28")]
  uses = register_uses(faulty, 40)
  checks.check("a faulty word's explanation names no routine",
               uses.writes == { "WRITER" => 2 }, uses.writes.inspect)
  suffixed = ["; A,B\n", word(0, "DP-B=0x28"), "; A,B, IMP entry\n",
              word(1, "DP-B=0x28")]
  uses = register_uses(suffixed, 40)
  checks.check("only cm2-dis's entry suffixes are folded, not any comma",
               uses.writes == { "A,B" => 2 }, uses.writes.inspect)
  zeros = ["; ZEROS\n", word(0, "DP-DESTINATION=08 DP-B=0x28"),
           word(1, "DP-DESTINATION=011 DP-B=040")]
  uses = register_uses(zeros, 40)
  checks.check("a decimal field with leading zeros is read in base 10",
               uses.writes == { "ZEROS" => 1 }, uses.writes.inspect)
  refused = begin
    register_uses(["; TWO WORDS\n", word(0, "DP-B=0x28")], 40)
    nil
  rescue InputError => e
    e.message
  end
  checks.check("a comment line of no form cm2-dis prints is refused",
               refused == "line 1: a comment line of no form cm2-dis prints",
               refused.inspect)
end

# More routine names than a control store has addresses are refused.
def check_routine_bound(checks)
  names = (0..MAX_ROUTINES).map { |i| "; R#{i}\n" }
  refused = begin
    register_uses(names + [word(0, "DP-B=0x28")], 40)
    nil
  rescue InputError => e
    e.message
  end
  checks.check("more than MAX_ROUTINES routine names are refused",
               refused&.include?("more than #{MAX_ROUTINES} routines"),
               refused.inspect)
  uses = register_uses(names.drop(1) + [word(0, "DP-B=0x28")], 40)
  checks.check("MAX_ROUTINES routine names are accepted",
               uses.writes.keys == ["R#{MAX_ROUTINES}"], uses.writes.inspect)
end

# The bounds on the listing file: its size and its line length.
def check_file_bounds(checks, dir)
  longest = File.join(dir, "longest")
  File.write(longest, ";   #{'x' * (MAX_LINE - 4)}\n#{LINES.join}")
  run = run_bounded(TOOL, [longest, "40", "MASKER"])
  problems = run_problems(run, "register-uses", status: 0, error: nil,
                          output: /^MASKER: 2 masking words$/)
  checks.check("program: a line of MAX_LINE bytes is read", problems.empty?,
               problems.join("; "))
  long = File.join(dir, "long")
  File.write(long, "#{LINES.join};   #{'x' * (MAX_LINE - 3)}\n")
  run = run_bounded(TOOL, [long, "40"])
  problems = run_problems(run, "register-uses", status: 2,
                          error: /longer than #{MAX_LINE} bytes/,
                          output: /\A\z/)
  checks.check("program: a longer line is refused", problems.empty?,
               problems.join("; "))
  large = File.join(dir, "large")
  File.open(large, "wb") { |io| io.truncate(MAX_LISTING + 1) } # sparse
  run = run_bounded(TOOL, [large, "40"])
  problems = run_problems(run, "register-uses", status: 2,
                          error: /larger than #{MAX_LISTING} bytes/,
                          output: /\A\z/)
  checks.check("program: a listing over MAX_LISTING bytes is refused",
               problems.empty?, problems.join("; "))
end

def check_program(checks)
  Dir.mktmpdir do |dir|
    listing = File.join(dir, "listing")
    File.write(listing, LINES.join)
    run = run_bounded(TOOL, [listing, "40", "MASKER"])
    problems = run_problems(run, "register-uses", status: 0, error: nil,
                            output: /^MASKER: 2 masking words$/)
    checks.check("program: a listing is read", problems.empty?,
                 problems.join("; "))
    run = run_bounded(TOOL, [listing, "64"])
    problems = run_problems(run, "register-uses", status: 2, error: /usage/,
                            output: /\A\z/)
    checks.check("program: a register out of range is refused",
                 problems.empty?, problems.join("; "))
    empty = File.join(dir, "empty")
    File.write(empty, "; ONLY\n")
    run = run_bounded(TOOL, [empty, "40"])
    problems = run_problems(run, "register-uses", status: 2,
                            error: /no word line/, output: /\A\z/)
    checks.check("program: a listing without words is refused",
                 problems.empty?, problems.join("; "))
    run = run_bounded(TOOL, [File.join(dir, "missing"), "40"])
    problems = run_problems(run, "register-uses", status: 2,
                            error: /missing.*No such file/, output: /\A\z/)
    checks.check("program: a listing that cannot be read is refused",
                 problems.empty?, problems.join("; "))
    check_file_bounds(checks, dir)
  end
end

checks = Checks.new
check_uses(checks)
check_program(checks)
exit(checks.finish)

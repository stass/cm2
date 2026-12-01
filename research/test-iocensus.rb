#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests iocensus.rb on synthetic listings in the form ucdecode.rb's show
# prints, nothing taken from the recovered material: each count it keeps,
# a field the line leaves out read as 0, an explanation line kept apart
# from the counts, the refusal of every line of no form show prints, of
# misplaced explanation lines, of fields given twice or past their width,
# and of records that do not cover a whole layout once and in order, and
# the program's exit statuses and bounds, run bounded (test-support.rb).
#
#   test-iocensus.rb
#
# Each check prints one line. Exit status: 0 when every check passes, 1
# when one fails.

require "tmpdir"
require_relative "test-support"
require_relative "iocensus"

TOOL = File.join(__dir__, "iocensus.rb")

# The word lines of the synthetic layout, by address, and the
# explanation line after one of them, which holds field-like text that
# must not be counted.
WORDS = {
  10 => "IO-CNTL-SF=1(READ-REG) LIT-VERT=2",
  11 => "IO-CNTL-SF=2(WRITE-REG) CM-OP-SF=1(LOADA)",
  12 => "IO-CNTL-SF=4 CM-OP-SF=1(LOADA)",
  13 => "IO-CNTL-SF=3 CM-OP-SF=3(STORE) SPRINT-OP-SF=1(SOP)",
  14 => "YBUS-DEST-SEL=7",
  15 => "YBUS-DEST-SEL=7 IO-CNTL-SF=5",
  16 => "CM-OP-SF=4(READ) SPRINT-OP-SF=2",
  17 => "CM-OP-SF=4(READ) IO-CNTL-SF=1",
  18 => "IO-CNTL-SF=7",
  19 => "",
  20 => "DP-A=0x28 NA-SF=0x1f00"
}.freeze
EXPLANATIONS = { 19 => "CM-OP-SF=4 IO-CNTL-SF=2 is undefined; even parity" }
               .freeze

# A word line as show prints it: address, pool index, four words, fields.
def word_line(address, fields)
  format("%5d [%d] 00000000 00000000 00000000 00000000  %s\n", address,
         address, fields)
end

# A whole layout's listing: the word lines words gives, each followed by
# its explanation if it has one, every other address unmapped.
def listing(words = WORDS, explanations = EXPLANATIONS)
  ADDRESSES.times.flat_map do |a|
    next [format("%5d unmapped\n", a)] unless words.key?(a)

    lines = [word_line(a, words[a])]
    lines << ";   #{explanations[a]}\n" if explanations.key?(a)
    lines
  end
end

# The message io_census refuses lines with, or nil when it accepts them.
def refusal(lines)
  io_census(lines)
  nil
rescue InputError => e
  e.message
end

def check_counts(checks)
  lines = report(io_census(listing))
  expected = [
    "mapped words: 11",
    "IO-CNTL 1 (READ-REG): 2", "IO-CNTL 2 (WRITE-REG): 1",
    "IO-CNTL 3 (READ-BLOCK-A): 1", "IO-CNTL 4 (WRITE-BLOCK-A): 1",
    "IO-CNTL 5 (READ-BLOCK-B): 1", "IO-CNTL 6 (WRITE-BLOCK-B): 0",
    "IO-CNTL 7 (reserved 7): 1",
    "register commands: 3, with a CM opcode: 2, with a SPRINT opcode: 0",
    "block commands: 3, with a SPRINT opcode: 1; CM opcodes: LOADA 1, " \
    "NOP 1, STORE 1",
    "loads of the I/O select: 2, with an I/O command: 1",
    "READ words: 2, with a SPRINT opcode: 1, with an I/O command: 1"
  ]
  checks.check("every count, omitted fields read as 0 and the " \
               "explanation's text left out", lines == expected,
               (lines - expected).inspect)
end

def check_explanations(checks)
  whole = listing
  first = [";   even parity\n", *whole]
  checks.check("an explanation before any word line is refused",
               refusal(first) == "line 1: an explanation line that " \
                                 "follows no word line",
               refusal(first).inspect)
  after_unmapped = whole.dup.insert(1, ";   even parity\n")
  checks.check("an explanation after an unmapped address is refused",
               refusal(after_unmapped)&.start_with?("line 2: an " \
                                                    "explanation line"),
               refusal(after_unmapped).inspect)
  index = whole.index(";   #{EXPLANATIONS[19]}\n")
  twice = whole.dup.insert(index + 1, ";   even parity\n")
  misplaced = "an explanation line that follows no word line"
  checks.check("a second explanation after one word is refused",
               refusal(twice)&.include?(misplaced), refusal(twice).inspect)
  named = whole.dup.insert(index + 1, "; NAME\n")
  checks.check("a comment line of another form is refused",
               refusal(named)&.include?(misplaced), refusal(named).inspect)
end

def check_line_forms(checks)
  whole = listing
  {
    "a line of no form show prints" => ["hello\n", "no record show prints"],
    "an empty line" => ["\n", "no record show prints"],
    "an address of six digits" => ["100000 unmapped\n",
                                   "no record show prints"],
    "a word line with three words" =>
      ["    5 [5] 00000000 00000000 00000000  IO-CNTL-SF=1\n",
       "no record show prints"],
    "a token of no field form" => [word_line(5, "IO-CNTL-SF"), "is no field"],
    "a field given twice" => [word_line(5, "IO-CNTL-SF=1 IO-CNTL-SF=2"),
                              "IO-CNTL-SF twice"],
    "a counted field past its width" => [word_line(5, "CM-OP-SF=8"),
                                         "CM-OP-SF=8 is past 7"],
    "a code name with a space" => [word_line(5, "CM-OP-SF=1(LO ADA)"),
                                   "is no field"]
  }.each do |what, (line, message)|
    lines = whole.dup
    lines[5] = line
    checks.check("#{what} is refused", refusal(lines)&.include?(message),
                 refusal(lines).inspect)
  end
end

def check_coverage(checks)
  whole = listing
  checks.check("a listing without records is refused",
               refusal([]) == "no record", refusal([]).inspect)
  truncated = whole[0...-1]
  checks.check("a listing that stops short of 65,535 is refused",
               refusal(truncated) == "the records cover addresses 0 to " \
                                     "65534, not 0 to 65535",
               refusal(truncated).inspect)
  gap = whole.reject { |line| line == format("%5d unmapped\n", 100) }
  checks.check("a missing address is refused",
               refusal(gap)&.end_with?("address 101 where 100 was expected"),
               refusal(gap).inspect)
  repeated = whole.dup.insert(6, whole[5])
  checks.check("a repeated address is refused",
               refusal(repeated)&.end_with?("address 5 where 6 was expected"),
               refusal(repeated).inspect)
  shifted = whole.map do |line|
    line.sub(/\A *\d+/) { |a| format("%5d", a.to_i + 1) }
  end
  checks.check("a listing that starts past address 0 is refused",
               refusal(shifted) == "line 1: address 1 where 0 was expected",
               refusal(shifted).inspect)
end

# The program's statuses, diagnostics and bounds.
def check_program(checks)
  Dir.mktmpdir do |dir|
    good = File.join(dir, "good")
    File.write(good, listing.join)
    run = run_bounded(TOOL, [good])
    problems = run_problems(run, "iocensus", status: 0, error: nil,
                            output: /^READ words: 2, with a SPRINT opcode: 1/)
    checks.check("program: a whole layout is counted", problems.empty?,
                 problems.join("; "))
    run = run_bounded(TOOL, [])
    problems = run_problems(run, "iocensus", status: 2, error: /usage/,
                            output: /\A\z/)
    checks.check("program: no argument is a usage error", problems.empty?,
                 problems.join("; "))
    run = run_bounded(TOOL, [File.join(dir, "missing")])
    problems = run_problems(run, "iocensus", status: 2,
                            error: /missing.*No such file/, output: /\A\z/)
    checks.check("program: a listing that cannot be read is refused",
                 problems.empty?, problems.join("; "))
    short = File.join(dir, "short")
    File.write(short, listing[0...-1].join)
    run = run_bounded(TOOL, [short])
    problems = run_problems(run, "iocensus", status: 2,
                            error: /cover addresses 0 to 65534/,
                            output: /\A\z/)
    checks.check("program: a truncated listing is refused, printing no " \
                 "counts", problems.empty?, problems.join("; "))
    long = File.join(dir, "long")
    File.write(long, "#{format('%5d unmapped', 0)}#{' ' * MAX_LINE}\n")
    run = run_bounded(TOOL, [long])
    problems = run_problems(run, "iocensus", status: 2,
                            error: /longer than #{MAX_LINE} bytes/,
                            output: /\A\z/)
    checks.check("program: a line over MAX_LINE bytes is refused",
                 problems.empty?, problems.join("; "))
    large = File.join(dir, "large")
    File.open(large, "wb") { |io| io.truncate(MAX_LISTING + 1) } # sparse
    run = run_bounded(TOOL, [large])
    problems = run_problems(run, "iocensus", status: 2,
                            error: /larger than #{MAX_LISTING} bytes/,
                            output: /\A\z/)
    checks.check("program: a listing over MAX_LISTING bytes is refused",
                 problems.empty?, problems.join("; "))
  end
end

checks = Checks.new
check_counts(checks)
check_explanations(checks)
check_line_forms(checks)
check_coverage(checks)
check_program(checks)
exit(checks.finish)

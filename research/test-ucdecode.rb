#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Test ucdecode.rb against crafted field tables, images and symbol files.
#
#   test-ucdecode.rb
#
# The test writes each crafted input into a private temporary directory,
# runs ucdecode.rb from this file's directory with the same Ruby, and
# checks the exit status, that a refused input ends in a one-line
# diagnostic, and that both output streams hold only printable ASCII. The
# table variants are edits of microword-fields.txt from this file's
# directory; the images and symbol files are built here from the format
# notes in ucdecode.rb's header, and nothing is taken from the recovered
# material. The fault checks build, for every undefined code of every enum
# field of the tracked table, words that plant it where the field is
# present and where it is absent; for every zero rule, a word for each bit
# it reserves under each selector value of its condition; for every
# requires rule, words that break it; and for each rule, a word that keeps
# it. They read the fields, the codes and the rules with patterns of the
# test's own, and expect show's fault comment to name exactly the planted
# faults. The criterion 2 checks give check an image whose one word holds
# one fault, of each kind in turn, and expect criterion 2 to fail and to
# file the fault under its category, and to pass on the worked examples;
# and they map one faulty word at every address and expect each address
# counted once, and only the first eight addresses kept. The criterion 5
# checks load the dispatch register under each ALU destination and expect
# the load passed unchanged except where the destination's meaning in the
# table text says Y=A. The generator's
# crafted tables with a "# research:" line must draw the same diagnostic
# from ucdecode.rb, or with "# research: accept" be accepted by both
# readers. Each run is bounded (see
# run_bounded in test-support.rb): a run that exceeds a bound is killed,
# and the check fails. Each check prints one line.
#
# Exit status: 0 when every check passes, 1 when one fails, 2 when the test
# cannot run.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6. The
# file must therefore parse under that Ruby: no endless method definitions.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "test-ucdecode.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "tmpdir"
require_relative "test-support"
require_relative "../tests/tools/table-edit"

TOOL = File.join(__dir__, "ucdecode.rb")
TABLE = File.join(__dir__, "microword-fields.txt")
# The generator's crafted tables, edits of TABLE (tests/tools/table-edit.rb).
CRAFTED = File.join(__dir__, "..", "tests", "data", "microword-gen")
FAILED_STATUS = 1               # ucdecode.rb's status when a check fails
REFUSED_STATUS = 2              # for a usage error or a refused input
ADDRESSES = 65_536
UNUSED = 0xffffffff
MAX_POOL = 2 * ADDRESSES * 8    # halfwords the image's pool may hold
MAX_FILE = 64 << 20             # bytes ucdecode.rb reads of a file
ESCAPE = "\e]0;title\a\e[2J"

# An image: two address maps and a pool of halfwords, each a little-endian
# 32-bit count and that many items.
def image(primary, alternate, halfwords)
  [primary.size, *primary].pack("V*") +
    [alternate.size, *alternate].pack("V*") +
    [halfwords.size, *halfwords].pack("Vv*")
end

# Address 0 holds the one all-zero microword; every other address is unused.
TINY_MAP = [0] + ([UNUSED] * (ADDRESSES - 1))
TINY = image(TINY_MAP, TINY_MAP, [0] * 8)
# One routine at address 0 with dispatch code 0, in both layouts.
SYMBOLS = "(R 0 0 0 0 0 0 0 0 0 0)\n"

# A pattern that matches text and nothing else.
def exactly(text)
  /\A#{Regexp.escape(text)}\z/
end

# A pattern that matches a whole line of a longer text.
def exactly_line(text)
  /^#{Regexp.escape(text)}$/
end

# An image whose addresses 0 to n - 1 hold the n microwords, in both
# layouts; every other address is unused.
def image_of(words)
  map = Array.new(ADDRESSES) { |a| a < words.size ? a : UNUSED }
  image(map, map, words.flat_map do |w|
    (0...8).map { |k| (w >> (16 * k)) & 0xffff }
  end)
end

# The tracked table's field positions (name => [first bit, width]), its
# enum fields, and its zero rules ([first, last, selector, values]) and
# requires rules ([field, values, field, values]), read with the test's
# own patterns, so that what the fault checks expect does not come from
# the reader under test. Every enum field, zero line and requires line
# must match its pattern.
TableFacts = Data.define(:fields, :enums, :zeros, :requires)

# An enum field: its name, its width, its defined codes, and the selector
# and the selector values of its condition, or nil and [] when the field
# is present in every word.
EnumField = Data.define(:name, :width, :codes, :selector, :values)

def table_facts(text)
  fields = text.scan(/^field ([A-Z0-9-]+) (\d+) (\d+)/)
               .to_h { |n, first, width| [n, [first.to_i, width.to_i]] }
  values = ->(list) { list.split(",").map(&:to_i) }
  enums = enum_fields(text, values)
  zeros = text.scan(/^zero (\d+)(?:-(\d+))? when=([A-Z0-9-]+):([\d,]+) cite=/)
              .map do |first, last, selector, list|
    [first.to_i, (last || first).to_i, selector, values.(list)]
  end
  requires = text.scan(/^requires ([A-Z0-9-]+):([\d,]+) => ([A-Z0-9-]+):([\d,]+) cite=/)
                 .map { |a, av, b, bv| [a, values.(av), b, values.(bv)] }
  raise "test-ucdecode.rb: an enum field, zero line or requires line of " \
        "#{TABLE} does not match the test's patterns" unless
    enums.size == text.scan(/^  kind enum$/).size &&
    zeros.size == text.scan(/^zero /).size &&
    requires.size == text.scan(/^requires /).size

  TableFacts.new(fields, enums, zeros, requires)
end

# The enum fields of the table text: each field line with the lines up to
# the next one, kept when they include "kind enum".
def enum_fields(text, values)
  text.split(/^(?=field )/).filter_map do |block|
    head = block.match(/\Afield ([A-Z0-9-]+) \d+ (\d+)(.*)$/)
    next unless head && block.match?(/^  kind enum$/)

    selector, list = head[3].match(/ when=([A-Z0-9-]+):([\d,]+)/)&.captures
    EnumField.new(head[1], head[2].to_i,
                  block.scan(/^  code (\d+) /).flatten.map(&:to_i), selector,
                  list ? values.(list) : [])
  end
end

# A microword with the named fields set (name => value) and the extra bits
# set, every other bit 0 but ODD-PARITY, which makes the parity odd, or
# even when even is set.
def microword(facts, values, bits: 0, even: false)
  word = values.reduce(bits) do |w, (name, v)|
    first, width = facts.fields.fetch(name)
    raise "test-ucdecode.rb: #{name}=#{v} is too wide" if v >= 1 << width

    w | (v << first)
  end
  parity = 1 << facts.fields.fetch("ODD-PARITY")[0]
  word ^= parity if word.to_s(2).count("1").even? != even
  word
end

# A value as show renders a field of this width.
def value_text(width, value)
  width > 4 ? format("0x%x", value) : value.to_s
end

# show's output as address => the fault comment after its line, without
# the comment mark, or nil when there is none.
def fault_comments(stdout)
  comments = {}
  address = nil
  stdout.each_line(chomp: true) do |line|
    if line.start_with?(";   ")
      comments[address] = line.delete_prefix(";   ")
    else
      address = line.to_i
      comments[address] = nil
    end
  end
  comments
end

# One word of the fault checks: a label, the word, a clause its fault
# comment must hold (nil: none required), and a pattern the comment must
# not match (nil: none forbidden).
FaultCase = Data.define(:label, :word, :clause, :absent)

# The fault checks' words: each undefined code, and words that break, or
# keep, each zero and requires rule of the table.
def fault_cases(facts)
  undefined_cases(facts) + zero_cases(facts) + requires_cases(facts)
end

# Words that plant each undefined code of each enum field.
def undefined_cases(facts)
  facts.enums.flat_map do |f|
    undefined = (0...(1 << f.width)).reject { |v| f.codes.include?(v) }
    undefined.flat_map { |v| undefined_code_cases(facts, f, v) }
  end
end

# The words that plant value v, which no code of enum field f defines:
# one where f is present, or one under each value of f's condition, whose
# comment must be the clause for v alone (no "; " joins another); and,
# when f is conditional, one under a selector value outside the condition,
# where f is absent and the comment must not name f.
def undefined_code_cases(facts, f, v)
  clause = "#{f.name} holds #{value_text(f.width, v)}, which no code defines"
  if f.selector.nil?
    return [FaultCase.new("undefined code: #{f.name} #{v}",
                          microword(facts, { f.name => v }), clause, /; /)]
  end

  cases = f.values.map do |s|
    FaultCase.new("undefined code: #{f.name} #{v} under #{f.selector} #{s}",
                  microword(facts, { f.selector => s, f.name => v }), clause,
                  /; /)
  end
  selector_width = facts.fields.fetch(f.selector)[1]
  outside = (0...(1 << selector_width)).find { |s| !f.values.include?(s) }
  return cases unless outside

  cases << FaultCase.new(
    "undefined code: #{f.name} #{v} absent under #{f.selector} #{outside}",
    microword(facts, { f.selector => outside, f.name => v }), nil,
    /#{Regexp.escape(f.name)} holds/
  )
end

# Words that break each zero rule, one for every bit of its range under
# every selector value of its condition, whose comment must name that bit;
# and one with the range's first bit set under a selector value outside
# the condition, whose comment must not name a reserved bit. Testing every
# bit, not only the ends of a range, catches a reader that checks part of
# the range.
def zero_cases(facts)
  facts.zeros.flat_map do |first, last, selector, values|
    width = last - first + 1
    selector_width = facts.fields.fetch(selector)[1]
    clause = lambda do |bit, v|
      held = width == 1 ? "bit #{first} is set" :
               "bits #{first}-#{last} hold #{value_text(width, 1 << (bit - first))}"
      "#{held}, which #{selector} #{value_text(selector_width, v)} reserves"
    end
    broken = values.product((first..last).to_a).map do |v, bit|
      FaultCase.new("zero rule #{first}-#{last}: bit #{bit} under #{selector} #{v}",
                    microword(facts, { selector => v }, bits: 1 << bit),
                    clause.(bit, v), nil)
    end
    outside = (0...(1 << selector_width)).find { |v| !values.include?(v) }
    broken << FaultCase.new("zero rule #{first}-#{last}: bit #{first} under " \
                            "#{selector} #{outside}",
                            microword(facts, { selector => outside },
                                      bits: 1 << first),
                            nil, /reserves/)
  end
end

def requires_cases(facts)
  facts.requires.flat_map do |premise, given, consequence, allowed|
    premise_width = facts.fields.fetch(premise)[1]
    width = facts.fields.fetch(consequence)[1]
    g = given.min
    texts = allowed.uniq.sort.map { |v| value_text(width, v) }
    alternatives = texts.size == 1 ? texts[0] :
                     "#{texts[0..-2].join(', ')} or #{texts[-1]}"
    cases = (0...(1 << width)).reject { |v| allowed.include?(v) }.map do |v|
      FaultCase.new("requires rule #{premise}: #{consequence} #{v}",
                    microword(facts, { premise => g, consequence => v }),
                    "#{premise} #{value_text(premise_width, g)} requires " \
                    "#{consequence} #{alternatives}, not #{value_text(width, v)}",
                    nil)
    end
    cases << FaultCase.new("requires rule #{premise}: #{consequence} " \
                           "#{allowed.min}",
                           microword(facts, { premise => g,
                                              consequence => allowed.min }),
                           nil, /requires/)
  end
end

# A word with one fault of a kind that fails check's criterion 2, and what
# criterion 2 must print for an image that holds the word alone, at
# address 0: the mapped words' counts by category, and the fault's line
# under its category, without the count.
Criterion2Case = Data.define(:label, :word, :counts, :finding)

def criterion2_cases(facts)
  [Criterion2Case.new("an undefined code",
                      microword(facts, { "LIT-VERT" => 7 }),
                      "undefined 1, reserved 0, violated 0",
                      "undefined LIT-VERT=7"),
   Criterion2Case.new("a reserved bit",
                      microword(facts, { "LIT-VERT" => 1 }, bits: 1 << 52),
                      "undefined 0, reserved 1, violated 0",
                      "reserved bits 52-52 with LIT-VERT=1"),
   Criterion2Case.new("a broken constraint",
                      microword(facts, { "LIT-VERT" => 3,
                                         "DBUS-SRC-SEL" => 11 }),
                      "undefined 0, reserved 0, violated 1",
                      "violated DBUS-SRC-SEL=11 with LIT-VERT=3")]
end
CRITERION_2 = "criterion 2 (no undefined code, reserved bit or broken constraint)"

# The three synthetic words of design-microword.md section 6.5 (words 3,
# 2, 1, 0) and the lines show prints for them: a LOADB in LIT-20, the same
# in LIT-32, and a ROUTE. They pin the presence rule: ALU-SF, NA-SF and
# COUNT-SF are present in every format, CUBE-CNTL-SF only in formats 1-4.
WORKED_EXAMPLES = [
  %w[0000000e 01080f19 96200123 0b00025f],
  %w[0000000e 00080f18 96200123 0b00025f],
  %w[001d000e 011a0303 00000000 00000240]
].freeze
WORKED_SHOW =
  "    0 [0] 0000000e 01080f19 96200123 0b00025f  DP-SOURCE=7(DZ) " \
  "DP-ALU=3(OR) DP-DESTINATION=9(NOP) DBUS-SRC-SEL=11(LIT) LIT=0x96200123 " \
  "ALU-SF=0x96 INSTR-5=1 CUBE-CNTL-SF=1(SENDREVEN) LIT-20-SF=0x123 " \
  "NA-SF=0x123 COUNT-SF=0x123 LIT-VERT=1(LIT-20) LD-MADDR=3(MADDR) FLAG=15 " \
  "INSTR-0=1 INSTR-2=1 OP=0x2 CM-OP-SF=2(LOADB) ODD-PARITY=1 BR-CNTL=0(NOP) " \
  "SEQ-I=14(CONT)\n" \
  "    1 [1] 0000000e 00080f18 96200123 0b00025f  DP-SOURCE=7(DZ) " \
  "DP-ALU=3(OR) DP-DESTINATION=9(NOP) DBUS-SRC-SEL=11(LIT) LIT=0x96200123 " \
  "ALU-SF=0x96 INSTR-5=1 NA-SF=0x123 COUNT-SF=0x123 LIT-VERT=0(LIT-32) " \
  "LD-MADDR=3(MADDR) FLAG=15 INSTR-0=1 INSTR-2=1 OP=0x2 CM-OP-SF=2(LOADB) " \
  "BR-CNTL=0(NOP) SEQ-I=14(CONT)\n" \
  "    2 [2] 001d000e 011a0303 00000000 00000240  DP-DESTINATION=9(NOP) " \
  "LIT-VERT=3(NA) FLAG=3 INSTR-0=1 WE-CNTL=2(LO-ON-ODD) OP=0x6 " \
  "CM-OP-SF=6(ROUTE) ODD-PARITY=1 BR-CNTL=0(NOP) SEQ-I=14(CONT) " \
  "CLK-CNTL=13(9-TICK) REF-CNTL=1(NO-REFRESH-ALLOWED)\n"

def worked_words
  WORKED_EXAMPLES.map do |hex|
    hex.map { |h| h.to_i(16) }.reverse.each_with_index
       .reduce(0) { |w, (v, k)| w | (v << (32 * k)) }
  end
end

# The word of design-microword.md section 6.9's example, with one fault of
# each kind, and the comment show prints for it.
def explained_word(facts)
  microword(facts, { "CLK-CNTL" => 3, "LIT-VERT" => 4, "DBUS-SRC-SEL" => 11 },
            bits: 1 << 52, even: true)
end
EXPLAINED = "CLK-CNTL holds 3, which no code defines; bit 52 is set, which " \
            "LIT-VERT 4 reserves; DBUS-SRC-SEL 11 requires LIT-VERT 0, 1 or " \
            "2, not 4; even parity"

# Two words that branch through NA-SF unconditionally, address 0 to 1 in
# format 0 and address 1 to 0 in format 3 (NA).
def branch_words(facts)
  jump = { "SEQ-I" => 3, "INVT-BR" => 1 }       # CJP, condition always true
  [microword(facts, jump.merge("LIT-VERT" => 0, "NA-SF" => 1)),
   microword(facts, jump.merge("LIT-VERT" => 3, "NA-SF" => 0))]
end

# The DP-DESTINATION codes whose meaning in the table text says Y=A (the
# A-port register on the Y bus, not the ALU output F), read with the
# test's own pattern rather than from the attribute the reader uses.
def y_is_a_codes(text)
  block = text[/^field DP-DESTINATION .*?(?=^field )/m] or
    raise "test-ucdecode.rb: #{TABLE} has no DP-DESTINATION field"
  block.scan(/^  code (\d+) .*Y=A/).flatten.map(&:to_i)
end

# Two words for criterion 5: at address 0, a load of the dispatch register
# from input-FIFO bits 31:20 through the ALU as D or 0 with the ALU
# destination given, then a jump through the dispatch register at 1.
def dispatch_load_words(facts, destination)
  load = { "SEQ-I" => 14,                 # CONT
           "YBUS-DEST-SEL" => 5,          # DISPATCH
           "DBUS-SRC-SEL" => 2,           # IFIFO-UPPER
           "YBUS-SRC-SEL" => 0,           # ALU
           "DP-SOURCE" => 7,              # DZ
           "DP-ALU" => 3,                 # OR
           "DP-DESTINATION" => destination }
  [microword(facts, load),
   microword(facts, { "SEQ-I" => 2,       # JMAP
                      "INVT-BR" => 1,     # condition always true
                      "BR-BUS-SRC-SEL" => 1 })] # DISPATCH
end

# The edits of the field table. Each replaces one passage of the tracked
# table, which must hold it exactly once, so a table change that removes a
# passage fails the test rather than silently testing nothing.
TableEdit = Data.define(:old, :new)

def edited_table(text, edits)
  edits.reduce(text) do |t, edit|
    count = t.scan(edit.old).size
    raise "test-ucdecode.rb: #{TABLE} holds #{edit.old.inspect} #{count} " \
          "times, not once" unless count == 1

    t.sub(edit.old) { edit.new }
  end
end

CUBE_CNTL = "field CUBE-CNTL-SF 53 3 when=LIT-VERT:1,2,3,4"
CUBE_CNTL_UNSELECTED = "field CUBE-CNTL-SF 53 3 when=LIT-VERT:"
ZERO_52 = "zero 52 when=LIT-VERT:1,4 cite=S-UWDEFS:0xad7"
REQUIRES_LIT = "requires DBUS-SRC-SEL:11 => LIT-VERT:0,1,2 cite=S-UWDEFS:0x61e8"
CYCLE_14 = "cycle 4 0 -> 14"
SEQ_I = "field SEQ-I 96 4 show=always"
MEMBER_WE = "member cycle we_cntl 2 field=WE-CNTL cite=SEQSCH:sheet29 " \
            "the write-enable control"
MEMBER_ODD = "member cycle odd 1 view cite="
BR_CNTL_CITE = "  cite S-UWDEFS:0x3615 S-UCODE S-DISP S-FIFOTEST SEQSCH:sheet2 SEQSCH:sheet21 SEQSCH:sheet38\n"

# The number of the line of the tracked table that starts with text.
def table_line(text)
  index = File.foreach(TABLE).find_index { |line| line.start_with?(text) }
  raise "test-ucdecode.rb: #{TABLE} has no line #{text.inspect}" unless index

  index + 1
end

# The diagnostic for a rule that repeats a finding of the rule on line n,
# given on the line after it.
def repeated_rule(n, finding)
  /:#{n + 1}: #{Regexp.escape(finding)} repeats line #{n}$/
end

# The table cases: a label, the edits, and a pattern the diagnostic must
# match. Every one is refused.
def table_cases
  zero = table_line(ZERO_52)
  requires = table_line(REQUIRES_LIT)
  [
    ["zero rule given twice", [TableEdit.new(ZERO_52, "#{ZERO_52}\n#{ZERO_52}")],
     repeated_rule(zero, "zero rule for bits 52-52 under LIT-VERT 1")],
    ["zero rule for the same bits under a shared selector value",
     [TableEdit.new(ZERO_52, "#{ZERO_52}\nzero 52-52 when=LIT-VERT:5,4 " \
                             "cite=S-UWDEFS")],
     repeated_rule(zero, "zero rule for bits 52-52 under LIT-VERT 4")],
    ["requires rule given twice",
     [TableEdit.new(REQUIRES_LIT, "#{REQUIRES_LIT}\n#{REQUIRES_LIT}")],
     repeated_rule(requires,
                   "requires rule for LIT-VERT under DBUS-SRC-SEL 11")],
    ["empty selection", [TableEdit.new(CUBE_CNTL, CUBE_CNTL_UNSELECTED)],
     /no values in LIT-VERT:$/],
    ["selection of an empty value",
     [TableEdit.new(CUBE_CNTL, "#{CUBE_CNTL_UNSELECTED},")], /bad number $/],
    ["selection of an undefined field",
     [TableEdit.new(ZERO_52, ZERO_52.sub("LIT-VERT", "NOFIELD"))],
     /undefined field NOFIELD/],
    ["selection value above 32 bits",
     [TableEdit.new(ZERO_52, ZERO_52.sub("1,4", "9999999999"))],
     /9999999999 is above 4294967295/],
    ["selection value wider than its field",
     [TableEdit.new(ZERO_52, ZERO_52.sub("1,4", "8"))],
     /a value is too wide for LIT-VERT/],
    ["cycle result outside the CLK-CNTL codes",
     [TableEdit.new(CYCLE_14, "cycle 4 0 -> 3")],
     /result 3 is not a CLK-CNTL code/],
    ["param that is not a CLK-CNTL code",
     [TableEdit.new("param FAST-CM-STORE 7 ", "param FAST-CM-STORE 6 ")],
     /result 6 is not a CLK-CNTL code/],
    ["param of 4,000,000,000",
     [TableEdit.new("param FAST-CM-STORE 7 ",
                    "param FAST-CM-STORE 4000000000 ")],
     /result 4000000000 is not a CLK-CNTL code/],
    ["undefined param in max()",
     [TableEdit.new("cycle 3 1 -> max(FAST-CM-STORE,",
                    "cycle 3 1 -> max(NOPE,")],
     /undefined param NOPE/],
    ["cycle input value 2",
     [TableEdit.new("cycle 3 5 i10=1 -> none", "cycle 3 5 i10=2 -> none")],
     /2 is above 1/],
    ["cycle row before the cycle-rule line",
     [TableEdit.new("cycle-rule cite=S-CLC:0x426\n", "")],
     /cycle row before the cycle-rule line/],
    ["cite of an undeclared source",
     [TableEdit.new("root 0 cite=S-DISP\n", "root 0 cite=S-NONE\n")],
     /cite of undeclared source S-NONE/],
    ["directive without cite=",
     [TableEdit.new("root 0 cite=S-DISP\n", "root 0\n")],
     /expected 1 operands and a cite=/],
    ["cite that starts with a bare location",
     [TableEdit.new("root 0 cite=S-DISP\n", "root 0 cite=0x10\n")],
     /bad citation 0x10/],
    ["cite with an empty reference",
     [TableEdit.new("root 0 cite=S-DISP\n", "root 0 cite=S-DISP,,0x10\n")],
     /bad citation S-DISP,,0x10/],
    ["field without a cite",
     [TableEdit.new(BR_CNTL_CITE, "")],
     /field BR-CNTL has no cite/],
    ["LIT-VERT without the code NA",
     [TableEdit.new("  code 3 NA ", "  code 3 NB ")],
     /the table's LIT-VERT has no code NA/],
    ["SEQ-I code missing", [TableEdit.new(/^  code 15 TWB .*\n/, "")],
     /SEQ-I must define all 16 codes/],
    ["unknown flow class", [TableEdit.new("flow=twb", "flow=bogus")],
     /has no known flow=/],
    ["CLK-CNTL code without ticks=", [TableEdit.new("ticks=14 ", "")],
     /14-TICK has no ticks=/],
    ["no DP-DESTINATION code with y=a",
     ["DFA    ", "FDA    ", "RAMA   "].map do |code|
       TableEdit.new("#{code}y=a ", code)
     end,
     /:end: no DP-DESTINATION code has y=a$/],
    ["show option other than always",
     [TableEdit.new(SEQ_I, "field SEQ-I 96 4 show=never")],
     /show=never: the only value is always/],
    ["unknown field option",
     [TableEdit.new(SEQ_I, "field SEQ-I 96 4 color=red")],
     /unknown field option color=red/],
    ["field option given twice",
     [TableEdit.new(SEQ_I, "#{SEQ_I} show=always")],
     /field option show given twice/],
    ["field defined twice",
     [TableEdit.new("field WCS-SP-9 127 1\n",
                    "field ALU-SF 56 1\n  kind spare\n  cite S-UWDEFS\n" \
                    "field WCS-SP-9 127 1\n")],
     /field ALU-SF defined twice/],
    ["byte above 0x7e", [TableEdit.new(CYCLE_14, "#{CYCLE_14} \xff".b)],
     /not printable ASCII text/],
    ["carriage returns", [TableEdit.new(CYCLE_14, "#{CYCLE_14}\r")],
     /not printable ASCII text/],
    ["line of 2,000 bytes",
     [TableEdit.new(CYCLE_14, "#{CYCLE_14} # #{'x' * 2000}")],
     /longer than 1000 bytes/],
    ["20,000 lines", [TableEdit.new(CYCLE_14, CYCLE_14 + ("\n" * 20_000))],
     /more than 10000 lines/],
    ["unknown directive", [TableEdit.new(CYCLE_14, "#{CYCLE_14}\nfrob 1")],
     /unknown directive frob/],
    ["member without a meaning",
     [TableEdit.new(MEMBER_WE, "member cycle we_cntl 2 field=WE-CNTL " \
                               "cite=SEQSCH:sheet29")],
     /member needs PART NAME WIDTH SOURCE/],
    ["member of an unknown part",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("cycle", "fast"))],
     /unknown member part fast/],
    ["member name in capitals",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("we_cntl", "WE_CNTL"))],
     /bad member name WE_CNTL/],
    ["member of width 0",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub(" 2 ", " 0 "))],
     /member we_cntl has width 0/],
    ["member wider than 32 bits",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub(" 2 ", " 33 "))],
     /33 is above 32/],
    ["member source of an unknown kind",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("field=", "copy="))],
     /member source copy=WE-CNTL is not field=, view or formed=/],
    ["member copying two fields",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("WE-CNTL", "WE-CNTL,FLAG"))],
     /member we_cntl copies more than one field/],
    ["member reading an undefined field",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("WE-CNTL", "NOFIELD"))],
     /:#{table_line(MEMBER_WE)}: member we_cntl names undefined field NOFIELD/],
    ["member with a bad bit name",
     [TableEdit.new(MEMBER_ODD, MEMBER_ODD.sub("view", "view bits=odd"))],
     /bad bit name odd/],
    ["member citing an undeclared source",
     [TableEdit.new(MEMBER_WE, MEMBER_WE.sub("SEQSCH", "S-NONE"))],
     /cite of undeclared source S-NONE/]
  ]
end

# The crafted tables of the generator's test that have a "# research:"
# line, as a label, the edit file's comment lines with their placeholders
# resolved, and the table it makes (crafted_table in table-edit.rb). The
# other crafted tables break only properties the generated C relies on,
# which this reader does not check.
def crafted_tables
  Dir.glob(File.join(CRAFTED, "*.edit")).sort.filter_map do |path|
    text = File.read(path, mode: "rb")
    next unless text.match?(/^# research: /)

    table, comments = crafted_table(File.read(TABLE, mode: "rb"), path, text)
    [File.basename(path, ".edit"), comments, table]
  end
end

# The crafted tables whose "# research:" line says this reader refuses
# them too: a label, the table, a pattern the whole diagnostic must match,
# its message being the line's text after "TABLE:LINE: ", and whether the
# text is the generator's "# expect:" text, as it must be, so that the two
# readers give one diagnostic.
def crafted_cases
  crafted_tables.filter_map do |label, text, table|
    research = text[/^# research: (.*)$/, 1]
    next if research == "accept"

    [label, table, /:(?:\d+|end): #{Regexp.escape(research)}\n\z/,
     research == text[/^# expect: (.*)$/, 1]]
  end
end

# The crafted tables whose "# research: accept" line says this reader
# accepts them too: a label, the table, and whether the generator must
# accept it as well (its "# accept" line), as it must, so that the two
# readers accept the same tables.
def crafted_accepted_cases
  crafted_tables.filter_map do |label, text, table|
    next unless text.match?(/^# research: accept$/)

    [label, table, text.match?(/^# accept$/)]
  end
end

# The image cases: a label, the image, and a pattern the diagnostic must
# match.
def image_cases
  [
    ["empty image", "", /truncated count for the primary map/],
    ["image of two bytes", "\x01\x00", /truncated count for the primary map/],
    ["map count of 2^32-1", [UNUSED].pack("V"),
     /primary map has 4294967295 items, more than 65536/],
    ["map past the end of the file", [ADDRESSES, 0].pack("V*"),
     /primary map runs past the end of the file/],
    ["maps of 10 entries", image([0] * 10, [0] * 10, [0] * 8),
     /address maps are not 65536 entries/],
    ["pool of 7 halfwords", image(TINY_MAP, TINY_MAP, [0] * 7),
     /not a whole number of microwords/],
    ["byte after the pool", "#{TINY}x", /1 bytes follow the pool/],
    ["pool larger than the maps can name",
     image(TINY_MAP, TINY_MAP, [0] * (MAX_POOL + 8)),
     /microword pool has #{MAX_POOL + 8} items, more than #{MAX_POOL}/]
  ]
end

# The symbol-file cases that are refused: a label, the file, and a pattern.
def refused_symbol_cases
  [
    ["empty symbol file", "", /no symbol entries/],
    ["symbol file of escapes and parentheses",
     "#{ESCAPE} hello (((((( )))) " * 100, /no symbol entries/],
    ["overlapping routines with escapes in a name",
     "(#{ESCAPE}A 0 0 0 0 10 20 0 0 0 0)\n(B 0 0 0 0 15 30 0 0 0 0)\n",
     /routines \?\]0;title\?\?\[2JA \(10-20\) and B \(15-30\) overlap in the /]
  ]
end

# Inputs the tool must accept and run to the end: a label, the command and
# its arguments after the table, the files to write first, the expected
# status, and a pattern standard output must match.
def accepted_cases
  [
    ["tiny image: check fails", %w[check tiny.cs good.mis], FAILED_STATUS,
     /criterion 5: FAIL/],
    ["tiny image: controls fails", %w[controls tiny.cs good.mis], FAILED_STATUS,
     /^rotate 64 /],
    ["tiny image: show", %w[show tiny.cs primary 0-2], 0,
     exactly("    0 [0] #{'00000000 ' * 4} LIT-VERT=0(LIT-32) " \
             "BR-CNTL=0(NOP) SEQ-I=0(JZ)\n;   even parity\n" \
             "    1 unmapped\n    2 unmapped\n")],
    ["branches in formats 0 and 3", %w[check branches.cs good.mis],
     FAILED_STATUS, /^    LIT-VERT other than NA: 1 /],
    ["every address maps to one word", %w[check allzero.cs good.mis],
     FAILED_STATUS, /65536 addresses mapped/],
    ["map entries outside the pool", %w[check outside.cs good.mis],
     FAILED_STATUS, /1 addresses mapped, 1 map entries outside the pool/],
    ["symbol numbers out of range and escapes in names",
     %w[check tiny.cs numbers.mis], FAILED_STATUS, /symbol file: 3 entries/],
    ["entry inside 1,000,000 parentheses", %w[check tiny.cs deep.mis],
     FAILED_STATUS, /symbol file: 1 entries, 1999998 non-blank bytes outside/],
    ["400,000 symbol entries", %w[check tiny.cs many.mis], FAILED_STATUS,
     /symbol file: 400000 entries/]
  ]
end

# The files the accepted cases name.
def accepted_files(facts)
  outside = TINY_MAP.dup
  outside[1] = 99_999_999
  { "tiny.cs" => TINY, "good.mis" => SYMBOLS,
    "allzero.cs" => image([0] * ADDRESSES, [0] * ADDRESSES, [0] * 8),
    "outside.cs" => image(outside, outside, [0] * 8),
    "branches.cs" => image_of(branch_words(facts)),
    "numbers.mis" =>
      "(#{ESCAPE}X 0 9999999999 -5 -1 -9999999999 99999999 1 2 3 4)\n" \
      "(Y 1 70000 0 0 70000 1 0 0 0 0)\n(Z 1 5 0 0 0 0 0 0 0 0)\n" \
      "(W 1 99999999999 0 0 0 0 0 0 0 0)\n",
    "deep.mis" => "#{'(' * 1_000_000}A 1 2 3 4 5 6 7 8 9 10#{')' * 1_000_000}",
    "many.mis" => "(A 1 0 0 0 0 0 0 0 0 0)\n" * 400_000 }
end

# The checks of each group of cases.
class Suite < Checks
  def initialize(dir)
    super()
    @dir = dir
    @table = File.binread(TABLE)
    @facts = table_facts(@table)
    write("table.txt", @table)
    write("tiny.cs", TINY)
    write("good.mis", SYMBOLS)
  end

  # table-edit.rb's {old-line}: it names the line where the first old
  # passage starts, and an unknown placeholder or a passage the table
  # does not hold exactly once stops the edit.
  def test_old_line
    edit = "# expect: at {old-line}\n@@ old\n#{ZERO_52}\n@@ new\n@@ end\n"
    _, comments = crafted_table(@table, "zero.edit", edit)
    check("table-edit: {old-line} is the old passage's line",
          comments == "# expect: at #{table_line(ZERO_52)}\n",
          "comments #{comments.inspect}")
    unknown = edit.sub("{old-line}", "{new-line}")
    edit_error("an unknown placeholder", /unknown placeholder \{new-line\}/) do
      crafted_table(@table, "zero.edit", unknown)
    end
    edit_error("{old-line} of a passage the table lacks",
               /\{old-line\}, but the table holds "no such passage" 0 times/) do
      old_line(@table, "no such passage", "lack.edit")
    end
  end

  # Check that the block raises an EditError whose message matches error.
  def edit_error(label, error)
    message = begin
      yield
      "no error"
    rescue EditError => e
      e.message
    end
    check("table-edit: #{label} stops the edit", message.match?(error),
          "message #{message.inspect}")
  end

  def test_tables
    test_old_line
    table_cases.each_with_index do |(label, edits, error), i|
      name = write("table-#{i}.txt", edited_table(@table, edits))
      expect("table: #{label}", ["check", name, *paths("tiny.cs", "good.mis")],
             status: REFUSED_STATUS, error: error)
    end
    crafted_cases.each do |label, table, error, same_as_generator|
      name = write("crafted-#{label}.txt", table)
      expect("crafted table: #{label}",
             ["check", name, *paths("tiny.cs", "good.mis")],
             status: REFUSED_STATUS, error: error)
      check("crafted table: #{label}: the generator's diagnostic",
            same_as_generator, "# research: differs from # expect:")
    end
    # Accepted, so check runs to the end, where the tiny image fails.
    crafted_accepted_cases.each do |label, table, generator_accepts|
      name = write("crafted-#{label}.txt", table)
      expect("crafted table: #{label}: accepted",
             ["check", name, *paths("tiny.cs", "good.mis")],
             status: FAILED_STATUS, output: /criterion 5: FAIL/)
      check("crafted table: #{label}: the generator accepts it",
            generator_accepts, "# research: accept without # accept")
    end
  end

  def test_images
    image_cases.each_with_index do |(label, contents, error), i|
      name = write("image-#{i}.cs", contents)
      expect("image: #{label}",
             ["check", path("table.txt"), name, path("good.mis")],
             status: REFUSED_STATUS, error: error)
    end
    # A file one byte longer than ucdecode.rb reads, made sparse.
    name = path("huge.cs")
    File.open(name, "wb") { |f| f.truncate(MAX_FILE + 1) }
    expect("image: file larger than 64 MB",
           ["check", path("table.txt"), name, path("good.mis")],
           status: REFUSED_STATUS, error: /larger than #{MAX_FILE} bytes/)
  end

  def test_symbols
    refused_symbol_cases.each_with_index do |(label, contents, error), i|
      name = write("symbols-#{i}.mis", contents)
      expect("symbols: #{label}",
             ["check", *paths("table.txt", "tiny.cs"), name],
             status: REFUSED_STATUS, error: error)
    end
  end

  def test_accepted
    accepted_files(@facts).each { |name, contents| write(name, contents) }
    accepted_cases.each do |label, (command, *files), status, output|
      args = files.map { |f| f.include?(".") ? path(f) : f }
      expect(label, [command, path("table.txt"), *args], status: status,
                                                          output: output)
    end
  end

  # show's fault comments: for every undefined code of the tracked table,
  # words that plant it, whose comment names it where the field is present
  # and not where it is absent; for every zero and requires rule, words
  # that break it, whose comment names the rule, and a word that keeps it,
  # whose comment does not; and the example word of design-microword.md
  # section 6.9, whose comment is pinned exactly, clause order included.
  def test_faults
    cases = fault_cases(@facts)
    words = cases.map(&:word) << explained_word(@facts)
    name = write("faults.cs", image_of(words))
    run = run_bounded(TOOL, ["show", path("table.txt"), name, "primary",
                             "0-#{words.size - 1}"])
    problems = run_problems(run, "ucdecode.rb", status: 0, error: nil,
                            output: nil)
    comments = fault_comments(run.stdout)
    cases.each_with_index do |c, a|
      comment = comments[a] || ""
      ok = problems.empty? && (c.clause.nil? || comment.include?(c.clause)) &&
           (c.absent.nil? || !comment.match?(c.absent))
      check("faults: #{c.label}", ok,
            (problems + ["comment #{comments[a].inspect}"]).join("; "))
    end
    last = words.size - 1
    check("faults: the example of design-microword.md section 6.9",
          problems.empty? && comments[last] == EXPLAINED,
          (problems + ["comment #{comments[last].inspect}"]).join("; "))
  end

  # check's criterion 2: it fails on an image whose one word has one fault,
  # of each kind in turn, and files the fault under its category; it passes
  # on the worked examples, which have none; and a fault in a word mapped
  # at every address counts each address once.
  def test_criterion2
    criterion2_cases(@facts).each_with_index do |c, i|
      name = write("criterion2-#{i}.cs", image_of([c.word]))
      run = run_bounded(TOOL, ["check", path("table.txt"), name,
                               path("good.mis")])
      problems = run_problems(run, "ucdecode.rb", status: FAILED_STATUS,
                              error: nil, output: nil)
      [["fails", exactly_line("#{CRITERION_2}: FAIL")],
       ["counts it", exactly_line("  mapped: #{c.counts}, spare 0")],
       ["files it under its category", exactly_line("    #{c.finding}: 1 (0)")]]
        .each do |what, line|
        check("criterion 2, #{c.label}: #{what}",
              problems.empty? && run.stdout.match?(line),
              (problems + ["no line matches #{line.inspect}"]).join("; "))
      end
    end
    clean = write("clean.cs", image_of(worked_words))
    expect("criterion 2, the worked examples: passes",
           ["check", path("table.txt"), clean, path("good.mis")],
           status: FAILED_STATUS, output: exactly_line("#{CRITERION_2}: PASS"))
    word = criterion2_cases(@facts)[1].word
    pool = (0...8).map { |k| (word >> (16 * k)) & 0xffff }
    every = write("criterion2-every.cs",
                  image([0] * ADDRESSES, [0] * ADDRESSES, pool))
    expect("criterion 2, a reserved bit at every address: counts each " \
           "address once",
           ["check", path("table.txt"), every, path("good.mis")],
           status: FAILED_STATUS,
           output: exactly_line("    reserved bits 52-52 with LIT-VERT=1: " \
                                "65536 (0, 1, 2, 3, 4, 5, 6, 7, ...)"))
    test_criterion2_memory(every)
  end

  # What criterion 2 keeps of a finding found at every address: the count
  # of addresses, and no more of them than the eight it lists, so that a
  # table of many rules cannot make it hold addresses times findings.
  def test_criterion2_memory(every)
    loader = write("criterion2-memory.rb", <<~'RUBY')
      load ARGV.fetch(0)
      layout = Layout.new("primary", parse_image(read_file(ARGV.fetch(2))))
      decoder = Decoder.new(parse_table(ARGV.fetch(1)))
      reserved_findings(layout, decoder, layout.mapped).each_value do |h|
        h.each do |label, found|
          puts "#{label}: #{found.size}, keeps #{found.kept.size}"
        end
      end
    RUBY
    run = run_bounded(loader, [TOOL, path("table.txt"), every])
    want = "bits 52-52 with LIT-VERT=1: 65536, keeps 8\n"
    check("criterion 2, a reserved bit at every address: keeps the count " \
          "and eight addresses",
          run.status&.zero? && run.stdout == want,
          "#{run.ending}; stdout #{run.stdout.inspect}; " \
          "stderr #{run.stderr[0, 200].inspect}")
  end

  # check's criterion 5 on a dispatch-register load under each ALU
  # destination: the load passes input-FIFO bits 31:20 unchanged unless the
  # destination puts the A-port register on the Y bus, which the data
  # sheet gives codes 1 (DFA), 3 (FDA) and 10 (RAMA).
  def test_dispatch_load
    y_is_a = y_is_a_codes(@table)
    check("criterion 5: the table's Y=A destinations are 1, 3 and 10",
          y_is_a == [1, 3, 10], "found #{y_is_a.inspect}")
    (0...(1 << @facts.fields.fetch("DP-DESTINATION")[1])).each do |d|
      name = write("dispatch-load-#{d}.cs",
                   image_of(dispatch_load_words(@facts, d)))
      ok = !y_is_a.include?(d)
      passed = ok ? "passed" : "not passed"
      expect("criterion 5, DP-DESTINATION #{d}: #{passed} unchanged",
             ["check", path("table.txt"), name, path("good.mis")],
             status: FAILED_STATUS,
             output: exactly_line("  from 0: #{ok ? 'PASS' : 'FAIL'}; path " \
                                  "0 1; JMAP through the dispatch register " \
                                  "at 1 (condition always); loaded at 0 " \
                                  "from DBUS-SRC-SEL=IFIFO-UPPER, #{passed} " \
                                  "unchanged through the ALU"))
    end
  end

  # The worked examples of design-microword.md section 6.5, and a table
  # that marks one more field show=always.
  def test_show
    name = write("examples.cs", image_of(worked_words))
    expect("show: the worked examples",
           ["show", path("table.txt"), name, "primary", "0-2"], status: 0,
           output: exactly(WORKED_SHOW))
    edit = TableEdit.new("field DP-SOURCE 0 3\n",
                         "field DP-SOURCE 0 3 show=always\n")
    table = write("show-always.txt", edited_table(@table, [edit]))
    expect("show: a field marked show=always is listed at 0",
           ["show", table, path("tiny.cs"), "primary", "0"], status: 0,
           output: /\A    0 \[0\] (0{8} ){4} DP-SOURCE=0\(AQ\) LIT-VERT=0/)
  end

  # Usage errors, a missing file and an address range with escapes.
  def test_usage
    table = path("table.txt")
    [[], %w[decode a b c], ["check", table, path("tiny.cs")],
     ["show", table, path("tiny.cs"), "middle", "0"]].each do |args|
      run = run_bounded(TOOL, args)
      check("usage: #{args.size} arguments, #{args.first.inspect}",
            run.status == REFUSED_STATUS && run.stdout.empty?,
            run.ending)
    end
    expect("missing symbol file",
           ["check", table, *paths("tiny.cs", "absent.mis")],
           status: REFUSED_STATUS, error: /absent\.mis: No such file/)
    expect("address range with escapes",
           ["show", table, path("tiny.cs"), "primary", "1#{ESCAPE}"],
           status: REFUSED_STATUS, error: /bad address range 1\?\]0;title/)
    expect("address range past the last address",
           ["show", table, path("tiny.cs"), "primary", "65530-65536"],
           status: REFUSED_STATUS, error: /bad address range 65530-65536/)
    test_load_as_library
  end

  # A script that loads ucdecode.rb as a library, with arguments of its
  # own on the command line, gets its classes and runs nothing: no usage
  # message, no exit.
  def test_load_as_library
    loader = write("load-ucdecode.rb", <<~'RUBY')
      load ARGV.fetch(0)
      puts "loaded #{defined?(TableReader)}"
    RUBY
    run = run_bounded(loader, [TOOL, "show"])
    check("loading ucdecode.rb runs nothing",
          run.status&.zero? && run.stdout == "loaded constant\n" &&
          run.stderr.empty?,
          "#{run.ending}; stdout #{run.stdout.inspect}; " \
          "stderr #{run.stderr.inspect}")
  end

  private

  # The path of a file in the temporary directory.
  def path(name)
    File.join(@dir, name)
  end

  def paths(*names)
    names.map { |name| path(name) }
  end

  def write(name, contents)
    File.binwrite(path(name), contents)
    path(name)
  end

  def expect(label, args, status:, error: nil, output: nil)
    problems = run_problems(run_bounded(TOOL, args), "ucdecode.rb",
                            status: status, error: error, output: output)
    check(label, problems.empty?, problems.join("; "))
  end
end

def main
  Dir.mktmpdir("ucdecode-test") do |dir|
    suite = Suite.new(dir)
    suite.test_tables
    suite.test_images
    suite.test_symbols
    suite.test_accepted
    suite.test_faults
    suite.test_criterion2
    suite.test_dispatch_load
    suite.test_show
    suite.test_usage
    suite.finish
  end
rescue SystemCallError, IOError, RuntimeError => e
  $stderr.puts "test-ucdecode.rb: cannot run: #{e.message}"
  2
end

exit main

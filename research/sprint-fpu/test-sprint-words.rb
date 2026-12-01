#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests sprint-words.rb on synthetic input, nothing taken from the
# recovered material:
#
# - the decode-time stops of docs/design-sprint-fpu.md 6.1, on SOPs and
#   ISOPs built field by field: pairs the two phases define, which must
#   not stop, and each cause of a stop, on SPRINT version 2 and 1;
# - the transcribed 1987 chart's cells for an MB write of the condition
#   register;
# - the listing reader, on a complete listing and on each kind of
#   listing it must refuse;
# - the walk's edges it cannot follow;
# - the counter run as a program, bounded (research/test-support.rb): a
#   refused listing prints no count, and a walk that reaches an unmapped
#   address prints its edges but not its other counts.
#
#   test-sprint-words.rb
#
# Each check prints one line. Exit status: 0 when every check passes, 1
# when one fails.

require 'tmpdir'
require_relative '../test-support'
require_relative 'sprint-words'

COUNTER = File.join(__dir__, 'sprint-words.rb')

# An SOP's INSTR from its transfers, each [direction, device, control]
# with direction :read or :write (SPRINT's view), and its status fields.
def sop(mb: [:write, SINK, 0], fb: [:write, SINK, 0], sb_we: false,
        sb_pc: 0)
  mb_dir, mb_dev, mb_pc = mb
  fb_dir, fb_dev, fb_pc = fb
  (fb_dir == :read ? 1 : 0) | (sb_we ? 1 << 1 : 0) | (sb_pc << 2) |
    (fb_dev << 4) | (fb_pc << 7) | (mb_dir == :read ? 1 << 10 : 0) |
    (mb_pc << 11) | (mb_dev << 13)
end

# An ISOP's INSTR from its memory-bus transfer and its offset device and
# control; EVEN-ODD is 1, as in every literal ISOP of the image.
def isop(mb: [:write, SINK, 0], offset: [SINK, 0])
  mb_dir, mb_dev, mb_pc = mb
  offset_dev, offset_pc = offset
  1 | (offset_dev << 4) | (offset_pc << 7) |
    (mb_dir == :read ? 1 << 10 : 0) | (mb_pc << 11) | (mb_dev << 13)
end

# [what, fields, causes on version 2, causes on version 1]. The two
# phases define every pair below whose causes are empty: each transfer
# reads the state before the word.
STOP_CASES = [
  ['an MB read of a transposer while the float bus writes it',
   sop_fields(sop(mb: [:read, TA, 0], fb: [:write, TA, 0])), [], []],
  ['an MB write of a transposer while the float bus reads it',
   sop_fields(sop(mb: [:write, TB, 0], fb: [:read, TB, 0])), [], []],
  ['the bypass written from memory and read onto the float bus',
   sop_fields(sop(mb: [:write, BYPASS, 0], fb: [:read, BYPASS, 0])), [], []],
  ['an MB read of the status transposer beside a status capture',
   sop_fields(sop(mb: [:read, STATUS, 0], sb_we: true)), [], []],
  ['an MB read of the status transposer, nop, beside SB-PC post-add',
   sop_fields(sop(mb: [:read, STATUS, 0], sb_pc: 1)), [], []],
  ['an FB write of A and an MB read of C, both post-add, which move ' \
   "C's pointer once",
   sop_fields(sop(mb: [:read, TC, 1], fb: [:write, TA, 1])), [], []],
  ["an MB write of A and an FB read of the sink, equal controls on A's " \
   'pointer',
   sop_fields(sop(mb: [:write, TA, 2], fb: [:read, SINK, 2])), [], []],
  ['both transfers idle', sop_fields(sop), [], []],
  ['an FB write of the condition register, which has no path, beside ' \
   'an MB write of it',
   sop_fields(sop(mb: [:write, CONDITION, 0], fb: [:write, CONDITION, 0])),
   [], []],
  ['an FB control on the status transposer, which moves no pointer, ' \
   'beside SB-PC',
   sop_fields(sop(fb: [:read, STATUS, 1], sb_pc: 2)), [], []],
  ['different controls on the pointerless bypass',
   sop_fields(sop(mb: [:read, BYPASS, 1], fb: [:write, BYPASS, 2])), [], []],
  ['a status capture beside an MB write of a transposer, post-add on ' \
   'both pointers',
   sop_fields(sop(mb: [:write, TA, 1], sb_we: true, sb_pc: 1)), [], []],
  ['an MB write of transposer D',
   sop_fields(sop(mb: [:write, TD, 0])), [], [:transposer_d]],
  ['an FB read of transposer D',
   sop_fields(sop(fb: [:read, TD, 0])), [], [:transposer_d]],
  ['an FB write of transposer B, whose companion is transposer D',
   sop_fields(sop(fb: [:write, TB, 0])), [], [:companion_d]],
  ['an FB read of transposer B, which moves no companion',
   sop_fields(sop(fb: [:read, TB, 0])), [], []],
  ['an FB write of transposer A, whose companion C both versions have',
   sop_fields(sop(fb: [:write, TA, 1])), [], []],
  ['the two buses writing one transposer',
   sop_fields(sop(mb: [:write, TA, 0], fb: [:write, TA, 0])),
   [:double_write], [:double_write]],
  ['the two buses writing the bypass',
   sop_fields(sop(mb: [:write, BYPASS, 0], fb: [:write, BYPASS, 0])),
   [:double_write], [:double_write]],
  ['an MB write of the status transposer beside a status capture',
   sop_fields(sop(mb: [:write, STATUS, 0], sb_we: true)),
   [:double_write], [:double_write]],
  ["different controls on C's pointer: an FB write of A post-add, an " \
   'MB read of C post-clear',
   sop_fields(sop(mb: [:read, TC, 2], fb: [:write, TA, 1])),
   [:controls_differ], [:controls_differ]],
  ["different controls on A's pointer through the sink",
   sop_fields(sop(mb: [:read, TA, 1], fb: [:read, SINK, 2])),
   [:controls_differ], [:controls_differ]],
  ['different controls on the status pointer',
   sop_fields(sop(mb: [:read, STATUS, 1], sb_pc: 2)),
   [:controls_differ], [:controls_differ]],
  ['pointer control 3 on the memory bus',
   sop_fields(sop(mb: [:read, TA, 3])),
   [:pointer_control_3], [:pointer_control_3]],
  ['pointer control 3 on the float bus',
   sop_fields(sop(fb: [:read, TB, 3])),
   [:pointer_control_3], [:pointer_control_3]],
  ['SB-PC 3', sop_fields(sop(sb_pc: 3)),
   [:pointer_control_3], [:pointer_control_3]],
  ['two writes of transposer D with different controls',
   sop_fields(sop(mb: [:write, TD, 1], fb: [:write, TD, 2])),
   %i[double_write controls_differ],
   %i[transposer_d double_write controls_differ]],
  ['an ISOP whose MB read and offset reach one pointer with different ' \
   'controls',
   isop_fields(isop(mb: [:read, TA, 1], offset: [TA, 2])),
   [:controls_differ], [:controls_differ]],
  ['an ISOP whose MB write and offset reach one pointer with equal ' \
   'controls',
   isop_fields(isop(mb: [:write, TB, 1], offset: [TB, 1])), [], []],
  ['an ISOP whose offset is transposer D',
   isop_fields(isop(mb: [:read, BYPASS, 0], offset: [TD, 0])),
   [], [:transposer_d]],
  ['an ISOP offset control 3 on the sink',
   isop_fields(isop(mb: [:read, TA, 0], offset: [SINK, 3])),
   [:pointer_control_3], [:pointer_control_3]],
  ['an ISOP status offset, which moves no pointer, beside an MB control ' \
   'on the status transposer',
   isop_fields(isop(mb: [:read, STATUS, 2], offset: [STATUS, 1])), [], []]
].freeze

def check_stops(checks)
  STOP_CASES.each do |what, s, v2, v1|
    got = [decode_stops(s, 2), decode_stops(s, 1)]
    checks.check("stops: #{what}", got == [v2, v1],
                 "version 2 #{got[0]}, version 1 #{got[1]}")
  end
  equal = sop_fields(sop(mb: [:read, TC, 1], fb: [:write, TA, 1]))
  checks.check('stops: equal controls meet as :equal',
               pointer_meeting(sop_moves(equal)) == :equal,
               pointer_meeting(sop_moves(equal)).inspect)
end

def check_chart(checks)
  [TA, TB, TC, TD].each do |t|
    s = sop_fields(sop(mb: [:write, CONDITION, 0], fb: [:read, t, 0]))
    checks.check("chart: FB read #{DEVICE_NAMES[t]} / MB write C is " \
                 'marked', in_table?(VAS87_CHART, s), 'not marked')
  end
  s = sop_fields(sop(mb: [:write, CONDITION, 0], fb: [:read, BYPASS, 0]))
  checks.check('chart: FB read BR / MB write C is not marked',
               !in_table?(VAS87_CHART, s), 'marked')
end

WORD_FIELDS = 'SEQ-I=14(CONT) LIT-VERT=0'

# A listing line for address a: a word with fields, or unmapped.
def word_line(a, fields = WORD_FIELDS)
  format("%5d [%d] %s  %s\n", a, a, (['00000000'] * 4).join(' '), fields)
end

def unmapped_line(a)
  format("%5d unmapped\n", a)
end

# A complete listing: words at the addresses words gives, as address and
# fields, the rest unmapped.
def listing_lines(words)
  (0...LAYOUT_WORDS).map do |a|
    words.key?(a) ? word_line(a, words[a]) : unmapped_line(a)
  end
end

def refusal(lines)
  read_listing(lines)
  nil
rescue ListingError => e
  e.message
end

def check_listing(checks)
  words = { 7 => WORD_FIELDS, 8 => WORD_FIELDS }
  lines = listing_lines(words)
  read, unmapped = read_listing(lines)
  checks.check('listing: a complete listing is read',
               read.size == 2 && unmapped == LAYOUT_WORDS - 2,
               "words #{read.size}, unmapped #{unmapped}")
  explained = lines.dup.insert(8, ";   an explanation\n")
  checks.check('listing: an explanation under a word is read',
               refusal(explained).nil?, refusal(explained).to_s)
  bad = {
    'a missing address' => [lines[0...-1], /not listed: 1\z/],
    'an address listed twice' => [lines + [unmapped_line(5)],
                                  /line 65537: an address listed before/],
    'a line of another form' => [lines.dup.insert(3, "noise\n"),
                                 /line 4: not a word/],
    'a word without its sequencer instruction' =>
      [lines.dup.tap { |l| l[9] = word_line(9, 'LIT-VERT=0') },
       /line 10: not a word with its sequencer instruction/],
    'an explanation under no word' =>
      [[";   stray\n"] + lines, /line 1: an explanation under no word/],
    'an address outside the layout' =>
      [lines + [unmapped_line(LAYOUT_WORDS)], /outside the layout/]
  }
  bad.each do |what, (input, pattern)|
    message = refusal(input)
    checks.check("listing: refuses #{what}", message&.match?(pattern),
                 message.inspect)
  end
end

def check_walk(checks)
  last = LAYOUT_WORDS - 1
  flows = {
    100 => ['CJP', nil, 200],       # 200 holds no word
    101 => ['CJP', nil, :dispatch],
    102 => ['JSRP', nil, 103],
    103 => ['CRTN', true, 0],
    last => ['CONT', nil, 0]        # falls through off the layout
  }
  reached, unknown = reachable([100, 101, 102, last], flows)
  expected = { unmapped: 1, dispatch: 1, counter: 1, outside: 1 }
  checks.check('walk: each edge it cannot follow is counted',
               unknown == expected, unknown.inspect)
  checks.check('walk: an unmapped address is not a word reached',
               !reached.include?(200) && reached.include?(103),
               reached.sort.inspect)
end

# The synthetic program run: a symbol file and an Appendix E naming one
# routine, R1, and the two Paris routines; R1 holds an SOP that names
# transposer D. With leak set, R1 branches to an unmapped address.
def program_files(dir, leak:)
  words = {
    10 => 'SEQ-I=3(CJP) BR-BUS-SRC-SEL=1 INVT-BR=1',
    30 => 'SEQ-I=14(CONT) SPRINT-OP-SF=1 PMODE=0xc',
    31 => leak ? 'SEQ-I=3(CJP) NA-SF=60 INVT-BR=1' :
                 'SEQ-I=10(CRTN) INVT-BR=1',
    40 => 'SEQ-I=10(CRTN) INVT-BR=1',
    50 => 'SEQ-I=10(CRTN) INVT-BR=1'
  }
  symbols = [['MACRO-DISPATCH', 10, 10], [INITIAL_CODE, 20, 19],
             ['R1', 30, 31], ['MOVE-CONSTANT-ALWAYS', 40, 40],
             ['PHYSICAL-UNSIGNED-READ-PROCESSOR-N', 50, 50]]
  manual = "## Appendix E\n\n| Routines | What |\n|---|---|\n| R1 | x |\n"
  paths = %w[listing symbols manual].map { |n| File.join(dir, n) }
  File.binwrite(paths[0], listing_lines(words).join)
  File.binwrite(paths[1], symbols.map do |name, lo, hi|
    "(#{name} 0 0 0 0 #{lo} #{hi} 0 0 #{lo} #{hi})\n"
  end.join)
  File.binwrite(paths[2], manual)
  paths
end

def check_program(checks)
  Dir.mktmpdir('test-sprint-words') do |dir|
    listing, symbols, manual = program_files(dir, leak: false)
    run = run_bounded(COUNTER, [listing, symbols, manual])
    checks.check('program: a complete synthetic layout is counted',
                 run.status == 0 &&
                 run.stdout.include?('decode-time stops: on version 2 0, ' \
                                     'on version 1 1;') &&
                 run.stdout.include?('meeting a decode-time stop: on ' \
                                     'version 2 0, on version 1 1 (in R1)'),
                 "#{run.ending}: #{run.stdout}#{run.stderr}")

    short = File.join(dir, 'short')
    File.binwrite(short, File.binread(listing).lines[1..].join)
    run = run_bounded(COUNTER, [short])
    checks.check('program: a listing missing an address prints no count',
                 run.status == 2 && run.stdout.empty? &&
                 run.stderr.match?(/not listed: 1\n\z/),
                 "#{run.ending}: #{run.stderr}")

    listing, symbols, manual = program_files(dir, leak: true)
    run = run_bounded(COUNTER, [listing, symbols, manual])
    walk = run.stdout.lines.drop_while do |l|
      !l.start_with?('walk from the called')
    end
    checks.check('program: a walk reaching an unmapped address is ' \
                 'refused',
                 run.status == 1 && walk.size == 2 &&
                 walk[0].include?('does not map 1') &&
                 walk[1].include?('incomplete'),
                 "#{run.ending}: #{walk.join}")
  end
end

checks = Checks.new
check_stops(checks)
check_chart(checks)
check_listing(checks)
check_walk(checks)
check_program(checks)
exit(checks.finish)

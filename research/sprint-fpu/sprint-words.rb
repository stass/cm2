#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Counts the SPRINT and FPU words of one layout of a microcode image: the
# static counts docs/design-sprint-fpu.md and docs/design-fpu.md cite,
# for docs/host-measurements.md 9.
#
# Usage:
#
#   sprint-words.rb LISTING [SYMBOLS MANUAL]
#
# LISTING is what research/ucdecode.rb's show command prints for one
# layout's whole address range:
#
#   ruby research/ucdecode.rb show research/microword-fields.txt \
#       IMAGE.cs LAYOUT 0-65535 > LISTING
#
# The script counts nothing from part of a layout. It refuses a listing,
# with exit status 2 and a diagnostic that names the first bad line or
# the number of addresses missing, unless every address of the layout
# appears exactly once, as a word or as unmapped, and every line is a
# word with its sequencer instruction, an unmapped address or the
# explanation show prints under a word.
#
# SYMBOLS is the image's symbol file and MANUAL is docs/cm2-manual.md;
# give them with the primary layout's listing, since the script takes
# each routine's primary-layout addresses. With them it also counts the
# routines that hold an ISOP word, how many of those are among the
# routines cold boot issues (the first column of the manual's Appendix
# E) and the two Paris routines of research survey 34, the SPRINT words
# in the router's initialization routine, and, with their names, the
# routines holding each kind of word in which SPRINT meets the chips on
# the memory lanes and those holding a memory-bus read of the status
# transposer, and the routines holding a literal SOP that names
# transposer D, with how many of them have TD in their names, and, with
# their names, those holding a literal SOP that writes transposer B from
# the float bus, which stops on version 1.
#
# With them it also walks the sequencer's control flow from the first
# address of each of those called routines, where the dispatch table's
# jump enters it (docs/cm2-manual-microcode.md 4.5), through branches
# and calls, taking every condition that is not constant both ways and
# each call to return to the word after it. It counts what the walk
# reaches: words inside the called routines' own ranges and elsewhere,
# ISOP words, SPRINT words taking INSTR from the Y bus, and literal SOPs
# that meet a decode-time stop. It prints the edges the walk cannot
# follow: next addresses from the dispatch register or the counter
# register, addresses outside the layout, and reached addresses the
# listing does not map. The walk is complete only when it meets none and
# every called routine is in the symbol file; an incomplete walk's other
# counts are not printed, and the script exits with status 1.
#
# It also counts the SPRINT words on the path from a FIFO call to a
# routine (docs/cm2-manual-microcode.md 4.4, 4.5): those below the
# symbol file's initial code location, which hold the dispatch routine
# and the dispatch table, and those a second walk reaches from the first
# addresses of the symbol file's entries named DISPATCH, the dispatch
# routine and the dispatch cycles. That walk ends at the calls through
# the dispatch register, which enter the table; any other edge it cannot
# follow makes it incomplete, as above.
#
# A word's INSTR<15:0> is PMODE in bits 15:12, ALU-SF in 11:4 and FLAG in
# 3:0, the fields the listing names; a word with ARG-INSTR set takes
# INSTR from the Y bus, so only the count of such words is static. The
# SOP and ISOP layouts are those of docs/design-sprint-fpu.md 6.1. Among
# the literal SOPs and ISOPs it counts those that meet that section's
# decode-time stops on SPRINT version 2 and on version 1, and by cause
# (decode_stops below); with the ISOPs, it counts the words that read the
# status transposer onto the memory bus.
#
# It also counts, by the processor-chip operation of the word, the SPRINT
# words in which SPRINT and the chips meet on the memory lanes: SPRINT
# drives them (an SOP or ISOP memory-bus read, a SPRINT-RUG read with
# MB-ENABLE) while the chips read them, or SPRINT latches them (an active
# memory-bus write, a SPRINT-RUG write with MB-ENABLE) while the chips
# drive them. The chip operations are those of design-array.md 5.3, a
# RUG operation numbered by INSTR<2:0>. Of those words it counts the ones
# whose INSTR sets bits the chip operation requires to be 0 and the ones
# with a write enable, and it counts every array word with a literal
# INSTR that sets such bits (design-array.md 5.2).
#
# Two further groups of counts check TMC's 1987 programming restrictions
# against the image:
#
# - same-word: the literal SOPs in each cell that one of TMC's two 1987
#   tables of SOP encodings marks as giving undefined results, the chart
#   of the SPRINT user's manual (VAS87 p. 28) and the table in the header
#   of basic-sop-uc.lisp (ARC61 tape 2, cm-optional
#   paris/hardware/sprint/f6100/);
# - adjacent words: pairs of address-adjacent words w, w + 1 in which w's
#   sequencer instruction can continue to w + 1, both SPRINT words with a
#   literal INSTR, in the sequences VAS87 pp. 28-29 calls illegal for
#   timing, and around SPRINT-RUG writes. A pair joined by a jump is not
#   seen, and a conditional fall-through is counted as possible, so these
#   counts are a static approximation, not an execution count.
#
# It prints counts, table cell names and routine names, never an address
# or a microword, so its output may be quoted outside historical/; its
# diagnostics name lines of the listing, not addresses. It reads its
# inputs as data, byte for byte, and loads no code from them.
# test-sprint-words.rb, beside it, checks its rules on synthetic input.

SOP, LBL, LBH, RUG, ISOP = 1, 2, 3, 4, 5
SINK, BYPASS, STATUS, TA, TB, TC, TD, CONDITION = 0, 1, 2, 3, 4, 5, 6, 7
POINTERLESS = [BYPASS, CONDITION].freeze
DEVICE_NAMES = %w[SP BR ST TA TB TC TD C].freeze
PARIS_ROUTINES = %w[MOVE-CONSTANT-ALWAYS
    PHYSICAL-UNSIGNED-READ-PROCESSOR-N].freeze
ROUTER_INIT = 'ROUTER-INIT-CODE'
# The symbol-file entry whose first address is where routine code begins,
# after the dispatch routine and the dispatch table (an inference of
# docs/cm2-manual-microcode.md 4.5), and the word in the names of the
# entries for the dispatch routine and the dispatch cycles (4.4).
INITIAL_CODE = 'INITIAL-CODE-LOCATION'
DISPATCH_NAME = 'DISPATCH'
# Sequencer instructions that never continue to the next address, those
# that do not when their condition holds, and LOOP, which does only when
# its condition holds (research/microword-fields.txt, SEQ-I).
NO_FALL_THROUGH = %w[JZ JMAP JSRP JRP].freeze
TAKEN_WHEN_TRUE = %w[CJS CJP CJV CRTN CJPP].freeze
# Those that go to the branch address when taken (JMAP always, RPCT and
# TWB by their counter), those of them that call, and those that go to
# the counter register when not taken.
BRANCHING = %w[CJS JMAP CJP JSRP CJV JRP RPCT CJPP TWB].freeze
CALLING = %w[CJS JSRP].freeze
COUNTER_WHEN_NOT_TAKEN = %w[JSRP JRP].freeze
LAYOUT_WORDS = 65_536
# The SPRINT versions: version 1 has transposers A to C, version 2 A to
# D (docs/design-sprint-fpu.md 1.5). The causes of the decode-time stops
# decode_stops finds.
VERSIONS = [2, 1].freeze
STOP_CAUSES = {
  pointer_control_3: 'pointer control 3',
  transposer_d: 'naming transposer D',
  companion_d: 'an FB write of transposer B, whose companion D is absent',
  double_write: 'two writes of one storage element',
  controls_differ: 'two different controls on one pointer'
}.freeze
# The edges a walk cannot follow (see reachable).
UNKNOWN_EDGES = {
  dispatch: 'from the dispatch register',
  counter: 'from the counter register',
  outside: 'outside the layout',
  unmapped: 'at an address the listing does not map'
}.freeze

R = true
W = false

# Processor-chip operations by CM-OP-SF (manual 4.3), and RUG operations
# by INSTR<2:0>: those that read the memory lanes and those that drive
# them. ROUTE reads one half and drives the other.
CHIP_OPS = { 1 => 'LOADA', 2 => 'LOADB', 3 => 'STORE', 4 => 'READ',
             5 => 'LOADI', 6 => 'ROUTE' }.freeze
RUG_OPS = %w[RUG-W-C RUG-R-C RUG-W-A RUG-R-A RUG-op-4 RUG-NEWS RUG-op-6
             RUG-CUBE].freeze
CHIP_READS_LANES = %w[LOADA LOADB LOADI ROUTE RUG-W-C RUG-W-A RUG-NEWS
                      RUG-CUBE].freeze
CHIP_DRIVES_LANES = %w[STORE ROUTE RUG-R-C RUG-R-A].freeze
# The INSTR bits LOADA, LOADB, STORE and RUG require to be 0, by
# CM-OP-SF (design-array.md 5.2, from BETA p. 7). The other operations
# have none.
CHIP_MBZ = { 1 => 0x7000, 2 => 0x7000, 3 => 0x7078, 7 => 0x7e08 }.freeze

# The two 1987 tables: for a float-bus transfer, as direction (R, a read
# of the device onto the bus, or W) and device, the memory-bus transfers
# that give undefined results with it in one SOP. Neither table has a
# float-bus row for the status transposer or the condition register, nor
# a column for a memory-bus read of the sink. In the scan of the chart
# the cell for an FB read of transposer C with an MB write of the
# condition register holds a faint mark where the other transposers'
# cells hold an X; it is transcribed as marked (research survey 44,
# finding 3).
VAS87_CHART = {
  [R, TA] => [[R, TA], [W, TA], [W, CONDITION]],
  [R, TB] => [[R, TB], [W, TB], [W, CONDITION]],
  [R, TC] => [[R, TC], [W, TC], [W, CONDITION]],
  [R, TD] => [[R, TD], [W, TD], [W, CONDITION]],
  [R, BYPASS] => [[R, BYPASS], [W, BYPASS]],
  [R, SINK] => [[R, TA], [W, TA], [W, TC]],
  [W, TA] => [[R, TA], [R, TC], [W, TA], [W, TC], [W, CONDITION]],
  [W, TB] => [[R, TB], [R, TD], [W, TB], [W, TD], [W, CONDITION]],
  [W, TC] => [[R, TA], [R, TC], [W, TA], [W, TC], [W, CONDITION]],
  [W, TD] => [[R, TB], [R, TD], [W, TB], [W, TD], [W, CONDITION]],
  [W, BYPASS] => [[R, BYPASS], [W, BYPASS]],
  [W, SINK] => [[W, SINK]]
}.freeze
BASIC_SOP_TABLE = {
  [R, TA] => [[R, TA], [W, TA], [W, TC]],
  [R, TB] => [[R, TB], [W, TB], [W, TD]],
  [R, TC] => [[R, TC], [W, TA], [W, TC]],
  [R, TD] => [[R, TD], [W, TB], [W, TD]],
  [R, BYPASS] => [[R, BYPASS], [W, BYPASS]],
  [W, TA] => [[R, TA], [R, TC], [W, TA], [W, TC]],
  [W, TB] => [[R, TB], [R, TD], [W, TB], [W, TD]],
  [W, TC] => [[R, TA], [R, TC], [W, TA], [W, TC]],
  [W, TD] => [[R, TB], [R, TD], [W, TB], [W, TD]],
  [W, BYPASS] => [[R, BYPASS], [W, BYPASS]],
  [W, SINK] => [[W, SINK]]
}.freeze

# The forms of line ucdecode.rb's show prints: a word, as its address,
# its pool index, its four 32-bit words and its fields; an unmapped
# address; and the explanation of the word above it.
WORD_LINE = /\A\s*(\d+) \[\d+\](?: \h{8}){4}\s+(.*)\z/n
UNMAPPED_LINE = /\A\s*(\d+) unmapped\z/n
EXPLANATION_LINE = /\A;/n
SEQ_FIELD = /(?:\A| )SEQ-I=\d+\(([A-Z]+)\)/n

class ListingError < StandardError; end

# The address, the fields and the mnemonic of the sequencer instruction
# of one word line, absent fields being 0; nil for a line of another
# form or a word line without a sequencer instruction.
def parse_word(line)
  head = line.chomp.match(WORD_LINE)
  return nil unless head

  seq = head[2][SEQ_FIELD, 1]
  return nil unless seq

  fields = Hash.new(0)
  head[2].split.each do |token|
    name, value = token.split('=', 2)
    next unless value

    number = value[/\A(0x\h+|\d+)/, 1]
    next unless number

    fields[name] = number.start_with?('0x') ? Integer(number[2..], 16) :
                                              Integer(number, 10)
  end
  [Integer(head[1], 10), fields, seq]
end

# Reads a listing, given as its lines: the fields and sequencer mnemonic
# of each mapped address, and the number of unmapped addresses. Raises
# ListingError, naming the first bad line, unless every line is a word,
# an unmapped address or an explanation under a word, and every address
# of the layout is listed exactly once.
def read_listing(lines)
  words = {}
  listed = Array.new(LAYOUT_WORDS, false)
  unmapped = 0
  under_word = false
  lines.each_with_index do |line, index|
    where = "line #{index + 1}"
    if line.match?(EXPLANATION_LINE)
      raise ListingError, "#{where}: an explanation under no word" unless
        under_word

      under_word = false
      next
    end

    word = parse_word(line)
    unmapped_line = word ? nil : line.chomp.match(UNMAPPED_LINE)
    unless word || unmapped_line
      raise ListingError, "#{where}: not a word with its sequencer " \
                          'instruction, an unmapped address or an explanation'
    end
    address = word ? word[0] : Integer(unmapped_line[1], 10)
    raise ListingError, "#{where}: an address outside the layout" if
      address >= LAYOUT_WORDS
    raise ListingError, "#{where}: an address listed before" if
      listed[address]

    listed[address] = true
    if word
      words[address] = word.drop(1)
    else
      unmapped += 1
    end
    under_word = !word.nil?
  end
  missing = listed.count(false)
  raise ListingError, "addresses of the layout not listed: #{missing}" if
    missing.positive?

  [words, unmapped]
end

# A word's sequencer condition: true or false when BR-CNTL selects none,
# INVT-BR deciding which; nil when it depends on the machine.
def constant_condition(fields)
  fields['BR-CNTL'].zero? ? fields['INVT-BR'] == 1 : nil
end

# Whether a word's sequencer instruction can continue to the next
# address. A condition is constant when BR-CNTL selects none (code 0,
# false), INVT-BR inverting it to true.
def falls_through?(seq, fields)
  return false if NO_FALL_THROUGH.include?(seq)

  constant = constant_condition(fields)
  return false if TAKEN_WHEN_TRUE.include?(seq) && constant == true
  return false if seq == 'LOOP' && constant == false

  true
end

def instr_of(fields)
  ((fields['PMODE'] << 12) | (fields['ALU-SF'] << 4) | fields['FLAG']) &
    0xffff
end

def transposer?(device)
  device >= TA && device <= TD
end

# A and C are companions, and so are B and D.
def companion(device)
  TA + ((device - TA) ^ 2)
end

# The decoded SOP fields of design-sprint-fpu.md 6.1.
def sop_fields(instr)
  {
    fb_read: instr[0] == 1, sb_we: instr[1] == 1, sb_pc: (instr >> 2) & 3,
    fb_dev: (instr >> 4) & 7, fb_pc: (instr >> 7) & 3, bit9: instr[9] == 1,
    mb_read: instr[10] == 1, mb_pc: (instr >> 11) & 3, mb_dev: instr >> 13
  }
end

# An ISOP has the SOP's memory-bus fields and reads its offset device.
def isop_fields(instr)
  {
    fb_read: true, sb_we: false, sb_pc: 0,
    fb_dev: (instr >> 4) & 7, fb_pc: (instr >> 7) & 3, bit9: false,
    mb_read: instr[10] == 1, mb_pc: (instr >> 11) & 3, mb_dev: instr >> 13
  }
end

def idle?(device, read, pc)
  device == SINK && !read && pc.zero?
end

# The pointers one transfer's pointer control moves, each with the
# control: the sink's control moves transposer A's; an FB write moves the
# companion's with its own; the status transposer has no float-bus path.
# A nop control moves nothing.
def moved_pointers(device, read, pc, float_bus)
  return [] if pc.zero?
  return [[TA, pc]] if device == SINK
  return [] if POINTERLESS.include?(device)
  return(float_bus ? [] : [[STATUS, pc]]) if device == STATUS

  moved = [[device, pc]]
  moved << [companion(device), pc] if float_bus && !read
  moved
end

# How the controls of one word meet: :differ when two different controls
# reach one pointer (a decode-time stop), :equal when only equal ones do
# (they act once), nil when no pointer is reached twice.
def pointer_meeting(moved)
  by_pointer = moved.group_by(&:first).values.select { |m| m.size > 1 }
  return nil if by_pointer.empty?

  by_pointer.any? { |m| m.map(&:last).uniq.size > 1 } ? :differ : :equal
end

def sop_moves(s)
  moved = moved_pointers(s[:mb_dev], s[:mb_read], s[:mb_pc], false) +
          moved_pointers(s[:fb_dev], s[:fb_read], s[:fb_pc], true)
  moved << [STATUS, s[:sb_pc]] if s[:sb_pc] != 0
  moved
end

# The storage element one transfer writes, pointers apart, named by its
# device, or nil (design-sprint-fpu.md 6.1, 6.3): a write of a transposer
# writes the row at its pointer; of the bypass or the condition register,
# the register; of the status transposer, the slice at the status
# pointer. A read writes nothing, the sink latches nothing, and the float
# bus has no path to the status transposer or the condition register
# (sprint-fb-no-path).
def written_element(device, read, float_bus)
  return nil if read || device == SINK
  return nil if float_bus && [STATUS, CONDITION].include?(device)

  device
end

# Whether two transfers of one word write one storage element. A status
# capture writes bit p of every slice, p the status pointer, and shares
# bit p of slice p with a memory-bus write of the status transposer, so
# both are named STATUS.
def double_write?(s)
  written = [written_element(s[:mb_dev], s[:mb_read], false),
             written_element(s[:fb_dev], s[:fb_read], true)]
  written << STATUS if s[:sb_we]
  written.compact!
  written.uniq.size < written.size
end

# The causes for which design-sprint-fpu.md 6.1 stops a literal SOP or
# ISOP at decode on SPRINT version 1 or 2, empty when it executes: a
# pointer control of 3; a transfer naming transposer D, on version 1; on
# version 1, an FB write of transposer B, whose companion is the absent
# transposer D (an ISOP's offset is a read, so never this); two
# transfers writing one storage element; two different controls reaching
# one pointer, which equal controls move once (sprint-pointer-once).
# Each transfer reads the state before the word, so a read beside a
# write of the same element is no stop. The section's other stops are
# counted apart or cannot occur: SPRINT-OP 6 and 7 are counted by
# operation and a SPRINT-RUG naming registers 10 to 15 by itself, an
# ISOP's stop on a chip action that reads or writes memory depends on
# the word's chip operation, and no word loads both FPU latches, each
# being one value of LIT-VERT (design-microword.md 7.8).
def decode_stops(s, version)
  causes = []
  if [s[:mb_pc], s[:fb_pc], s[:sb_pc]].include?(3)
    causes << :pointer_control_3
  end
  if version == 1 && [s[:mb_dev], s[:fb_dev]].include?(TD)
    causes << :transposer_d
  end
  causes << :companion_d if version == 1 && !s[:fb_read] && s[:fb_dev] == TB
  causes << :double_write if double_write?(s)
  causes << :controls_differ if pointer_meeting(sop_moves(s)) == :differ
  causes
end

def cell_name(s)
  "FB #{s[:fb_read] ? 'read' : 'write'} #{DEVICE_NAMES[s[:fb_dev]]} / " \
    "MB #{s[:mb_read] ? 'read' : 'write'} #{DEVICE_NAMES[s[:mb_dev]]}"
end

# Whether one of the 1987 tables marks the SOP's pair of transfers.
def in_table?(table, s)
  (table[[s[:fb_read], s[:fb_dev]]] || []).include?([s[:mb_read], s[:mb_dev]])
end

# What one word does with SPRINT's devices, for the adjacent-word checks:
# the devices it writes from and reads onto each bus, whether it writes
# a SPRINT-RUG register and which. A word without a literal INSTR is nil.
def device_use(op, literal, instr)
  return nil unless literal

  use = { op: op, mb_write: nil, mb_read: nil, fb_write: nil,
          fb_read: nil, rug_write: nil }
  case op
  when SOP, ISOP
    s = op == SOP ? sop_fields(instr) : isop_fields(instr)
    unless idle?(s[:mb_dev], s[:mb_read], s[:mb_pc])
      use[s[:mb_read] ? :mb_read : :mb_write] = s[:mb_dev]
    end
    unless idle?(s[:fb_dev], s[:fb_read], s[:fb_pc])
      use[s[:fb_read] ? :fb_read : :fb_write] = s[:fb_dev]
    end
  when RUG
    read = instr[0] == 1
    use[:rug_write] = (instr >> 1) & 15 unless read
    # With MB-ENABLE, a write latches the memory word into the bypass and
    # a read drives the bypass onto the memory bus.
    use[read ? :mb_read : :mb_write] = BYPASS if instr[5] == 1
  end
  use
end

# Whether a SPRINT word drives the memory lanes (:drives), latches them
# (:latches) or neither (nil).
def sprint_lane_role(op, instr)
  case op
  when SOP, ISOP
    s = op == SOP ? sop_fields(instr) : isop_fields(instr)
    return :drives if s[:mb_read]
    return :latches unless idle?(s[:mb_dev], s[:mb_read], s[:mb_pc])
  when RUG
    return(instr[0] == 1 ? :drives : :latches) if instr[5] == 1
  end
  nil
end

# The processor-chip operation of a word, a RUG operation by INSTR<2:0>;
# nil for NOP and undefined codes.
def chip_op_name(cm_op, instr)
  cm_op == 7 ? RUG_OPS[instr & 7] : CHIP_OPS[cm_op]
end

# The symbol file's entries: name, and first and last primary-layout
# address (fields 6 and 7), for each line with seven fields or more
# whose two addresses are decimal integers.
def symbol_entries(path)
  entries = []
  File.foreach(path, mode: 'rb') do |line|
    f = line.delete('()').split
    next if f.size < 7

    lo = Integer(f[5], 10, exception: false)
    hi = Integer(f[6], 10, exception: false)
    entries << [f[0], lo, hi] if lo && hi
  end
  entries
end

# Routine ranges of the symbol file, leaving out empty ranges and ranges
# of 4,000 words or more, which would span many routines.
def routine_ranges(entries)
  entries.select { |_, lo, hi| hi >= lo && hi - lo < 4000 }
end

def routine_at(ranges, address)
  hit = ranges.select { |_, lo, hi| lo <= address && address <= hi }
  hit.min_by { |_, lo, hi| hi - lo }&.first
end

# Where control can go after one word, as [addresses, unknowns]: the
# addresses inside the layout the walk follows, and the sources it
# cannot follow (:dispatch, :counter or :outside). A return ends the
# path; a call's callee returns to the word after the call.
def successors(address, flow)
  seq, condition, target = flow
  taken = condition != false
  not_taken = condition != true
  nexts = []
  unknowns = []
  # TWB continues when its condition holds and takes the branch address
  # when it fails with the counter at 0; RPCT branches by its counter.
  case seq
  when 'JZ' then return [[], []]
  when 'CRTN' then nexts << address + 1 if not_taken
  when 'LOOP', 'TWB' then nexts << address + 1 if taken
  when 'JMAP', 'JRP' then nil
  when 'RPCT', 'RFCT' then nexts << address + 1
  else
    nexts << address + 1 if not_taken || CALLING.include?(seq) ||
                            !BRANCHING.include?(seq)
  end
  branches = case seq
             when 'JMAP', 'RPCT' then true
             when 'TWB' then not_taken
             else taken
             end
  if BRANCHING.include?(seq) && branches
    if target.is_a?(Integer)
      nexts << target
    else
      unknowns << target
    end
  end
  if COUNTER_WHEN_NOT_TAKEN.include?(seq) && not_taken
    unknowns << :counter
  end
  outside, inside = nexts.partition { |a| a >= LAYOUT_WORDS }
  unknowns << :outside unless outside.empty?
  [inside, unknowns]
end

# The words reachable from starts, and the edges met on the way that the
# walk cannot follow, one count per word and source: those of successors,
# and :unmapped for a reached address the listing gives no word. A start
# outside the layout counts as :outside.
def reachable(starts, flows)
  seen = {}
  reached = []
  unknown = Hash.new(0)
  queue = starts.dup
  until queue.empty?
    address = queue.pop
    next if seen[address]

    seen[address] = true
    flow = flows[address]
    unless flow
      inside = address >= 0 && address < LAYOUT_WORDS
      unknown[inside ? :unmapped : :outside] += 1
      next
    end
    reached << address
    nexts, unknowns = successors(address, flow)
    unknowns.uniq.each { |source| unknown[source] += 1 }
    queue.concat(nexts.reject { |a| seen[a] })
  end
  [reached, unknown]
end

def edges_line(unknown)
  UNKNOWN_EDGES.map { |source, name| "#{name} #{unknown[source]}" }
               .join(', ')
end

# The routine names of the first column of Appendix E's table.
def appendix_e_routines(path)
  names = []
  inside = false
  File.foreach(path, mode: 'rb') do |line|
    inside = line.start_with?('## Appendix E') if line.start_with?('## ')
    next unless inside && line.start_with?('| ')

    cell = line.split('|')[1].strip
    next if cell == 'Routines' || cell.start_with?('---')

    names.concat(cell.split(',').map(&:strip))
  end
  names
end

# Counts one literal SOP's or ISOP's decode-time stops into c: whether it
# stops on each version, and its causes on version 1, which meets every
# cause version 2 does and one more.
def count_stops(c, kind, s)
  VERSIONS.each do |version|
    c["#{kind} stop on version #{version}"] += 1 unless
      decode_stops(s, version).empty?
  end
  decode_stops(s, 1).each { |cause| c["#{kind} stop #{cause}"] += 1 }
end

def stops_line(c, kind)
  versions = VERSIONS.map do |v|
    "on version #{v} #{c["#{kind} stop on version #{v}"]}"
  end
  causes = STOP_CAUSES.map do |cause, name|
    "#{name} #{c["#{kind} stop #{cause}"]}"
  end
  "#{versions.join(', ')}; by cause, on version 1: #{causes.join(', ')}"
end

# Loaded by test-sprint-words.rb for the definitions above, the file ends
# here; run as a program, it counts.
return unless __FILE__ == $PROGRAM_NAME

unless [1, 3].include?(ARGV.size)
  warn 'usage: sprint-words.rb LISTING [SYMBOLS MANUAL]'
  exit(2)
end

# Every counter, so that a misspelled name raises instead of counting
# nothing.
STOP_COUNTERS = %w[sop isop].flat_map do |kind|
  VERSIONS.map { |v| "#{kind} stop on version #{v}" } +
    STOP_CAUSES.keys.map { |cause| "#{kind} stop #{cause}" }
end
COUNTERS = ((1..7).map { |op| "op #{op}" } + STOP_COUNTERS + [
  'arg-instr', 'chip mbz', 'with LOADA or LOADB',
  'with LOADA or LOADB, driving', 'meeting with pmode', 'meeting with mbz',
  'meeting with write enable', 'chip op, instr from the y bus',
  'isop with cm op', 'isop literal', 'isop even-odd 1', 'isop pointer equal',
  'isop pointer differ', 'isop in vas87 chart', 'sop literal',
  'sop idle mb', 'sop idle fb', 'sop bit 9', 'sop fb status',
  'sop fb status with LOADB', 'sop pointerless pc', 'sop pointer equal',
  'sop bypass both ways', 'sop companion read', 'sop both buses idle',
  'status mb read', 'rug register 10 to 15',
  'pairs with a non-literal word', 'pairs',
  'mb write of a transposer, then a read of it',
  'mb write of a transposer, then an mb read of it',
  'mb write of a transposer, then an fb read of it',
  'mb write of the bypass, then an mb read of it',
  'fb write of the bypass, then an fb read of it',
  'mb write of the condition register, then an fb transfer of a transposer',
  'SPRINT-RUG write, then an SOP or ISOP',
  'SOP or ISOP, then a SPRINT-RUG write of register 4'
]).freeze

listing = ARGV.fetch(0)
begin
  listed, unmapped = read_listing(File.foreach(listing, mode: 'rb'))
rescue ListingError, SystemCallError => e
  warn "sprint-words.rb: #{listing}: #{e.message}"
  exit(2)
end

c = COUNTERS.to_h { |name| [name, 0] }
c.default_proc = proc { |_, name| raise KeyError, "no counter #{name}" }
funcs = Hash.new(0)
vas87_cells = Hash.new(0)
basic_cells = Hash.new(0)
meets = Hash.new(0)
meet_words = []
words = []
uses = {}
falls = {}
flows = {}
sprint_words = {}
status_reads = []
transposer_d_sops = []
companion_d_sops = []
listed.keys.sort.each do |address|
  fields, seq = listed[address]
  falls[address] = falls_through?(seq, fields)
  # The branch address: NA-SF, or the dispatch register when BR-BUS-SRC-SEL
  # selects it (research/microword-fields.txt).
  target = fields['BR-BUS-SRC-SEL'] == 1 ? :dispatch : fields['NA-SF']
  flows[address] = [seq, constant_condition(fields), target]
  if fields['LIT-VERT'] == 4 && fields['FPARG-INSTR'].zero? &&
     fields['STATIC-FPARG-INSTR'].zero?
    funcs[(fields['FP-S-SF'] >> 4) & 31] += 1
  end
  mbz = CHIP_MBZ.fetch(fields['CM-OP-SF'], 0)
  if fields['ARG-INSTR'].zero? && !(instr_of(fields) & mbz).zero?
    c['chip mbz'] += 1
  end
  op = fields['SPRINT-OP-SF']
  next if op.zero?

  words << [address, op]
  c["op #{op}"] += 1
  literal = fields['ARG-INSTR'].zero?
  c['arg-instr'] += 1 unless literal
  instr = instr_of(fields)
  sprint_words[address] = [op, literal, instr]
  uses[address] = device_use(op, literal, instr) || :unknown
  cm_op = fields['CM-OP-SF']
  if [1, 2].include?(cm_op)
    c['with LOADA or LOADB'] += 1
    drives = [SOP, ISOP].include?(op) && literal && instr[10] == 1
    c['with LOADA or LOADB, driving'] += 1 if drives
  end
  if literal
    chip = chip_op_name(cm_op, instr)
    role = sprint_lane_role(op, instr)
    meet = nil
    if chip && role == :drives && CHIP_READS_LANES.include?(chip)
      meet = "SPRINT drives, the chips read: #{chip}"
    elsif chip && role == :latches && CHIP_DRIVES_LANES.include?(chip)
      meet = "SPRINT latches, the chips drive: #{chip}"
    end
    if meet
      meets[meet] += 1
      meet_words << [address, chip, role]
      # INSTR<15> is the chips' PMODE bit (design-array.md 5.2).
      c['meeting with pmode'] += 1 if instr[15] == 1
      c['meeting with mbz'] += 1 unless (instr & mbz).zero?
      c['meeting with write enable'] += 1 unless fields['WE-CNTL'].zero?
    end
  elsif !cm_op.zero?
    c['chip op, instr from the y bus'] += 1
  end
  # A SPRINT-RUG names its register in INSTR<4:1>.
  if op == RUG && literal && ((instr >> 1) & 15) >= 10
    c['rug register 10 to 15'] += 1
  end
  if op == ISOP
    c['isop with cm op'] += 1 unless cm_op.zero?
    if literal
      s = isop_fields(instr)
      c['isop literal'] += 1
      c['isop even-odd 1'] += 1 if instr[0] == 1
      # The offset read moves only its own pointer, as an FB read does.
      meeting = pointer_meeting(sop_moves(s))
      c["isop pointer #{meeting}"] += 1 if meeting
      count_stops(c, 'isop', s)
      c['isop in vas87 chart'] += 1 if in_table?(VAS87_CHART, s)
      if s[:mb_read] && s[:mb_dev] == STATUS
        c['status mb read'] += 1
        status_reads << address
      end
    end
  end
  next unless op == SOP && literal

  s = sop_fields(instr)
  c['sop literal'] += 1
  c['sop idle mb'] += 1 if idle?(s[:mb_dev], s[:mb_read], s[:mb_pc])
  c['sop idle fb'] += 1 if idle?(s[:fb_dev], s[:fb_read], s[:fb_pc])
  c['sop bit 9'] += 1 if s[:bit9]
  if s[:fb_dev] == STATUS
    c['sop fb status'] += 1
    c['sop fb status with LOADB'] += 1 if cm_op == 2
  end
  if (POINTERLESS.include?(s[:mb_dev]) && s[:mb_pc] != 0) ||
     (POINTERLESS.include?(s[:fb_dev]) && s[:fb_pc] != 0)
    c['sop pointerless pc'] += 1
  end
  count_stops(c, 'sop', s)
  if decode_stops(s, 1).include?(:transposer_d)
    transposer_d_sops << address
  end
  companion_d_sops << address if decode_stops(s, 1).include?(:companion_d)
  if s[:mb_read] && s[:mb_dev] == STATUS
    c['status mb read'] += 1
    status_reads << address
  end
  c['sop pointer equal'] += 1 if pointer_meeting(sop_moves(s)) == :equal
  if s[:mb_dev] == BYPASS && s[:fb_dev] == BYPASS &&
     s[:mb_read] != s[:fb_read]
    c['sop bypass both ways'] += 1
  end
  if transposer?(s[:mb_dev]) && !s[:mb_read] && s[:fb_read] &&
     s[:fb_dev] == companion(s[:mb_dev])
    c['sop companion read'] += 1
  end
  # Both buses idle: the sink written from both buses with nop controls,
  # which both tables' sink cell covers; counted apart.
  both_idle = idle?(s[:mb_dev], s[:mb_read], s[:mb_pc]) &&
              idle?(s[:fb_dev], s[:fb_read], s[:fb_pc])
  if both_idle
    c['sop both buses idle'] += 1
    next
  end
  vas87_cells[cell_name(s)] += 1 if in_table?(VAS87_CHART, s)
  basic_cells[cell_name(s)] += 1 if in_table?(BASIC_SOP_TABLE, s)
end

# Adjacent pairs w, w + 1 where w can continue to w + 1.
uses.each do |address, use|
  following = uses[address + 1]
  next unless following && falls[address]

  if use == :unknown || following == :unknown
    c['pairs with a non-literal word'] += 1
    next
  end
  c['pairs'] += 1
  written = use[:mb_write]
  if written && transposer?(written)
    if following[:mb_read] == written || following[:fb_read] == written
      c['mb write of a transposer, then a read of it'] += 1
    end
    if following[:mb_read] == written
      c['mb write of a transposer, then an mb read of it'] += 1
    end
    if following[:fb_read] == written
      c['mb write of a transposer, then an fb read of it'] += 1
    end
  end
  if written == BYPASS && following[:mb_read] == BYPASS
    c['mb write of the bypass, then an mb read of it'] += 1
  end
  if use[:fb_write] == BYPASS && following[:fb_read] == BYPASS
    c['fb write of the bypass, then an fb read of it'] += 1
  end
  fb_next = following[:fb_read] || following[:fb_write]
  if written == CONDITION && fb_next && transposer?(fb_next)
    c['mb write of the condition register, then an fb transfer of a ' \
      'transposer'] += 1
  end
  if use[:rug_write] && [SOP, ISOP].include?(following[:op])
    c['SPRINT-RUG write, then an SOP or ISOP'] += 1
  end
  if [SOP, ISOP].include?(use[:op]) && following[:rug_write] == 4
    c['SOP or ISOP, then a SPRINT-RUG write of register 4'] += 1
  end
end

names = { SOP => 'SOP', LBL => 'LBL', LBH => 'LBH', RUG => 'SPRINT-RUG',
          ISOP => 'ISOP', 6 => 'SPRINT-OP 6', 7 => 'SPRINT-OP 7' }
puts "listing: every address once; words #{listed.size}, unmapped " \
     "addresses #{unmapped}"
puts 'SPRINT words by operation: ' +
     names.map { |op, name| "#{name} #{c["op #{op}"]}" }.join(', ')
puts "SPRINT words taking INSTR from the Y bus: #{c['arg-instr']}"
puts "literal SOPs: #{c['sop literal']}"
puts "  idle memory-bus transfer (sink, write, nop): #{c['sop idle mb']}"
puts "  idle float-bus transfer (sink, write, nop): #{c['sop idle fb']}"
puts "  both transfers idle: #{c['sop both buses idle']}"
puts "  unused bit 9 set: #{c['sop bit 9']}"
puts "  float-bus transfer naming the status transposer: " \
     "#{c['sop fb status']}, with a chip LOADB: " \
     "#{c['sop fb status with LOADB']}"
puts "  pointer control on the bypass or the condition register: " \
     "#{c['sop pointerless pc']}"
puts "  decode-time stops: #{stops_line(c, 'sop')}"
puts "  reading the status transposer onto the memory bus, with the " \
     "ISOPs that do: #{c['status mb read']}"
puts "  equal controls reaching one pointer: #{c['sop pointer equal']}"
puts "  bypass written from one bus and read onto the other: " \
     "#{c['sop bypass both ways']}"
puts "  transposer written from memory, companion read onto the float " \
     "bus: #{c['sop companion read']}"
puts "  in a cell of the VAS87 p. 28 chart, both-idle SOPs apart: " \
     "#{vas87_cells.values.sum}"
vas87_cells.sort.each { |cell, n| puts "    #{cell}: #{n}" }
puts "  in a cell of the basic-sop-uc.lisp table, both-idle SOPs apart: " \
     "#{basic_cells.values.sum}"
basic_cells.sort.each { |cell, n| puts "    #{cell}: #{n}" }
puts "SPRINT words with a chip LOADA or LOADB: " \
     "#{c['with LOADA or LOADB']}, of which an SOP or ISOP drives the " \
     "memory lanes: #{c['with LOADA or LOADB, driving']}"
puts 'SPRINT words meeting the chips on the memory lanes, literal INSTR: ' \
     "#{meets.values.sum}"
meets.sort.each { |name, n| puts "  #{name}: #{n}" }
puts "  with INSTR<15>, the chips' PMODE bit, set: #{c['meeting with pmode']}"
puts '  setting INSTR bits their chip operation requires to be 0: ' \
     "#{c['meeting with mbz']}; with a write enable: " \
     "#{c['meeting with write enable']}"
puts 'array words with a literal INSTR setting bits their chip operation ' \
     "requires to be 0: #{c['chip mbz']}"
puts 'SPRINT words with a chip operation and INSTR from the Y bus: ' \
     "#{c['chip op, instr from the y bus']}"
puts "ISOP words with a CM operation: #{c['isop with cm op']}; literal " \
     "ISOPs: #{c['isop literal']}, with EVEN-ODD 1: " \
     "#{c['isop even-odd 1']}; with equal controls reaching one pointer: " \
     "#{c['isop pointer equal']}, with different ones: " \
     "#{c['isop pointer differ']}; in a cell of the VAS87 chart: " \
     "#{c['isop in vas87 chart']}"
puts "  decode-time stops of literal ISOPs: #{stops_line(c, 'isop')}"
puts 'literal SPRINT-RUG words naming registers 10 to 15, a decode-time ' \
     "stop: #{c['rug register 10 to 15']}"
puts "adjacent SPRINT word pairs, w continuing to w + 1: #{c['pairs']} " \
     "with literal INSTR, #{c['pairs with a non-literal word']} with a " \
     "word taking INSTR from the Y bus"
['mb write of a transposer, then a read of it',
 'mb write of a transposer, then an mb read of it',
 'mb write of a transposer, then an fb read of it',
 'mb write of the bypass, then an mb read of it',
 'fb write of the bypass, then an fb read of it',
 'mb write of the condition register, then an fb transfer of a transposer',
 'SPRINT-RUG write, then an SOP or ISOP',
 'SOP or ISOP, then a SPRINT-RUG write of register 4'].each do |name|
  puts "  #{name}: #{c[name]}"
end
puts 'literal FP statics by FUNC (bits 8:4): ' +
     funcs.sort.map { |code, n| "#{code}:#{n}" }.join(' ')

exit(0) if ARGV.size < 3

entries = symbol_entries(ARGV.fetch(1))
ranges = routine_ranges(entries)
called = appendix_e_routines(ARGV.fetch(2)) + PARIS_ROUTINES
known = ranges.map(&:first)
isop_routines = words.select { |_, op| op == ISOP }
                     .map { |address, _| routine_at(ranges, address) }
                     .compact.uniq
router = ranges.find { |name, _, _| name == ROUTER_INIT }
router_words = words.count do |address, _|
  router && router[1] <= address && address <= router[2]
end
puts "routines holding an ISOP word: #{isop_routines.size}"
puts "called routines found in the symbol file: " \
     "#{(called & known).size} of #{called.uniq.size}"
puts "called routines holding an ISOP word: #{(isop_routines & called).size}"
puts "SPRINT words in #{ROUTER_INIT}: " \
     "#{router ? router_words : 'routine not found'}"
meet_routines = Hash.new { |h, k| h[k] = [] }
meet_words.each do |address, chip, role|
  name = routine_at(ranges, address)
  meet_routines["#{role} #{chip}"] << name if name
end
meet_routines.sort.each do |kind, holders|
  puts "routines holding a word where SPRINT #{kind}: #{holders.uniq.size} " \
       "(#{holders.uniq.sort.join(', ')})"
end
status_routines = status_reads.map { |a| routine_at(ranges, a) }.compact.uniq
puts 'routines holding a memory-bus read of the status transposer: ' \
     "#{status_routines.size} (#{status_routines.sort.join(', ')}); " \
     'words outside any routine range: ' \
     "#{status_reads.count { |a| routine_at(ranges, a).nil? }}"
d_routines = transposer_d_sops.map { |a| routine_at(ranges, a) }
puts 'routines holding a literal SOP naming transposer D: ' \
     "#{d_routines.compact.uniq.size}, with TD in their names: " \
     "#{d_routines.compact.uniq.count { |name| name.include?('TD') }}; " \
     "such SOPs outside any routine range: #{d_routines.count(&:nil?)}"
b_routines = companion_d_sops.map { |a| routine_at(ranges, a) }
puts 'routines holding a literal SOP writing transposer B from the ' \
     "float bus: #{b_routines.compact.uniq.size} " \
     "(#{b_routines.compact.uniq.sort.join(', ')}); " \
     "such SOPs outside any routine range: #{b_routines.count(&:nil?)}"

# The path from a FIFO call to a routine: the words below the initial
# code location, and the walk from the dispatch routine and cycles, which
# ends at their calls through the dispatch register. Either part missing
# leaves the count incomplete, which the exit status reports.
dispatch_complete = true
initial = entries.find { |name, _, _| name == INITIAL_CODE }
if initial
  below = sprint_words.keys.count { |address| address < initial[1] }
  puts "SPRINT words below the symbol file's initial code location, the " \
       "dispatch routine and table: #{below}"
else
  puts "the symbol file has no #{INITIAL_CODE} entry, so the dispatch " \
       'routine and table are not counted'
  dispatch_complete = false
end
dispatch_starts = entries.select { |name, _, _| name.include?(DISPATCH_NAME) }
                         .map { |_, lo, _| lo }
reached, unknown = reachable(dispatch_starts, flows)
puts "walk from the first addresses of the #{dispatch_starts.size} entries " \
     "named #{DISPATCH_NAME}, the dispatch routine and cycles; next " \
     "addresses it cannot follow: #{edges_line(unknown)}"
if !dispatch_starts.empty? &&
   (UNKNOWN_EDGES.keys - [:dispatch]).all? { |edge| unknown[edge].zero? }
  holders = reached.select { |a| sprint_words[a] }
                   .map { |a| routine_at(ranges, a) || 'no routine' }
  puts "  words reached: #{reached.size}; SPRINT words among them: " \
       "#{holders.size}, in routines: " \
       "#{holders.empty? ? 'none' : holders.uniq.sort.join(', ')}"
else
  puts '  incomplete, so its other counts are not printed'
  dispatch_complete = false
end

# The walk from the called routines' first addresses.
firsts = entries.to_h { |name, lo, _| [name, lo] }
starts = called.uniq.filter_map { |name| firsts[name] }
missing = called.uniq.size - (called.uniq & known).size
reached, unknown = reachable(starts, flows)
puts "walk from the called routines' first addresses: #{starts.size} " \
     "starts; next addresses it cannot follow: #{edges_line(unknown)}"
unless missing.zero? && unknown.values.all?(&:zero?)
  puts "  incomplete, with #{missing} called routines not in the symbol " \
       'file, so its other counts are not printed'
  exit(1)
end
reached_sprint = reached.filter_map do |address|
  sprint_words[address] && [address, *sprint_words[address]]
end
reached_isops = reached_sprint.select { |_, op, _, _| op == ISOP }
reached_sops = reached_sprint.select do |_, op, literal, _|
  op == SOP && literal
end
isop_names = reached_isops.map { |a, *| routine_at(ranges, a) }.compact.uniq
own = {}
called.uniq.each do |name|
  range = ranges.find { |n, _, _| n == name }
  (range[1]..range[2]).each { |a| own[a] = true } if range
end
others = reached.reject { |a| own[a] }
other_names = others.map { |a| routine_at(ranges, a) || 'no routine' }.uniq
puts "  words reached: #{reached.size}; in the called routines' own " \
     "ranges: #{reached.size - others.size} of their #{own.size} words; " \
     "elsewhere: #{others.size}, in #{other_names.sort.join(', ')}"
puts "  ISOP words reached: #{reached_isops.size}, in routines: " \
     "#{isop_names.empty? ? 'none' : isop_names.sort.join(', ')}"
from_y = reached_sprint.reject { |_, _, literal, _| literal }
from_y_ops = names.map do |op, name|
  "#{name} #{from_y.count { |_, o, _, _| o == op }}"
end
from_y_names = from_y.select { |_, op, _, _| [SOP, RUG].include?(op) }
                     .map { |a, *| routine_at(ranges, a) }.compact.uniq
puts "  SPRINT words reached: #{reached_sprint.size}, taking INSTR from " \
     "the Y bus: #{from_y.size} (#{from_y_ops.join(', ')}); routines " \
     "holding the SOPs and SPRINT-RUGs among them: " \
     "#{from_y_names.sort.join(', ')}"
reached_stops = VERSIONS.map do |version|
  stopping = reached_sops.select do |*, instr|
    !decode_stops(sop_fields(instr), version).empty?
  end
  holders = stopping.map { |a, *| routine_at(ranges, a) || 'no routine' }
  "on version #{version} #{stopping.size}" +
    (holders.empty? ? '' : " (in #{holders.uniq.sort.join(', ')})")
end
puts "  literal SOPs reached: #{reached_sops.size}, meeting a decode-time " \
     "stop: #{reached_stops.join(', ')}"
exit(dispatch_complete ? 0 : 1)

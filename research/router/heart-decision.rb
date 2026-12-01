#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Check a reading of the router heart's decision logic against the 1991
# software's tables and test patterns.
#
# Usage:
#
#   heart-decision.rb [--mutant NAME] TESTER OBJECTS
#
# TESTER is the heart component tester's source,
# diagnostics/router/component/f6101/heart-tester.lisp of CMSS 6.1 tape 2.
# OBJECTS is the output of "lfasl.rb objects" for
# defs/beta/f6101/router-utils.sbin4 of the same tape, which prints the
# decision table as a Lisp list. Both are read as data: nothing in them is
# evaluated, and every list is checked for its shape before it is used.
# Write OBJECTS outside cm2's tree, since it carries text from the
# recovered file.
#
# The reading under test, for one column of the heart, rows taken from
# the top (row 0) down:
#
#   grant(0) = NOT bad-wire       full(0) = 1
#   valve(r) = grant(r) AND ((addr(r) AND msgp(r)) OR (desp(r) AND full(r)))
#   grant(r + 1) = grant(r) AND NOT valve(r)
#   full(r + 1)  = full(r) AND msgp(r) AND NOT valve(r)
#   merge(r)     = NOT full(r + 1)
#
# where addr is the row's address bit for the column's dimension, msgp its
# message-present bit and desp its desperation-routing enable. A dimension
# register holds, for row r, NOT valve in bit 2r and NOT merge in bit
# 2r + 1. A column decides from its S latches as addr and its H latches as
# msgp.
#
# The checks:
#
# - The decision table: its rows and their completions (each don't-care
#   input taken both ways), the input combinations for which neither of
#   its two forms gives every output, and the assignments of its five
#   input and three output columns under which every completion agrees
#   with the rule. The completions are checked under the assignment the
#   tester's named patterns fix.
# - The hold-merge, desperation and all-bad-wire patterns, with the store
#   slice as every column's S latches and the hold slice as its H latches.
# - The same patterns as the tester runs them, which checks how the
#   slices reach the latches. Per kind, in the tester's order: the hold
#   patterns, then the desperation patterns (its loop steps both kinds'
#   lists together, so it runs as many as the shorter list holds), then
#   all bad wires. Before each pattern RESET-HEART loads every dimension
#   register with 0x3FFF, no valve and no merge; 25 ROUTEs follow, cycle
#   62 but for the last, cycle 61, which decides every column; the ROUTEs
#   read the hold word and the store word in turn, hold first; a LOADA
#   follows each ROUTE, and no STORE runs until the twelve dimension
#   registers are read back. Under the reading a ROUTE feeds each row its
#   bit of the input latch RBI and loads the buffer latch RBP with the
#   word it reads, and a LOADA, like a STORE (BETA p. 8), copies RBP into
#   RBI. With no valve or merge the bits move through S(0), H(0), S(1),
#   ..., H(11), one latch per ROUTE.
#
# --mutant NAME runs the last check under one deliberately wrong variant,
# as a negative control; each must mismatch. The names are listed in
# MUTANTS. Under store-copy the first pattern, whose starting RBI the
# tester's set-up leaves unknown, is skipped.
#
# The output is counts, and for a mismatch its place and the two values;
# it quotes no text from either file.
#
# Exit status: 0 when every check passes, 1 when one fails, 2 when the
# input cannot be read or is malformed or the arguments are wrong.

require_relative "sexp"

DIMENSIONS = 12
PUMPS = 2 * DIMENSIONS + 1      # ROUTEs per pattern, the last deciding

# The shapes of the tester's lists (sexp.rb, parameter()).
HOLD_SHAPE = [nil, 3].freeze            # store, hold, expected
DESPERATE_SHAPE = [nil, 4].freeze       # desp, store, hold, expected

# The decision table's bounds: a row has five inputs and three outputs,
# so it has at most 32 completions.
MAX_FORMS = 2
MAX_ROWS = 64                   # rows in one form
INPUT_ATOMS = [0, 1, ":X"].freeze
OUTPUT_ATOMS = [0, 1, ":-"].freeze

MUTANTS = {
  "store-copy" => "only a STORE copies RBP into RBI; a LOADA leaves RBI",
  "input-direct" => "a row takes the buffer bit its own ROUTE reads"
}.freeze

# The decision table: the first list on the line that names it, checked
# before anything expands it.
def decision_table(objects)
  line = objects.each_line.find { |l| l.include?("*VALVE-MERGER-DECISION-TABLE*") }
  raise ArgumentError, "no decision table in the objects listing" unless line

  start = line.index("(")
  raise ArgumentError, "the decision table's line holds no list" unless start

  table = Reader.new(line, start).read
  unless table_shape?(table)
    raise ArgumentError, "the decision table is not 1 to #{MAX_FORMS} forms of 1 to " \
                         "#{MAX_ROWS} rows of five inputs and three outputs"
  end
  table
end

def table_shape?(table)
  table.is_a?(Array) && table.size.between?(1, MAX_FORMS) &&
    table.all? do |form|
      form.is_a?(Array) && form.size.between?(1, MAX_ROWS) &&
        form.all? do |row|
          row.is_a?(Array) && row.size == 2 &&
            atoms?(row[0], 5, INPUT_ATOMS) && atoms?(row[1], 3, OUTPUT_ATOMS)
        end
    end
end

def atoms?(list, count, allowed)
  list.is_a?(Array) && list.size == count && list.all? { |a| allowed.include?(a) }
end

# The reading for one cell: inputs desp, grant, full, addr, msgp; outputs
# the grant and full signals passed down and the valve.
def cell(desp, grant, full, addr, msgp)
  valve = grant & ((addr & msgp) | (desp & full))
  [grant & (1 - valve), full & msgp & (1 - valve), valve]
end

# The register value a column decides for rows 0..rows-1.
def column(rows, addr, msgp, desp, bad_wire)
  grant = 1 - bad_wire
  full = 1
  value = 0
  rows.times do |r|
    grant, full, valve = cell(desp[r], grant, full, addr[r], msgp[r])
    merge = 1 - full
    value |= (1 - valve) << (2 * r)
    value |= (1 - merge) << (2 * r + 1)
  end
  value
end

def bits(slice, rows)
  Array.new(rows) { |r| (slice >> r) & 1 }
end

# Every completion of a row whose inputs may hold :X; decision_table()
# has checked that a row has five inputs.
def completions(inputs)
  return [[]] if inputs.empty?

  rest = completions(inputs.drop(1))
  heads = inputs.first == ":X" ? [0, 1] : [inputs.first]
  heads.flat_map { |h| rest.map { |r| [h] + r } }
end

Result = Struct.new(:name, :checked, :failures)

# Whether every completion agrees with the rule when input column
# inputs[k] feeds the rule's k-th input and output column outputs[k] is
# its k-th output.
def fits?(table, inputs, outputs)
  table.all? do |form|
    form.all? do |row_in, row_out|
      completions(row_in).all? do |values|
        got = cell(*inputs.map { |c| values[c] })
        outputs.each_with_index.all? { |c, k| row_out[c] == ":-" || row_out[c] == got[k] }
      end
    end
  end
end

def table_summary(table)
  rows = table.map(&:size)
  given = Hash.new { |h, k| h[k] = [false] * 3 }
  count = 0
  table.each do |form|
    form.each do |inputs, outputs|
      completions(inputs).each do |values|
        count += 1
        outputs.each_with_index { |o, k| given[values][k] ||= o != ":-" }
      end
    end
  end
  open = given.count { |_, g| !g.all? }
  assignments = [0, 1, 2, 3, 4].permutation.to_a.product([0, 1, 2].permutation.to_a)
  fit = assignments.select { |i, o| fits?(table, i, o) }
  puts "decision table: #{rows.sum} rows (forms of #{rows.join(' and ')}), " \
       "#{count} completions, #{given.size} of 32 input combinations covered, " \
       "#{open} of them with an output neither form gives"
  puts "column assignments that fit: #{fit.size}"
  fit.each { |i, o| puts "  inputs #{i.join(' ')}, outputs #{o.join(' ')}" }
end

def check_table(table)
  result = Result.new("decision table rows", 0, [])
  table.each_with_index do |form, f|
    form.each_with_index do |(inputs, outputs), i|
      completions(inputs).each do |values|
        got = cell(*values)
        result.checked += 1
        outputs.each_with_index do |want, o|
          next if want == ":-"

          result.failures << "form #{f} row #{i} #{values}: output #{o} " \
                             "#{got[o]}, table #{want}" if got[o] != want
        end
      end
    end
  end
  result
end

def check_hold(patterns, rows, name)
  result = Result.new(name, 0, [])
  patterns.each_with_index do |(store, hold, expected), i|
    got = column(rows, bits(store, rows), bits(hold, rows), [0] * rows, 0)
    result.checked += 1
    result.failures << "pattern #{i}: #{got}, tester #{expected}" if got != expected
  end
  result
end

def check_desperate(patterns, rows, name)
  result = Result.new(name, 0, [])
  patterns.each_with_index do |(desp, store, hold, expected), i|
    got = column(rows, bits(store, rows), bits(hold, rows), bits(desp, rows), 0)
    result.checked += 1
    result.failures << "pattern #{i}: #{got}, tester #{expected}" if got != expected
  end
  result
end

# The tester's last case: all bad wires, every row desperate, store and
# hold slices of all ones, and every register bit expected set.
def check_all_bad(rows)
  result = Result.new("all bad wires, #{rows} rows", 1, [])
  ones = [1] * rows
  got = column(rows, ones, ones, ones, 1)
  expected = (1 << (2 * rows)) - 1
  result.failures << "#{got}, tester #{expected}" if got != expected
  result
end

# One pattern's 25 ROUTEs and LOADAs. rbi is the input latch as the
# pattern starts, nil when unknown. Returns the slices in S(0), H(0), ...,
# H(11) after the last ROUTE, nil where unknown, and the RBI the reads of
# the registers leave: their STOREs copy RBP, the word the last ROUTE read.
def pump(store, hold, rbi, mutant)
  chain = Array.new(2 * DIMENSIONS, 0)
  rbp = nil
  PUMPS.times do |i|
    word = i.even? ? hold : store
    chain = [mutant == "input-direct" ? word : rbi] + chain[0...-1]
    rbp = word
    rbi = rbp unless mutant == "store-copy"
  end
  [chain, rbp]
end

# The patterns of one kind in the tester's order: store, hold, desp,
# bad wire and the expected register value.
def tester_sequence(tester, kind, rows, other_desperate)
  name = kind.capitalize
  hold = parameter(tester, "*Heart-#{name}-Hold-Test-Patterns*", HOLD_SHAPE)
  desperate = parameter(tester, "*Heart-#{name}-Hold-Desperate-Patterns*", DESPERATE_SHAPE)
  runs = [desperate.size, parameter(tester, other_desperate, DESPERATE_SHAPE).size].min
  ones = (1 << rows) - 1
  hold.map { |s, h, e| [s, h, 0, 0, e] } +
    desperate.first(runs).map { |d, s, h, e| [s, h, d, 0, e] } +
    [[255, 255, ones, 1, (1 << (2 * rows)) - 1]]
end

def check_as_run(tester, kind, rows, other_desperate, mutant)
  result = Result.new("patterns as the tester runs them, #{rows} rows", 0, [])
  rbi = nil
  tester_sequence(tester, kind, rows, other_desperate).each_with_index do |(store, hold, desp, bad, expected), p|
    chain, rbi = pump(store, hold, rbi, mutant)
    DIMENSIONS.times do |d|
      s = chain[2 * d]
      h = chain[2 * d + 1]
      next if s.nil? || h.nil?

      got = column(rows, bits(s, rows), bits(h, rows), bits(desp, rows), bad)
      result.checked += 1
      result.failures << "pattern #{p} dimension #{d}: #{got}, tester #{expected}" if got != expected
    end
  end
  result
end

def main(argv)
  mutant = nil
  if argv.size == 4 && argv[0] == "--mutant" && MUTANTS.key?(argv[1])
    mutant = argv[1]
    argv = argv.drop(2)
  end
  if argv.size != 2
    warn "usage: heart-decision.rb [--mutant NAME] TESTER OBJECTS"
    warn "mutants: #{MUTANTS.keys.join(', ')}"
    return 2
  end
  puts "mutant #{mutant}: #{MUTANTS[mutant]}" if mutant
  tester = read_text(argv[0])
  table = decision_table(read_text(argv[1]))
  table_summary(table)
  results = [
    check_table(table),
    check_hold(parameter(tester, "*Heart-Boxer-Hold-Test-Patterns*", HOLD_SHAPE), 7,
               "hold patterns, 7 rows"),
    check_hold(parameter(tester, "*Heart-Eunuch-Hold-Test-Patterns*", HOLD_SHAPE), 5,
               "hold patterns, 5 rows"),
    check_desperate(parameter(tester, "*Heart-Boxer-Hold-Desperate-Patterns*",
                              DESPERATE_SHAPE), 7, "desperation patterns, 7 rows"),
    check_desperate(parameter(tester, "*Heart-Eunuch-Hold-Desperate-Patterns*",
                              DESPERATE_SHAPE), 5, "desperation patterns, 5 rows"),
    check_all_bad(7),
    check_all_bad(5),
    check_as_run(tester, "boxer", 7, "*Heart-Eunuch-Hold-Desperate-Patterns*", mutant),
    check_as_run(tester, "eunuch", 5, "*Heart-Boxer-Hold-Desperate-Patterns*", mutant)
  ]
  results.each do |r|
    puts "#{r.name}: #{r.checked} checked, #{r.failures.size} mismatched"
    r.failures.first(mutant ? 3 : r.failures.size).each { |f| puts "  #{f}" }
  end
  results.all? { |r| r.failures.empty? } ? 0 : 1
rescue ArgumentError, SystemCallError => e
  warn "heart-decision.rb: #{e.message}"
  2
end

exit main(ARGV)

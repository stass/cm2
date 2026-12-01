#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Check a reading of the router heart's data path against the outputs TMC
# recorded for its heart switch test. The tester keeps them as its
# expected results and calls them observed; it gathers them by running the
# test on a chip or on TMC's gate-level simulator.
#
# Usage:
#
#   heart-switch.rb [--mutant NAME] TESTER
#
# TESTER is the heart component tester's source,
# diagnostics/router/component/f6101/heart-tester.lisp of CMSS 6.1 tape 2,
# read as data: nothing in it is evaluated, and every list is checked for
# its shape before it is used (sexp.rb). The script takes from it the
# twelve valve and merge settings of the forward switch test, the buffer
# and cube-in words the test feeds the heart, and the heart-out and
# cube-out values the tester lists as observed, for the five- and
# seven-row chips. The output is counts, and for a mismatch its place and
# the two values; it quotes no text from the file.
#
# The test, as the tester runs it, pattern after pattern on one machine:
# the twelve dimension registers are loaded with 0x3FFF (no valve, no
# merge); the heart is flushed by 27 ROUTEs of cycle 62, each reading a
# zero buffer word and each followed by a LOADA; the dimension registers
# are loaded with the pattern's setting; and then 32 times: on even steps
# the cube-in latches are loaded with the next cube-in word; one ROUTE
# runs with cycle 2t mod 38 on the next buffer word; one LOADA follows;
# the heart-out register is read; a logical AND, whose STORE is the first
# after the ROUTE, masks it; the cube-out register is read. The flush and
# the steps start from the state the previous pattern left; the first
# pattern starts from zero latches, since the tester's set-up leaves its
# state unknown.
#
# The reading under test. Each heart column d has, per row, an S and an H
# latch. A column's mode comes from the cycle field of the router's last
# ROUTE, c: HOLD when 2d + 2 <= c <= 2d + 12, RELEASE when c = 2d + 13,
# SHIFT otherwise. From the current latches, the column's output per row
# is S under HOLD and H otherwise; a valved row's output goes to wire d,
# complemented under RELEASE, and is withheld from the row; the bit a row
# passes to the next column is its own output, or under merge the next
# row's, the bottom row taking cube-in bit d. A ROUTE loads every S from
# the bit passed to it (column 0 from the row's bit of the input latch
# RBI), loads H from S except under HOLD, records its own cycle field as
# the router's last, and loads the buffer latch RBP with the word it
# reads. A LOADA copies RBP into RBI, as a STORE does (BETA p. 8). The
# bits passed on by column 11 in a ROUTE are that ROUTE's exit bits, which
# LOADA latches into heart-out. The cube-out register shows the wire
# outputs computed from the current latches. A dimension register holds
# NOT valve in bit 2r and NOT merge in bit 2r + 1.
#
# --mutant NAME runs one deliberately wrong variant instead, as a negative
# control; each must mismatch. The names are listed in MUTANTS.
#
# Exit status: 0 when every value matches, 1 when one does not, 2 when the
# input cannot be read or is malformed or the arguments are wrong.

require_relative "sexp"

DIMENSIONS = 12
STEPS = 32
CYCLE_MODULUS = 38
FLUSH_CYCLE = 62                # the cycle field of the flushing ROUTEs
FLUSH_ROUTES = 2 * DIMENSIONS + 3
FLUSH_DIMENSION = 0x3FFF        # no valve and no merge in any row

MUTANTS = {
  "mode-now" => "modes from the current ROUTE's cycle (window 2d + 3 .. 2d + 13)",
  "window-short" => "HOLD only while c <= 2d + 10",
  "window-long" => "HOLD while c <= 2d + 14",
  "wire-late" => "cube-out shows the wire bits of the last ROUTE",
  "heart-now" => "heart-out shows the bits column 11 passes on from the current latches",
  "merge-next-wire" => "the bottom row merges cube-in bit d + 1",
  "fields-swapped" => "NOT merge in bit 2r and NOT valve in bit 2r + 1",
  "input-direct" => "a row takes the buffer bit its own ROUTE reads",
  "store-copy" => "only a STORE copies RBP into RBI; a LOADA leaves RBI"
}.freeze

# One chip's heart: S and H latches per column, each a list of row bits.
class Heart
  attr_reader :exit_bits

  def initialize(rows, mutant)
    @rows = rows
    @mutant = mutant
    @s = Array.new(DIMENSIONS) { Array.new(rows, 0) }
    @h = Array.new(DIMENSIONS) { Array.new(rows, 0) }
    @last_cycle = FLUSH_CYCLE
    @exit_bits = Array.new(rows, 0)
    @last_wires = 0
    self.dimensions = [FLUSH_DIMENSION] * DIMENSIONS
  end

  # Loads the twelve dimension registers, as RESET-HEART does.
  def dimensions=(settings)
    mask = (1 << (2 * @rows)) - 1
    @valve, @merge = decode(settings.map { |v| v & mask })
  end

  # One ROUTE of the given cycle: input holds the row bits entering column
  # 0; cube_in the cube-in latches.
  def route(cycle, input, cube_in)
    modes = column_modes(@mutant == "mode-now" ? cycle : @last_cycle)
    passed = Array.new(DIMENSIONS) { |d| pass_on(d, modes[d], cube_in) }
    @last_wires = wires(modes)
    DIMENSIONS.times do |d|
      @h[d] = @s[d] unless modes[d] == :hold
      @s[d] = d.zero? ? input : passed[d - 1]
    end
    @exit_bits = passed[DIMENSIONS - 1]
    @last_cycle = cycle
  end

  # The cube-out register: the wire outputs from the current latches.
  def cube_out(next_cycle)
    return @last_wires if @mutant == "wire-late"

    wires(column_modes(@mutant == "mode-now" ? next_cycle : @last_cycle))
  end

  # What heart-out would latch now under the heart-now mutant.
  def peek_exit(next_cycle, cube_in)
    modes = column_modes(@mutant == "mode-now" ? next_cycle : @last_cycle)
    pass_on(DIMENSIONS - 1, modes[DIMENSIONS - 1], cube_in)
  end

  private

  def decode(settings)
    swapped = @mutant == "fields-swapped"
    valve = settings.map { |v| Array.new(@rows) { |r| (v >> (2 * r + (swapped ? 1 : 0))) & 1 == 0 } }
    merge = settings.map { |v| Array.new(@rows) { |r| (v >> (2 * r + (swapped ? 0 : 1))) & 1 == 0 } }
    [valve, merge]
  end

  def column_modes(c)
    lo = @mutant == "mode-now" ? 3 : 2
    hi = { "mode-now" => 13, "window-short" => 10, "window-long" => 14 }.fetch(@mutant, 12)
    release = @mutant == "mode-now" ? 14 : 13
    Array.new(DIMENSIONS) do |d|
      if c.between?(2 * d + lo, 2 * d + hi) then :hold
      elsif c == 2 * d + release then :release
      else :shift
      end
    end
  end

  def output(d, mode)
    mode == :hold ? @s[d] : @h[d]
  end

  def wires(modes)
    DIMENSIONS.times.sum do |d|
      out = output(d, modes[d])
      bit = @rows.times.reduce(0) do |acc, r|
        @valve[d][r] ? acc | (out[r] ^ (modes[d] == :release ? 1 : 0)) : acc
      end
      bit << d
    end
  end

  def pass_on(d, mode, cube_in)
    out = output(d, mode)
    gated = Array.new(@rows) { |r| @valve[d][r] ? 0 : out[r] }
    wire_bit = d + (@mutant == "merge-next-wire" ? 1 : 0)
    Array.new(@rows) do |r|
      next gated[r] unless @merge[d][r]

      r + 1 < @rows ? gated[r + 1] : (cube_in >> wire_bit) & 1
    end
  end
end

def bits(value, rows)
  Array.new(rows) { |r| (value >> r) & 1 }
end

def number(row_bits)
  row_bits.each_with_index.sum { |b, r| b << r }
end

# The buffer latches and the instructions that load them: a ROUTE takes
# its row inputs from RBI (or, under input-direct, from the word it reads)
# and loads RBP with the word; a LOADA and a STORE copy RBP into RBI.
class Buffers
  def initialize(heart, rows, mutant)
    @heart = heart
    @rows = rows
    @mutant = mutant
    @rbp = 0
    @rbi = 0
  end

  def route(cycle, word, cube_in)
    input = @mutant == "input-direct" ? word : @rbi
    @heart.route(cycle, bits(input, @rows), cube_in)
    @rbp = word
  end

  def loada
    @rbi = @rbp unless @mutant == "store-copy"
  end

  def store
    @rbi = @rbp
  end
end

# Runs the test's patterns in order on one machine; returns, per pattern,
# the heart-out and cube-out values of each step.
def run(rows, patterns, buffer_in, cube_in_words, mutant)
  heart = Heart.new(rows, mutant)
  buffers = Buffers.new(heart, rows, mutant)
  cube_in = 0
  patterns.map do |setting|
    heart.dimensions = [FLUSH_DIMENSION] * DIMENSIONS
    FLUSH_ROUTES.times do
      buffers.route(FLUSH_CYCLE, 0, cube_in)
      buffers.loada
    end
    heart.dimensions = setting
    STEPS.times.map do |t|
      cube_in = cube_in_words[(t / 2) % cube_in_words.size] if t.even?
      word = buffer_in[t % buffer_in.size] & 0xff  # odd 0 reads pins 0-7
      buffers.route((2 * t) % CYCLE_MODULUS, word, cube_in)
      buffers.loada
      next_cycle = (2 * (t + 1)) % CYCLE_MODULUS
      exit_bits = mutant == "heart-now" ? heart.peek_exit(next_cycle, cube_in) : heart.exit_bits
      buffers.store                              # the masking AND's STORE
      [number(exit_bits), heart.cube_out(next_cycle)]
    end
  end
end

def check(text, rows, kind, mutant)
  patterns = parameter(text, "*heart-switch-test-patterns*", [nil, DIMENSIONS])
  buffer_in = parameter(text, "*heart-switch-buffer-in*", [nil])
  cube_in = parameter(text, "*heart-switch-cube-in*", [nil])
  expected = [patterns.size, STEPS]
  heart_lists = parameter(text, "*heart-#{kind}-switch-expected-heart-out*", expected)
  cube_lists = parameter(text, "*heart-#{kind}-switch-expected-cube-out*", expected)
  checked = 0
  failures = []
  run(rows, patterns, buffer_in, cube_in, mutant).each_with_index do |values, p|
    values.each_with_index do |(heart, cube), t|
      checked += 2
      want_heart = heart_lists[p][t]
      want_cube = cube_lists[p][t]
      failures << "pattern #{p} step #{t}: heart-out #{heart}, tester #{want_heart}" if heart != want_heart
      failures << "pattern #{p} step #{t}: cube-out #{cube}, tester #{want_cube}" if cube != want_cube
    end
  end
  puts "switch test, #{rows} rows: #{checked} values checked, #{failures.size} mismatched"
  failures.first(mutant ? 3 : failures.size).each { |f| puts "  #{f}" }
  failures.empty?
end

def main(argv)
  mutant = nil
  if argv.size == 3 && argv[0] == "--mutant" && MUTANTS.key?(argv[1])
    mutant = argv[1]
    argv = argv.drop(2)
  end
  if argv.size != 1
    warn "usage: heart-switch.rb [--mutant NAME] TESTER"
    warn "mutants: #{MUTANTS.keys.join(', ')}"
    return 2
  end
  puts "mutant #{mutant}: #{MUTANTS[mutant]}" if mutant
  text = read_text(argv[0])
  results = [check(text, 7, "boxer", mutant), check(text, 5, "eunuch", mutant)]
  results.all? ? 0 : 1
rescue ArgumentError, SystemCallError => e
  warn "heart-switch.rb: #{e.message}"
  2
end

exit main(ARGV)

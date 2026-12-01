#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Check a reading of the router heart's backward data path against the
# outputs TMC recorded for its backward heart switch test. The tester
# keeps them as its expected results and calls them observed; it gathers
# them by running the test on a chip or on TMC's gate-level simulator.
#
# Usage:
#
#   heart-backward.rb [--mutant NAME] TESTER
#
# TESTER is the heart component tester's source,
# diagnostics/router/component/f6101/heart-tester.lisp of CMSS 6.1 tape 2,
# read as data: nothing in it is evaluated, and every list is checked for
# its shape before it is used (sexp.rb). The script takes from it the
# twelve valve and merge settings of the switch tests, the processor and
# cube-in words the backward test feeds the heart, and the heart-out,
# cube-out and delivered values the tester lists as observed, for the
# five- and seven-row chips. The output is counts, and for a mismatch its
# place and the two values; it quotes no text from the file.
#
# The test, as the tester runs it: the router runs backward with every
# buffer row empty, every processor requesting, every combining row
# delivering and cell address r in combining row r. For each setting the
# heart is flushed by 15 ROUTEs with R 0 and no valve or merge, the
# twelve dimension registers are loaded with the setting, and then 22
# times: the cube-in latches are loaded with the next cube-in word; LOADB
# loads R with the next processor word; LOADA with BSEL loads B from the
# route bus and STORE writes B to memory (the delivered value); one ROUTE
# runs with cycle 62, so no column holds or decides; the heart-out and
# cube-out registers are read.
#
# The reading under test. Backward, the stream crosses the heart from
# column 11 to column 0 through one latch per cell, S(d, r). An entry
# latch E takes, in each ROUTE, R of the processor named by each
# combining row's cell address (0 in the other rows). In a ROUTE every
# column computes, from the current latches, what enters S(d): the stream
# y leaving column d + 1 (E for column 11) passes column d's switch
# backward: a valved row takes its H latch, which holds the bit that
# arrived on wire d at the previous ROUTE; a row below a merged row takes
# that row's bit; a merged row with no merged row above it and no valve
# takes 0; every other row keeps its bit. Then every S loads; every H
# loads cube-in bit d in a valved row and 0 in the others; and E loads.
# Wire d carries the bottom row of what would enter S(d + 1) at the next
# ROUTE (for wire 11, of what would enter E). The route bus gives
# processor p the bit of row p in S(0). Heart-out latches, at LOADA, the
# E of the last ROUTE's start, except that when column 11 merges its
# bottom row the bottom row shows that ROUTE's cube-in bit 11.
#
# --mutant NAME runs one deliberately wrong variant instead, as a negative
# control; each must mismatch. The names are listed in MUTANTS.
#
# Exit status: 0 when every value matches, 1 when one does not, 2 when the
# input cannot be read or is malformed or the arguments are wrong.

require_relative "sexp"

DIMENSIONS = 12
STEPS = 22
FLUSH_ROUTES = 15               # the zero ROUTEs before each setting

MUTANTS = {
  "wire-latched" => "wire d carries the bottom row of S(d + 1) itself",
  "wire-gated" => "wire d is silent unless column d merges its bottom row",
  "wire-in-direct" => "a valved row takes the current cube-in bit",
  "wire-in-column" => "one latch per column holds cube-in bit d, loaded in every ROUTE",
  "heart-out-plain" => "heart-out shows E alone, without the bottom-row rule",
  "no-entry-latch" => "column 11 takes the processor bits directly",
  "bus-late" => "the route bus reads one more latch after S(0)"
}.freeze

# One chip's heart running backward.
class BackwardHeart
  attr_reader :heart

  def initialize(rows, combining, mutant)
    @rows = rows
    @combining = combining
    @mutant = mutant
    load_settings(Array.new(DIMENSIONS, (1 << (2 * rows)) - 1))
    @s = Array.new(DIMENSIONS) { Array.new(rows, 0) }
    @h = Array.new(DIMENSIONS) { Array.new(rows, 0) }
    @column_latch = Array.new(DIMENSIONS, 0)   # the wire-in-column mutant's
    @e = Array.new(rows, 0)
    @exit_latch = Array.new(rows, 0)
    @heart = Array.new(rows, 0)
  end

  # Loads the twelve dimension registers: NOT valve in bit 2r, NOT merge
  # in bit 2r + 1.
  def load_settings(settings)
    @valve = settings.map { |v| Array.new(@rows) { |r| (v >> (2 * r)) & 1 == 0 } }
    @merge = settings.map { |v| Array.new(@rows) { |r| (v >> (2 * r + 1)) & 1 == 0 } }
  end

  # The route bus: processor p takes row p (every row granted in order).
  def bus(processors)
    (@mutant == "bus-late" ? @exit_latch : @s[0]).first(processors)
  end

  # One ROUTE; r_word is R of every processor, cube_in the cube-in word.
  def route(r_word, cube_in)
    entry = entry_bits(r_word)
    stream = @mutant == "no-entry-latch" ? entry : @e
    enter = Array.new(DIMENSIONS) do |d|
      switch_back(d, d == DIMENSIONS - 1 ? stream : @s[d + 1], cube_in)
    end
    @heart = heart_bits(stream, cube_in)
    @exit_latch = @s[0]
    DIMENSIONS.times { |d| @s[d] = enter[d] }
    @h = Array.new(DIMENSIONS) do |d|
      Array.new(@rows) { |r| @valve[d][r] ? (cube_in >> d) & 1 : 0 }
    end
    @column_latch = Array.new(DIMENSIONS) { |d| (cube_in >> d) & 1 }
    @e = entry
  end

  # The cube-out register: bit d is what wire d carries now.
  def cube_out(r_word, cube_in)
    DIMENSIONS.times.sum do |d|
      next 0 if @mutant == "wire-gated" && !@merge[d][@rows - 1]

      wire_row = if d == DIMENSIONS - 1
                   entry_bits(r_word)
                 elsif @mutant == "wire-latched"
                   @s[d + 1]
                 else
                   switch_back(d + 1, d + 1 == DIMENSIONS - 1 ? @e : @s[d + 2], cube_in)
                 end
      wire_row[@rows - 1] << d
    end
  end

  private

  def entry_bits(r_word)
    Array.new(@rows) { |r| r < @combining ? (r_word >> r) & 1 : 0 }
  end

  def heart_bits(stream, cube_in)
    bits = stream.dup
    if @mutant != "heart-out-plain" && @merge[DIMENSIONS - 1][@rows - 1]
      bits[@rows - 1] = (cube_in >> (DIMENSIONS - 1)) & 1
    end
    bits
  end

  # The bit a valved row of column d takes: what arrived on wire d.
  def wire_in(d, r, cube_in)
    case @mutant
    when "wire-in-direct" then (cube_in >> d) & 1
    when "wire-in-column" then @column_latch[d]
    else @h[d][r]
    end
  end

  def switch_back(d, y, cube_in)
    Array.new(@rows) do |r|
      if @valve[d][r] then wire_in(d, r, cube_in)
      elsif r >= 1 && @merge[d][r - 1] then y[r - 1]
      elsif @merge[d][r] then 0
      else y[r]
      end
    end
  end
end

def number(row_bits)
  row_bits.each_with_index.sum { |b, r| b << r }
end

# Runs one setting after the tester's flush, which runs under the cube-in
# word flush_cube; returns the heart-out, cube-out and delivered values.
def run(rows, combining, setting, processor_in, cube_in_words, flush_cube, mutant)
  heart = BackwardHeart.new(rows, combining, mutant)
  FLUSH_ROUTES.times { heart.route(0, flush_cube) }
  heart.load_settings(setting.map { |v| v & ((1 << (2 * rows)) - 1) })
  STEPS.times.map do |t|
    cube_in = cube_in_words[t % cube_in_words.size]
    r_word = processor_in[t % processor_in.size]
    delivered = number(heart.bus(combining))   # LOADA with BSEL
    heart_out = number(heart.heart)            # the LOADA latches heart-out
    heart.route(r_word, cube_in)
    [heart_out, heart.cube_out(r_word, cube_in), delivered]
  end
end

def check(text, rows, combining, kind, mutant)
  patterns = parameter(text, "*heart-switch-test-patterns*", [nil, DIMENSIONS])
  processor_in = parameter(text, "*heart-switch-backward-in*", [nil])
  cube_in = parameter(text, "*heart-switch-cube-in*", [nil])
  lists = %w[heart-out cube-out out].map do |what|
    parameter(text, "*heart-#{kind}-switch-backward-expected-#{what}*",
              [patterns.size, STEPS])
  end
  names = %w[heart-out cube-out delivered]
  checked = 0
  failures = []
  patterns.each_with_index do |setting, p|
    # The cube-in word the previous setting loaded last; before the first
    # setting, unknown, and the result does not depend on it.
    flush_cube = p.zero? ? 0 : cube_in[(STEPS - 1) % cube_in.size]
    run(rows, combining, setting, processor_in, cube_in, flush_cube, mutant).each_with_index do |values, t|
      values.each_with_index do |got, i|
        checked += 1
        want = lists[i][p][t]
        failures << "pattern #{p} step #{t}: #{names[i]} #{got}, tester #{want}" if got != want
      end
    end
  end
  puts "backward switch test, #{rows} rows: #{checked} values checked, #{failures.size} mismatched"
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
    warn "usage: heart-backward.rb [--mutant NAME] TESTER"
    warn "mutants: #{MUTANTS.keys.join(', ')}"
    return 2
  end
  puts "mutant #{mutant}: #{MUTANTS[mutant]}" if mutant
  text = read_text(argv[0])
  results = [check(text, 7, 6, "boxer", mutant), check(text, 5, 4, "eunuch", mutant)]
  results.all? ? 0 : 1
rescue ArgumentError, SystemCallError => e
  warn "heart-backward.rb: #{e.message}"
  2
end

exit main(ARGV)

#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of the cost model's fuzz target,
# tests/fuzz/corpus/timing/, in the input format of
# tests/fuzz/fuzz_timing_input.h:
#
#   one-section    slots, a period, halted time, a reset and conversions
#                  on a machine of one section
#   four-sections  shared slots and a period over a subset of four
#                  sections
#   restores       saved states at the edges of restore's checks, flag
#                  bytes other than 0 and 1 among them, each accepted one
#                  followed by a period advance
#
# tests/test_timing_seeds.c decodes these files with the target's decoder
# and pins their masks and records, so a change to the format or to this
# script that changes what a seed means fails the suite.
#
#     ruby tests/fuzz/make-timing-corpus.rb [output-directory]
#
# The output directory defaults to tests/fuzz/corpus.

require "fileutils"

# Indices into the decoder's defined CLK-CNTL codes 0 4 5 7 8 10 12 13 14 15.
CODE_INDEX = { 0 => 0, 4 => 1, 5 => 2, 7 => 3, 8 => 4, 10 => 5, 12 => 6,
               13 => 7, 14 => 8, 15 => 9 }.freeze
REF = 1
SYNC = 2
NEW_PAGE = 4
MAX_TICK_7MHZ = 258_254_417_031_933_723
LONGEST_SLOT = 25

# One seed: a section-count byte, then commands.
class Seed
  attr_reader :bytes

  def initialize(sections)
    @bytes = [{ 1 => 0, 2 => 1, 4 => 2 }.fetch(sections)].pack("C")
  end

  # A record as [CLK-CNTL code, flags].
  def self.record(code, flags = 0)
    [CODE_INDEX.fetch(code), flags].pack("CC")
  end

  def restore(saved)
    @bytes << [0].pack("C") << saved
    self
  end

  def slot(mask, records)
    @bytes << [1, mask].pack("CC") << records.map { |r| Seed.record(*r) }.join
    self
  end

  # rows: one list of per-section records for each word of the period
  def period(mask, rows, count:, limit: 0)
    @bytes << [2, rows.size - 1, mask].pack("CCC")
    rows.each { |row| @bytes << row.map { |r| Seed.record(*r) }.join }
    @bytes << [count, limit].pack("vV")
    self
  end

  def idle(ticks)
    @bytes << [3, ticks].pack("CV")
    self
  end

  def reset(mask)
    @bytes << [4, mask].pack("CC")
    self
  end

  def conversion(value, clock_hz)
    @bytes << [5, value, clock_hz].pack("CQ<V")
    self
  end
end

# The saved form of src/core/timing_impl.h: next start, four records of
# code and three flag bytes, sections and the waiting flag; a record left
# out, or empty, is the reset word's.
def saved(start, sections, pending, records = [])
  form = [start].pack("Q<")
  4.times do |s|
    record = ((records[s] || []) + [0, 0, 0, 0]).first(4)
    form << record.pack("CCCC")
  end
  form << [sections, pending].pack("CC")
end

def one_section
  Seed.new(1).
    slot(1, [[0]]).
    slot(1, [[5, SYNC]]).
    period(1, [[[7, REF]], [[0, NEW_PAGE]]], count: 500).
    idle(300).
    slot(1, [[14, REF | SYNC]]).
    reset(1).
    period(1, [[[4]]], count: 4095, limit: 1000).
    conversion(7, 7_000_000).
    conversion(0xffff_ffff_ffff_ffff, 7_000_000).
    bytes
end

def four_sections
  Seed.new(4).
    slot(0xf, [[0], [4], [5, SYNC], [14, NEW_PAGE]]).
    period(0x5, [[[5, REF], [0], [7], [0]],
                 [[8], [0], [10, SYNC], [0]],
                 [[12, NEW_PAGE], [0], [13], [0]]], count: 3000).
    reset(0xa).
    slot(0x3, [[15], [0], [0], [0]]).
    idle(1_000_000).
    bytes
end

def restores
  Seed.new(2).
    restore(saved(1000, 2, 1, [[14, 1, 1, 1]])).
    restore(saved(1000, 2, 0, [[1, 0, 0, 0]])).            # undefined code
    restore(saved(1000, 2, 2)).                            # flag byte 2
    restore(saved(1000, 2, 0, [[0, 0, 0, 2]])).            # new_page byte 2
    restore(saved(1000, 2, 0, [[], [], [0, 1, 0, 0]])).    # beyond sections
    restore(saved(223, 2, 1)).                             # before a request
    restore(saved(224, 2, 1)).
    restore(saved(1000, 4, 0)).                            # other sections
    restore(saved(1000, 4, 0, [[], [], [4, 0, 0, 0], [14, 0, 1, 0]])).  # and records
    restore(saved(MAX_TICK_7MHZ + LONGEST_SLOT + 1, 2, 0)).  # past the bound
    restore(saved(MAX_TICK_7MHZ + LONGEST_SLOT, 2, 1)).      # at the bound
    period(1, [[[0, REF], [0]]], count: 4095).
    restore(saved(MAX_TICK_7MHZ - 9, 2, 1)).
    period(1, [[[0, REF], [0]]], count: 4095).             # to the max tick
    restore(saved(MAX_TICK_7MHZ - 5000, 2, 0)).
    period(1, [[[0], [0]]], count: 4095).                  # allowing refresh
    conversion((1 << 63) - 1, 7_000_000).
    bytes
end

out = ARGV[0] || File.expand_path("corpus", __dir__)
FileUtils.mkdir_p(File.join(out, "timing"))
{ "one-section" => one_section, "four-sections" => four_sections,
  "restores" => restores }.each do |name, bytes|
  File.binwrite(File.join(out, "timing", name), bytes)
end

#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_snapshot.c into snapshot/
# under the corpus directory.
#
# A seed is a header byte and 8-byte edits of one of the target's own
# seed snapshots, in the layout fuzz_snapshot.c's header comment gives:
# each unedited seed, a route mismatch, and one edit of each region a
# restore checks: the header's magic, route byte and layout digest, a
# section id and a block length, a cut, an insertion, a field of every
# root's payload, the identity's configuration text and cost model among
# them, a byte addressed in the whole seed, a block length between two
# of the array's data blocks, the run header and the value that the
# target's seeds make cross a block boundary, on either side of it, and
# the I/O system's form: its length, its board's position, a transfer
# register past its bound, a flag that is not a bool, and a superword in
# the read pipe, which restores.
# Each seed costs a full restore, about a second, in every run of the
# suite, so the corpus stays small.
#
#     ruby tests/fuzz/make-snapshot-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

# Header byte 0.
NATIVE = 0
FULL_SYSTEM = 0x01
OTHER_ROUTE = 0x02
BOARD = 0x04

# Edit kinds.
WRITE = 0
XOR = 1
CUT = 2
INSERT = 3

# Regions: the header, then sections 1 to 7's id and first block
# length, then their first data blocks, then their last data blocks with
# the end marker after each.
HEADER = 0
SECTION = { identity: 1, funnel: 2, timing: 3, array: 4, machine: 5,
            sequencer: 6, febi: 7 }.freeze

def ids(root)
  SECTION.fetch(root)
end

def payload(root)
  SECTION.fetch(root) + SECTION.size
end

def tail(root)
  SECTION.fetch(root) + 2 * SECTION.size
end

# Then the whole seed, the block lengths and the windows around them:
# a window is the BOUNDARY_REACH bytes before a block length, its 4 bytes
# and the BOUNDARY_REACH after, and an offset in either region picks the
# block length by its index in file order.
#
# The crossings are the target's: its seed makes a run header start
# HEADER_BEFORE bytes before block length HEADER_CROSSING and the walk's
# last value, 8 bytes, start VALUE_BEFORE bytes before block length
# VALUE_CROSSING, and confirms both. So the constants are read from
# fuzz_snapshot.c, the one place that states them.
TARGET = File.join(__dir__, "fuzz_snapshot.c")

def target_define(name)
  match = File.read(TARGET).match(/^#define\s+#{name}\s+(\d+)u?\s*$/)
  abort "#{TARGET}: no #define #{name}" if match.nil?
  Integer(match[1], 10)
end

HEADER_CROSSING = target_define("HEADER_CROSSING")
HEADER_BEFORE = target_define("HEADER_BEFORE")
VALUE_CROSSING = target_define("VALUE_CROSSING")
VALUE_BEFORE = target_define("VALUE_BEFORE")
REACH = target_define("BOUNDARY_REACH")
WHOLE_SEED = 1 + 3 * SECTION.size
LENGTHS = WHOLE_SEED + 1
WINDOWS = WHOLE_SEED + 2
IO_FORM = WHOLE_SEED + 3
LENGTH_BYTES = 4
WINDOW_BYTES = 2 * REACH + LENGTH_BYTES

def length_byte(index, byte)
  index * LENGTH_BYTES + byte
end

# Byte delta from the start of block length index: -REACH to
# LENGTH_BYTES + REACH - 1.
def window_byte(index, delta)
  index * WINDOW_BYTES + REACH + delta
end

# Byte n of something that starts before bytes ahead of block length
# index, in that block length's window: the length's own bytes lie
# between the parts before and after it.
def crossing_byte(index, before, n)
  delta = n - before
  window_byte(index, delta.negative? ? delta : delta + LENGTH_BYTES)
end

# A run header is an 8-byte skip, then an 8-byte count.
def header_byte(n)
  crossing_byte(HEADER_CROSSING, HEADER_BEFORE, n)
end

def value_byte(n)
  crossing_byte(VALUE_CROSSING, VALUE_BEFORE, n)
end

# Offsets in the header (src/snap/snap.h) and in the identity's and the
# funnel's payloads (src/core/machine.schema, src/frontend/funnel.schema).
HEADER_ROUTE = 8
HEADER_LAYOUT = 9
IDENTITY_TEXT = 32
IDENTITY_COST_MODEL = 1056
IDENTITY_STRICT = 1060
FUNNEL_POSTING = 28
FUNNEL_CREDIT = 61
# Offsets in the I/O region: the form's 4-byte length, then io_state's
# backplane and board number, then fb_board's registers
# (src/io/io.schema): the transfer address's three bytes at 20 to 22,
# past_end at 25 and the fetched superword from 26.
IO_BACKPLANE = 4
IO_ADDRESS_HIGH = 22
IO_PAST_END = 25
IO_FETCHED = 26
# A section's first block length follows its 4-byte id.
BLOCK_LENGTH = 4

def edit(kind, region, offset, value)
  [kind, region, offset, value, 0].pack("CCL<CC")
end

SEEDS = {
  "native.bin" => [NATIVE].pack("C"),
  "full-system.bin" => [FULL_SYSTEM].pack("C"),
  "other-route.bin" => [NATIVE | OTHER_ROUTE].pack("C"),
  "magic.bin" => [NATIVE].pack("C") + edit(XOR, HEADER, 0, 0x20),
  "route-byte.bin" =>
    [FULL_SYSTEM].pack("C") + edit(WRITE, HEADER, HEADER_ROUTE, 0),
  "layout-digest.bin" =>
    [NATIVE].pack("C") + edit(XOR, HEADER, HEADER_LAYOUT + 5, 0x01),
  "section-id.bin" => [NATIVE].pack("C") + edit(XOR, ids(:timing), 0, 0x01),
  "block-length.bin" =>
    [NATIVE].pack("C") + edit(WRITE, ids(:array), BLOCK_LENGTH + 3, 0x7f),
  "cut-array.bin" =>
    [FULL_SYSTEM].pack("C") + edit(CUT, payload(:array), 4096, 0),
  "insert-timing.bin" =>
    [NATIVE].pack("C") + edit(INSERT, payload(:timing), 3, 0x55),
  "identity-text.bin" =>
    [NATIVE].pack("C") + edit(XOR, payload(:identity), IDENTITY_TEXT + 9,
                              0x01),
  "identity-cost-model.bin" =>
    [NATIVE].pack("C") + edit(WRITE, payload(:identity),
                              IDENTITY_COST_MODEL, 99),
  "identity-strict.bin" =>
    [FULL_SYSTEM].pack("C") + edit(WRITE, payload(:identity),
                                   IDENTITY_STRICT, 2),
  "funnel-posting.bin" =>
    [NATIVE].pack("C") + edit(WRITE, payload(:funnel), FUNNEL_POSTING, 0),
  "funnel-credit.bin" =>
    [FULL_SYSTEM].pack("C") + edit(XOR, payload(:funnel), FUNNEL_CREDIT,
                                   0xff),
  "machine-totals.bin" =>
    [NATIVE].pack("C") + edit(XOR, payload(:machine), 0, 0x10),
  "machine-inferences.bin" =>
    [NATIVE].pack("C") + edit(XOR, payload(:machine), 16, 0x80),
  "sequencer-row.bin" =>
    [FULL_SYSTEM].pack("C") + edit(XOR, payload(:sequencer), 100, 0x80),
  "febi-row.bin" => [NATIVE].pack("C") + edit(XOR, payload(:febi), 8, 0x01),
  "array-tail.bin" =>
    [NATIVE].pack("C") + edit(XOR, tail(:array), 0xffff_fff0, 0x40),
  "array-end-marker.bin" =>
    [FULL_SYSTEM].pack("C") + edit(INSERT, tail(:array), 0xffff_ffff, 0),
  "whole-seed.bin" =>
    [NATIVE].pack("C") + edit(XOR, WHOLE_SEED, 12_345_678, 0x04),
  # 0x100000 becomes 0, an end marker inside the array's runs.
  "inner-block-ends.bin" =>
    [FULL_SYSTEM].pack("C") + edit(WRITE, LENGTHS, length_byte(8, 2), 0),
  # The crossing header's skip becomes 1.
  "crossing-skip.bin" =>
    [NATIVE].pack("C") + edit(XOR, WINDOWS, header_byte(0), 0x01),
  # Its count, ARRAY_SNAP_RUN_MAX, 0x10000, becomes 0: an empty run.
  "crossing-count-zero.bin" =>
    [FULL_SYSTEM].pack("C") + edit(XOR, WINDOWS, header_byte(8 + 2), 0x01),
  # Its count gains bit 24, past the walk.
  "crossing-count-high.bin" =>
    [NATIVE].pack("C") + edit(XOR, WINDOWS, header_byte(8 + 3), 0x01),
  # The last value's last byte before the boundary and first after it.
  "crossing-value-before.bin" =>
    [NATIVE].pack("C") + edit(XOR, WINDOWS, value_byte(VALUE_BEFORE - 1),
                              0x80),
  "crossing-value-after.bin" =>
    [FULL_SYSTEM].pack("C") + edit(XOR, WINDOWS, value_byte(VALUE_BEFORE),
                                   0x01),
  "board.bin" => [BOARD].pack("C"),
  "io-length.bin" => [BOARD].pack("C") + edit(XOR, IO_FORM, 1, 0x01),
  # A board in backplane 1 on a machine configured without one.
  "io-backplane.bin" =>
    [NATIVE].pack("C") + edit(WRITE, IO_FORM, IO_BACKPLANE, 1),
  # Bit 18 of the transfer address, past its 18 bits.
  "io-address.bin" =>
    [BOARD].pack("C") + edit(XOR, IO_FORM, IO_ADDRESS_HIGH, 0x04),
  "io-past-end.bin" => [BOARD].pack("C") + edit(WRITE, IO_FORM, IO_PAST_END, 2),
  "io-fetched.bin" =>
    [BOARD].pack("C") + edit(XOR, IO_FORM, IO_FETCHED + 5, 0x81)
}.freeze

directory = File.join(ARGV.fetch(0, File.join(__dir__, "corpus")), "snapshot")
FileUtils.mkdir_p(directory)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(directory, name), bytes)
end

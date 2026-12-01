#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_seq.c into seq/ under the
# corpus directory.
#
# A seed is the 10-byte header and 18-byte records of fuzz_seq.c's
# header comment. The random-machine seeds draw every core's state from
# their seed: one core, two cores as a gang, four cores in pairs and as
# one gang, random records, and records whose words are undefined in
# several ways. The quiet-loop seeds (header bit 4) run loops of
# seq_loops_quiet_program() (tests/support/seq_loops.c) on the rig: the
# scan's shape (count up, LOADB and LOADA of the counted row, a STORE of
# flag 7 to a fixed row, the global line saved, the jump back), a loop
# counting down, one with idle words, one without the LOADA, two cores
# running loops of their own, and gangs of two and four and pairs of
# four running one loop from rows apart (bit 5). Each of them has bit 7,
# so the corpus replay requires an active period applied. One more, a
# loop with a LOADI, has bit 6 instead: active skipping refuses it, and
# the replay requires a refused period and no active period applied.
#
#     ruby tests/fuzz/make-seq-slot-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

# Header byte 0: the cores in bits 1:0, the groups in bits 3:2.
ONE_CORE = 0x00
TWO_CORES = 0x01
FOUR_CORES = 0x02
PAIRS = 0x04
GANG = 0x08
QUIET_LOOPS = 0x10
SAME_LOOPS = 0x20
MUST_NOT_SKIP = 0x40
MUST_SKIP = 0x80

# The slot limit's byte: 64 slots, and RIG_TICKS times 64 ticks on the
# rig.
LIMIT = 0x3f

# The quiet loops' draws: a seed of the form n times this constant draws
# the n-th of the loops the comment above names (checked by replaying
# them, and by the shapes seq_loops_quiet_program() draws).
DRAW = 0x9e37_79b1

def header(byte0, seed, limit: LIMIT)
  [byte0, limit, seed].pack("CCQ<")
end

def quiet(byte0, draw)
  header(byte0 | QUIET_LOOPS, draw * DRAW)
end

# A record: a 16-bit offset and a raw word's four 32-bit parts.
def record(offset, words)
  [offset].pack("S<") + words.pack("L<4")
end

SEEDS = {
  "empty.bin" => "",
  "one-core.bin" => header(ONE_CORE, 0x0123_4567_89ab_cdef),
  "one-core-2.bin" => header(ONE_CORE, 0x5555_aaaa_1234_5678),
  "gang-of-two.bin" => header(TWO_CORES | PAIRS, 0x1319_8a2e_0370_7344),
  "pairs-of-four.bin" => header(FOUR_CORES | PAIRS, 0x243f_6a88_85a3_08d3),
  "gang-of-four.bin" => header(FOUR_CORES | GANG, 0xa409_3822_299f_31d0),
  "random-records.bin" =>
    header(TWO_CORES, 0x082e_fa98_ec4e_6c89, limit: 0x20) +
    record(0, [0x6526_f252, 0xd212_0ca6, 0x955d_1889, 0x3681_e80e]) +
    record(1, [0x6b6f_1609, 0x8d17_3d11, 0x90d3_0f6c, 0xa139_f21f]) +
    record(2, [0x0ff2_95a0, 0x0c65_9593, 0x8e0b_38f9, 0x6b4a_22db]) +
    record(3, [0x921e_8a24, 0xaed0_8f4e, 0x9294_1a2e, 0x185f_30a3]),
  "undefined-several-faults.bin" =>
    header(ONE_CORE, 0x0807_0605_0403_0201, limit: 0) +
    record(0, [0xffff_ffff] * 4),
  "quiet-scan-shape.bin" => quiet(ONE_CORE | MUST_SKIP, 13),
  "quiet-count-down.bin" => quiet(ONE_CORE | MUST_SKIP, 4),
  "quiet-idle-words.bin" => quiet(ONE_CORE | MUST_SKIP, 5),
  "quiet-no-loada.bin" => quiet(ONE_CORE | MUST_SKIP, 6),
  "quiet-two-apart.bin" => quiet(TWO_CORES | MUST_SKIP, 4),
  "quiet-gang-of-two.bin" =>
    quiet(TWO_CORES | PAIRS | SAME_LOOPS | MUST_SKIP, 13),
  "quiet-gang-of-four.bin" =>
    quiet(FOUR_CORES | GANG | SAME_LOOPS | MUST_SKIP, 13),
  "quiet-pairs-of-four.bin" =>
    quiet(FOUR_CORES | PAIRS | SAME_LOOPS | MUST_SKIP, 4),
  "quiet-loadi.bin" => quiet(ONE_CORE | MUST_NOT_SKIP, 10)
}.freeze

directory = File.join(ARGV.fetch(0, File.join(__dir__, "corpus")), "seq")
FileUtils.mkdir_p(directory)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(directory, name), bytes)
end

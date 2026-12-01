#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_router_restore.c into
# router_restore/ under the corpus directory.
#
# A seed is the three-byte header fuzz_router_restore.c's comment gives
# (the destination's chip kind, then its chip count less one) and a
# saved form in the layout src/net/router.schema gives: the kind in one
# byte, the chip count in two, then each chip's live fields and deferred
# latches in schema order, each field in the bytes its width needs,
# little-endian. The seeds are valid forms of each kind and forms one
# step from valid.
#
#     ruby tests/fuzz/make-router-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

BETA = 0
BOXER = 1
STUD = 2

# A chip's fields in schema order, each with its encoded bytes and
# element count (src/net/router.schema, owners router_live and
# router_deferred).
CHIP_FIELDS = [
  [:empty_p, 1, 1], [:eject_p, 1, 1], [:match_box, 2, 1],
  [:dimension, 2, 12], [:cell_address, 1, 6], [:fwd_msgp, 1, 1],
  [:bwd_msgp, 1, 1], [:fop, 1, 1], [:backward, 1, 1], [:inject_p, 1, 1],
  [:desperate, 1, 1], [:bad_wire, 2, 1], [:parity_out, 1, 1],
  [:parity_in, 1, 1], [:deliver_p, 1, 1], [:rbp, 1, 1], [:cell_s, 1, 12],
  [:cell_h, 1, 12], [:last_cycle, 1, 1], [:exit, 1, 2],
  [:bwd_entry, 1, 1], [:checking, 1, 1], [:matched, 1, 1],
  [:max_dropped, 1, 1], [:add_carry, 1, 6], [:output, 1, 1],
  [:rbi, 1, 1], [:heart_out, 1, 1], [:parity_out_2, 1, 1],
  [:parity_in_2, 1, 1], [:parity_cmd, 1, 1]
].freeze

def little_endian(value, bytes)
  (0...bytes).map { |i| (value >> (8 * i)) & 0xff }.pack("C*")
end

# One chip's saved form; values maps a field to its value, or to its
# elements' values for an array field, and every other field is 0.
def chip_form(values = {})
  CHIP_FIELDS.map do |name, bytes, count|
    elements = Array(values.fetch(name, 0))
    (0...count).map { |i| little_endian(elements.fetch(i, 0), bytes) }.join
  end.join
end

def saved_form(kind, chips)
  little_endian(kind, 1) + little_endian(chips.size, 2) + chips.join
end

def seed(kind, chip_count, form)
  little_endian(kind, 1) + little_endian(chip_count - 1, 2) + form
end

BETA_FORM = saved_form(BETA, Array.new(4) { chip_form })

# Rows, combining rows and boxes of a Boxer (design-router.md 1.3), all
# set, with the combining function and direction.
BUSY_BOXER = chip_form(
  empty_p: 0x7f, eject_p: 0x3f, match_box: 0x7fff,
  dimension: Array.new(12, 0x3fff), cell_address: [1, 2, 3, 4, 5, 15],
  fop: 3, backward: 1, inject_p: 0x3f, desperate: 0x7f, bad_wire: 0xfff,
  rbp: 0xff, cell_s: Array.new(12, 0x7f), last_cycle: 0x3f,
  exit: [0x7f, 0x01], matched: 1, output: 0x7f, rbi: 0xff,
  parity_cmd: 0xf
)

SEEDS = {
  "beta-power-up" => seed(BETA, 4, BETA_FORM),
  "boxer-busy" => seed(BOXER, 2,
                       saved_form(BOXER, [BUSY_BOXER, chip_form])),
  "stud-one-chip" => seed(STUD, 1, saved_form(STUD, [chip_form])),
  "another-kind" => seed(BOXER, 4, BETA_FORM),
  "another-chip-count" => seed(BETA, 4,
                               saved_form(BETA, [chip_form, chip_form])),
  "truncated" => seed(BETA, 4, BETA_FORM[0...-1]),
  "trailing-byte" => seed(BETA, 4, BETA_FORM + "\0"),
  "row-beyond-kind" => seed(BETA, 1,
                            saved_form(BETA, [chip_form(empty_p: 0x20)])),
  "cell-address-without-combiner" => seed(
    BETA, 1, saved_form(BETA, [chip_form(cell_address: [0, 0, 0, 0, 1])])
  ),
  "flag-of-two" => seed(BOXER, 1,
                        saved_form(BOXER, [chip_form(backward: 2)]))
}.freeze

output = File.join(ARGV.fetch(0, File.join(__dir__, "corpus")),
                   "router_restore")
FileUtils.mkdir_p(output)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(output, "#{name}.bin"), bytes)
end

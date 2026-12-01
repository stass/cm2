#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpora of tests/fuzz/fuzz_febi.c and
# tests/fuzz/fuzz_febi_restore.c into febi/ and febi_restore/ under the
# corpus directory.
#
# A febi seed is a 5-byte header and 8-byte operations in the layout
# fuzz_febi.c's header comment gives, scripted to reach one area of the
# FEBI and Nexus model: posting against a filling FIFO, waits and expiry,
# the EEPROM, the Nexus registers, parity, strict mode, the machine's
# stop, the decode's stops, the Nexus's stops and the sequencer's, the
# halt sample's stop after a register write among them.
#
# A febi_restore seed is an option byte (bit 0 an EEPROM image, bit 1
# every route out of step) and a saved form in the layout
# src/febi/state.schema gives (the Nexus part, then the unit part): valid
# forms with and without an EEPROM image, a pending write and
# provenance, and forms one step from valid, one for each refusal: each
# bound and check hook, each flag byte, each unless rule, each relation
# (the route's among them), each list fault, a list count above the
# registry and one past the form's end, another initial EEPROM, and the
# form's length. fuzz_febi_restore.c restores at the rig's time, 0, so
# any pending commit time above 0 is valid.
#
#     ruby tests/fuzz/make-febi-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "digest"
require "fileutils"

# Header bits.
STRICT = 0x01
BAD_PARITY = 0x02
STOP_WRITES = 0x04
SKEW = 0x08
REPLY_PROV = 0x20
EEPROM_IMAGE = 0x80

# Operation kinds and flags.
CYCLE = 0
POST = 2
SLOT = 3
IACK = 4
RESET = 5
IRQ = 6
SAVE = 7
WIDTH = { 1 => 0x00, 2 => 0x08, 4 => 0x10 }.freeze
WRITE = 0x20
DEADLINE = 0x40
LONG = 0x80

# Slot actions (op byte 2, bits 1:0).
CONSUME = 0
PRODUCE = 1
EXCEPTION = 2
HALT = 3

# Register offsets and CSR bits (design-febi.md 5.1, 5.2).
CSR = 0x0000
VECTOR = 0x0400
LAST_DATA = 0x0800
HSTAT = 0x0c00
NEXUS_R0 = 0x1000
SHADOW = 0x1400
UCSR0 = 0x1800
UCSR1 = 0x1c00
UCSR2 = 0x2000
UCCSA = 0x2400
UCCSD = 0x2800
NOOP = 0x2c00
UCFIFO = 0x4000
EEPROM = 0x8000

LEVEL3 = 0x30
MASTER = 0x80
INPUT_READY_IRQ = 0x200
OUTPUT_READY_IRQ = 0x400
FORCE_PARITY = 0x800
BERR_ON_TIMEOUT = 0x10000
CHECK_PARITY = 0x20000
DISABLE_ON_ERROR = 0x40000
HBUS = 0x100000
EEPROM_WRITE = 0x400000
SOFT_RESET = 0x800000

def header(flags: 0, capacity_words: 16, ready: 4, stop_at: 0,
           in_reset: false, halt_stop: false)
  options = (in_reset ? 1 : 0) | (halt_stop ? 2 : 0)
  [flags, capacity_words / 4, ready, stop_at, options].pack("C5")
end

def op(kind, step: 1, argument: 0, data: 0, width: 4, write: false,
       deadline: false, long: false)
  first = kind | WIDTH.fetch(width)
  first |= WRITE if write
  first |= DEADLINE if deadline
  first |= LONG if long
  [first, step, argument, data].pack("CCvV")
end

def write(offset, data, width: 4, step: 1, deadline: false)
  op(CYCLE, step: step, argument: offset, data: data, width: width,
            write: true, deadline: deadline)
end

def read(offset, width: 4, step: 1, deadline: 0, long: false)
  op(CYCLE, step: step, argument: offset, data: deadline, width: width,
            deadline: deadline.positive?, long: long)
end

def slot(action, ticks: 0, data: 0, parity_ok: true)
  op(SLOT, argument: action | (ticks << 8), data: data, write: parity_ok)
end

def post(word, data, step: 1)
  op(POST, step: step, argument: word * 4, data: data)
end

SEEDS = {
  "posting" => header(capacity_words: 16, ready: 4) +
    write(CSR, HBUS | LEVEL3 | MASTER | INPUT_READY_IRQ) +
    (0...20).map { |i| post(i, 0x01010101 * i, step: i.even? ? 0 : 3) }.join +
    slot(CONSUME, ticks: 20, data: 6) +
    (0...8).map { |i| post(i, i, step: 40) }.join +
    read(HSTAT) + read(CSR) + op(IRQ) + op(IACK, argument: 2) +
    op(SAVE) + post(1, 7),
  "waits" => header(capacity_words: 4, ready: 1) +
    write(CSR, HBUS | 0x0f) +
    slot(PRODUCE, ticks: 200, data: 0x12345678) +
    read(UCFIFO) +
    (0...4).map { |i| post(i, i) }.join +
    slot(CONSUME, ticks: 60, data: 1) +
    write(UCFIFO, 0xabcd) +
    read(UCFIFO, deadline: 4000) +
    write(CSR, HBUS | BERR_ON_TIMEOUT) + read(UCFIFO) + read(CSR) +
    write(CSR, 0xff000000 | HBUS) + read(LAST_DATA) + read(HSTAT),
  "eeprom" => header(flags: EEPROM_IMAGE) +
    write(CSR, EEPROM_WRITE) +
    read(EEPROM + 3, width: 1) + read(EEPROM + 0x9ffc) +
    read(EEPROM + 0x2000 + 3, width: 1) + read(0xfffc) +
    write(EEPROM + 0x10 + 3, 0x5a, width: 1) +
    write(EEPROM + 0x14, 0xffff, width: 2) +
    op(SAVE) + read(CSR) + write(CSR, SOFT_RESET) + op(RESET) +
    read(EEPROM + 0x10, long: true, step: 20) +
    write(EEPROM + 0x18, 0x77) + read(EEPROM + 0x18, long: true, step: 16),
  "empty-log" => header +
    read(EEPROM + 3, width: 1) + write(CSR, EEPROM_WRITE) +
    write(EEPROM + 0x20 + 2, 0x0011, width: 2) + read(EEPROM, width: 1) +
    read(EEPROM + 0x20, long: true, step: 16),
  "nexus" => header +
    write(CSR, HBUS) + read(NEXUS_R0) + write(NEXUS_R0, 0x0c000000) +
    read(NEXUS_R0) + write(NEXUS_R0, 0x01000000) + read(SHADOW) +
    write(SHADOW, 0xdeadbeef) + write(NEXUS_R0, 0x02000000) +
    write(SHADOW, 0x80000000) + read(SHADOW) +
    write(NEXUS_R0, 0x03000000) + read(SHADOW) +
    write(SHADOW, 0x80000924) + write(NEXUS_R0, 0x40000000) +
    write(NEXUS_R0, 0x10000000) + read(UCSR0) + write(NEXUS_R0, 0) +
    write(UCSR0, 1) + write(UCSR1, 0x5a) + read(UCSR1) +
    write(UCCSA, 3) + read(UCCSD) + read(NOOP) + read(HSTAT),
  "skew" => header(flags: SKEW) + write(CSR, HBUS) +
    write(NEXUS_R0, 0x0c000010),
  "parity" => header(flags: BAD_PARITY) +
    write(CSR, HBUS | CHECK_PARITY | DISABLE_ON_ERROR | LEVEL3 | MASTER) +
    read(UCSR1) + read(CSR) + read(HSTAT) +
    write(CSR, HBUS | FORCE_PARITY) + write(UCSR1, 1) + post(0, 1) +
    slot(PRODUCE, ticks: 10, data: 0x55, parity_ok: false) +
    write(CSR, HBUS | CHECK_PARITY) + read(UCFIFO, step: 30) +
    op(IRQ) + op(IACK, argument: 2) + read(HSTAT),
  "exception" => header +
    write(CSR, HBUS | DISABLE_ON_ERROR | 0x8000 | LEVEL3 | MASTER) +
    slot(EXCEPTION, ticks: 4, data: 1) + read(NEXUS_R0, step: 20) +
    read(HSTAT) + op(IRQ) + slot(EXCEPTION, ticks: 1, data: 0) +
    slot(HALT, ticks: 2) + read(CSR, step: 40) + op(SAVE),
  "vector" => header +
    write(VECTOR, 0x1234567f) + read(VECTOR) + read(VECTOR + 3, width: 1) +
    write(CSR, LEVEL3 | MASTER | INPUT_READY_IRQ | OUTPUT_READY_IRQ) +
    op(IRQ) + op(IACK, argument: 2) + op(IACK, argument: 3) + op(RESET) +
    op(IACK, argument: 2),
  "strict" => header(flags: STRICT) +
    read(VECTOR) + write(VECTOR, 1) + post(0, 1) + op(IRQ) +
    write(CSR, HBUS) + read(UCFIFO),
  "strict-provenance" => header(flags: STRICT | REPLY_PROV) +
    op(SAVE) + read(EEPROM + 3, width: 1) + post(0, 1),
  "machine-stop" => header(stop_at: 1) +
    write(CSR, HBUS) + post(0, 1) + read(UCFIFO, long: true, step: 8) +
    post(0, 2) + read(CSR),
  "decode-stops" => header +
    read(0x3000) + read(UCSR2) + write(UCSR2, 1) +
    write(CSR, HBUS) + read(UCSR1, width: 2) + read(UCFIFO + 2, width: 2) +
    read(CSR + 1, width: 4) + read(HSTAT + 1, width: 1) +
    write(HSTAT, 0xffffffff) + write(CSR, 0x10000) + write(HSTAT, 1) +
    read(SHADOW),
  "register-stop" => header(flags: STOP_WRITES) +
    write(CSR, HBUS) + write(UCCSA, 1) + read(UCCSD),
  "halt-stop" => header(halt_stop: true) +
    write(CSR, HBUS) + write(UCSR0, 1) + read(CSR),
  "push-in-reset" => header(in_reset: true) +
    write(CSR, HBUS) + post(0, 1) + read(HSTAT) + write(UCFIFO, 2),
  "shadow-no-selection" => header +
    write(CSR, HBUS) + write(NEXUS_R0, 0) + write(SHADOW, 1),
  "nexus-nvram" => header +
    write(CSR, HBUS) + write(NEXUS_R0, 0x08000000) + read(SHADOW) +
    write(SHADOW, 0x00000100),
  "clock-change" => header +
    write(CSR, HBUS) + write(NEXUS_R0, 0x0c000000) + read(SHADOW) +
    write(SHADOW, 0x00008924)
}.freeze

# The saved form, members in src/febi/state.schema's order, each list a
# count and its identifiers. The EEPROM image of an option byte with
# bit 0 set is fuzz_febi_restore.c's: byte i is i * 13 + 1. The lists
# are numbered in the form's order: 0 to 3 the Nexus part's R0 to R3,
# then 4 to 47 the unit part's, CSR bit 0 first. The flags are the last
# parity, its validity and the HBUS-disabled error, a byte each.
EEPROM_BYTES = 2048
NEXUS_LISTS = 4
UNIT_LISTS = 44
R2_POWERED_DOWN = 0xc0000000
R3_DISABLES = 0x00000924
# Registry identifiers (include/cm2/inference.h, append-only).
FEBI_LOCAL_RESET = 92
# A list count above the registry's 97 entries, with room for it to grow.
OVERLONG_COUNT = 200

# A list's encoding: an array of identifiers, counted, or a string
# already encoded, for a list broken on purpose.
def list(entry)
  return entry if entry.is_a?(String)

  ([entry.length] + entry).pack("v*")
end

def lists(provenance, range)
  range.map { |index| list(provenance.fetch(index, [])) }.join
end

def image_bytes(image)
  if image
    (0...EEPROM_BYTES).map { |i| (i * 13 + 1) & 0xff }
  else
    [0] * EEPROM_BYTES
  end
end

# The empty log's marks: every byte with the empty log, else those named.
def empty_log(image, marks)
  bits = [image ? 0 : 0xff] * (EEPROM_BYTES / 8)
  marks.each { |i| bits[i / 8] |= 1 << (i % 8) }
  bits.pack("C*")
end

# writes: EEPROM bytes changed since construction, by index, their marks
# kept; the initial digest stays the input's. pending: a write's index,
# byte and commit time, pending unless pending_flag says otherwise, which
# may also be a raw byte, for a flag broken on purpose.
def flag_byte(flag)
  return flag if flag.is_a?(Integer)

  flag ? 1 : 0
end

def saved_form(image: false, csr: HBUS, vector: 0, last_data: 0, select: 0,
               flags: [0, 0, 0], nexus: [0, 0, R2_POWERED_DOWN, R3_DISABLES],
               parity_events: 0, pending: nil, pending_flag: !pending.nil?,
               provenance: {}, writes: {}, marks: [])
  initial = image_bytes(image)
  bytes = initial.dup
  writes.each { |i, value| bytes[i] = value }
  index, byte, due = pending || [0, 0, 0]
  nexus_part = nexus.pack("V4") + [parity_events].pack("C") +
               lists(provenance, 0...NEXUS_LISTS)
  unit_part = [csr, vector, last_data, select, *flags].pack("VVVCC3") +
              bytes.pack("C*") + empty_log(image, marks) +
              Digest::SHA256.digest(initial.pack("C*")) +
              [flag_byte(pending_flag), index, byte, due].pack("CvCQ<") +
              lists(provenance, NEXUS_LISTS...(NEXUS_LISTS + UNIT_LISTS))
  nexus_part + unit_part
end

# The option byte: bit 0 an EEPROM image, bit 1 every route out of step.
def restore_seed(form, image: false, skew: false)
  [(image ? 1 : 0) | (skew ? 2 : 0)].pack("C") + form
end

RESTORE_SEEDS = {
  "empty-log" => restore_seed(saved_form),
  "image" => restore_seed(saved_form(image: true), image: true),
  "busy" => restore_seed(
    saved_form(csr: HBUS | LEVEL3 | MASTER | 0x20000000, vector: 0x4d,
               last_data: 0xfeedface, select: 15, flags: [1, 1, 1],
               nexus: [0x05001234, 0xdeadbeef, 0xc0000100, 0x00020924],
               parity_events: 0x1, pending: [17, 0x99, 1_000_000],
               provenance: { 0 => [2], 3 => [6], 4 => [1, 2], 24 => [3],
                             37 => [4, 7], 44 => [5] })
  ),
  "mismatched-image" => restore_seed(saved_form(image: true)),
  "unstored-csr-bit" => restore_seed(saved_form(csr: HBUS | 0x00200000)),
  "parity-event-without-unit" => restore_seed(
    saved_form(parity_events: 0x2)
  ),
  "due-at-snapshot" => restore_seed(saved_form(pending: [17, 0x99, 0])),
  "trailing-byte" => restore_seed(saved_form + [0].pack("C")),
  # Longer than any unit's longest form, refused before it is read.
  "overlong-input" => restore_seed(saved_form.ljust(32_768, "\0")),
  # HBUS enable (CSR bit 20, list 24) held set, resting on the reset.
  "local-reset-on-set-control" => restore_seed(
    saved_form(provenance: { 24 => [FEBI_LOCAL_RESET] })
  ),
  # Byte 59 of the image is zero (59 * 13 + 1 is 0x300), marked anyway.
  "mark-with-image" => restore_seed(saved_form(image: true, marks: [59]),
                                    image: true),
  "marked-nonzero-byte" => restore_seed(saved_form(writes: { 17 => 1 })),
  "r2-enables-active" => restore_seed(
    saved_form(nexus: [0, 0, 0, R3_DISABLES])
  ),
  "r3-clock-code" => restore_seed(
    saved_form(nexus: [0, 0, R2_POWERED_DOWN, 0x00008924])
  ),
  "flag-byte-2" => restore_seed(saved_form(flags: [2, 0, 0])),
  "idle-index" => restore_seed(
    saved_form(pending: [3, 0, 0], pending_flag: false)
  ),
  "idle-commit-time" => restore_seed(
    saved_form(pending: [0, 0, 1_000_000], pending_flag: false)
  ),
  "idle-byte" => restore_seed(
    saved_form(pending: [0, 0x99, 0], pending_flag: false)
  ),
  "index-past-eeprom" => restore_seed(
    saved_form(pending: [EEPROM_BYTES, 0, 1_000_000])
  ),
  # Above CM2_TIME_MAX_NS, 2^63 - 1 (include/cm2/timing.h).
  "commit-time-past-latest" => restore_seed(
    saved_form(pending: [0, 0, 1 << 63])
  ),
  "valid-flag-2" => restore_seed(saved_form(flags: [0, 2, 0])),
  "disabled-flag-2" => restore_seed(saved_form(flags: [0, 0, 2])),
  "pending-flag-2" => restore_seed(saved_form(pending_flag: 2)),
  # A valid form, but the rig's sequencers are out of step under R0's
  # route, which the root's relation hook refuses.
  "route-skew" => restore_seed(saved_form, skew: true),
  # The last list's count within the registry, past the form's end.
  "list-past-end" => restore_seed(
    saved_form(provenance: { 47 => [5].pack("v") })
  ),
  "unordered-list" => restore_seed(saved_form(provenance: { 1 => [5, 3] })),
  "zero-identifier" => restore_seed(saved_form(provenance: { 1 => [0] })),
  "unknown-identifier" => restore_seed(
    saved_form(provenance: { 1 => [0xffff] })
  ),
  # The registry's bound on a count, not the bytes left (list-past-end's):
  # R0's count is above the registry, with the bytes it names present,
  # and the vector and data lanes' lists (36 to 43) long enough that the
  # digest's place, moved by the count, is still inside the form: the
  # parameter preflight must stop at the count, not misread the digest.
  "overlong-nexus-count" => restore_seed(
    saved_form(provenance: { 0 => [OVERLONG_COUNT].pack("v") }
                 .merge((36..43).to_h { |l| [l, (1..90).to_a] }))
  )
}.freeze

root = ARGV.fetch(0, File.join(__dir__, "corpus"))
{ "febi" => SEEDS, "febi_restore" => RESTORE_SEEDS }.each do |dir, seeds|
  output = File.join(root, dir)
  FileUtils.mkdir_p(output)
  seeds.each do |name, bytes|
    File.binwrite(File.join(output, "#{name}.bin"), bytes)
  end
end

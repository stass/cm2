#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_seq_restore.c into
# seq_restore/ under the corpus directory.
#
# A seed is the option byte (bit 0 a pending timing record other than the
# reset word's, bit 1 strict mode, bits 2 and 3 the code of one, two or
# four cores, bit 7 a valid seed, which the corpus replay requires
# restored) and the compact form of the sequencer's saved form of those
# cores with a 16-word scratch RAM each, in the layout src/seq/state.schema
# gives, as fuzz_seq_restore.c's header comment says: every core's
# registers, then each core's scratch words and each FIFO's count and
# words, then the host generation, with the control stores left out. The
# seeds are valid forms (a core as seq_create() makes it, a running core
# with words in both FIFOs, a pending output word beside full output
# chips, a core in reset, a halted core in strict mode; machines of two
# and four cores, each core in another of those states) and forms one
# step from valid, one for each refusal: the form's length, each bound (a
# width, a maximum, an enumeration's codes, a mask), a flag byte 2 in the
# registers, a nested owner, the scratch RAM and a FIFO, each unless
# rule, each check hook, each relation of the relation hooks, and each
# relation the restore's batch end checks beyond the registers, with
# some of them on the last core of a machine of two or four.
#
#     ruby tests/fuzz/make-seq-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

SCRATCH_WORDS = 16
FIFO_DEPTH = 512
REGISTERS = 64
STACK_DEPTH = 33

# UCSR0 and UCSR1 bits (src/seq/seq_types.h; manual 8.5, 10.2).
RUN = 0x1
RESET = 0x2
RESET_ERROR = 0x4
IO_READY = 0x8000
CM_LOWER = 0x2
SYNC = 0x100000

# Enumeration codes (src/seq/state.schema).
OFIFO_HELD_LOW = 1

# The registers in saved-form order: each name, its bytes per element and
# its element count (src/seq/state.schema, owner seq_core; a microword is
# four 32-bit words, the ALU status seven flags).
CORE_LAYOUT = [
  [:reg, 4, REGISTERS], [:q, 4, 1],
  [:zero, 1, 1], [:carry, 1, 1], [:negative, 1, 1], [:ram0, 1, 1],
  [:ram31, 1, 1], [:ram_ends_valid, 1, 1], [:carry_from_logic, 1, 1],
  [:next_address, 2, 1], [:stack, 2, STACK_DEPTH], [:stack_depth, 1, 1],
  [:counter, 2, 1], [:bank, 1, 1], [:sr, 4, 1], [:maddr_lines, 3, 1],
  [:bound, 2, 4], [:dispatch, 2, 1], [:chip_select, 2, 1],
  [:io_select, 2, 1], [:scratch_counter, 2, 1], [:static_fp, 3, 1],
  [:pipe_op, 1, 1], [:time_share, 1, 1], [:page_mode, 1, 1], [:odd, 1, 1],
  [:saved_global, 1, 1], [:global_from_sr, 1, 1], [:pm_count, 5, 1],
  [:pm_mode, 1, 1], [:pm_next, 1, 1], [:trap_enable, 1, 1],
  [:trap_vector, 1, 1], [:trap_pending, 1, 1], [:trap_address, 3, 1],
  [:ucsr1_latched, 4, 1], [:saved_address, 3, 1], [:saved_word, 4, 4],
  [:ofifo_lo, 2, 1], [:ofifo_hi, 2, 1], [:ofifo_held, 1, 1],
  [:ofifo_pending, 4, 1], [:ofifo_pending_valid, 1, 1],
  [:ofifo_pending_parity_ok, 1, 1], [:ofifo_pending_quarter, 1, 1],
  [:ififo_head, 4, 1],
  [:ififo_head_full, 1, 1], [:ififo_head_parity_ok, 1, 1],
  [:ucsr0_written, 4, 1], [:host_trap, 1, 1], [:reg2, 2, 1], [:uccsa, 3, 1],
  [:uccsd_cursor, 1, 1], [:uccsd_word, 4, 4], [:breakpoint_held, 1, 1],
  [:reset_word_next, 1, 1], [:breakpoint_released, 1, 1],
  [:slots_running, 1, 1]
].freeze

# A core as seq_create() makes it: every register 0, the reset word next.
POWER_UP = { reset_word_next: 1 }.freeze

def little_endian(value, bytes)
  (0...bytes).map { |i| (value >> (8 * i)) & 0xff }.pack("C*")
end

# The registers' encoding; a value may be an array for a counted field.
def core(values = {})
  registers = POWER_UP.merge(values)
  CORE_LAYOUT.map do |name, bytes, count|
    value = registers.fetch(name, 0)
    elements = value.is_a?(Array) ? value : [value] * count
    elements.fill(0, elements.length...count)
    elements.map { |element| little_endian(element, bytes) }.join
  end.join
end

# Input FIFO words and scratch words: 32 data bits and a parity flag
# byte.
def word(data, parity = 1)
  little_endian(data, 4) + little_endian(parity, 1)
end

# Output FIFO words: an input word's bytes and the quarter tag's byte.
def output_word(data, parity = 1, quarter = 0)
  word(data, parity) + little_endian(quarter, 1)
end

def fifo(words, count: words.length)
  little_endian(count, 2) + words.join
end

def scratch_words
  Array.new(SCRATCH_WORDS) { |i| word(i * 3) }
end

# The compact form of one core: registers, scratch words, both FIFOs,
# generation.
def saved_form(registers: core, scratch: nil, ififo: fifo([]),
               ofifo: fifo([]), generation: 0)
  machine_form([{ registers: registers, scratch: scratch, ififo: ififo,
                  ofifo: ofifo }], generation: generation)
end

# The compact form of a machine: every core's registers, then each core's
# scratch words and FIFOs, then the generation. A core is a hash of the
# saved_form() keywords but the generation.
def machine_form(cores, generation: 0)
  cores = cores.map do |c|
    { registers: core, scratch: nil, ififo: fifo([]),
      ofifo: fifo([]) }.merge(c.compact)
  end
  cores.map { |c| c[:registers] }.join +
    cores.map { |c| (c[:scratch] || scratch_words).join + c[:ififo] +
                    c[:ofifo] }.join +
    little_endian(generation, 8)
end

CORE_CODES = { 1 => 0, 2 => 1, 4 => 2 }.freeze

def seed(form, other_record: false, strict: false, cores: 1, valid: false)
  [(other_record ? 1 : 0) | (strict ? 2 : 0) |
   (CORE_CODES.fetch(cores) << 2) | (valid ? 0x80 : 0)].pack("C") + form
end

def words(count, first = 1)
  Array.new(count) { |i| word(first + i) }
end

# Output words, each tagged with another of the four quarters.
def output_words(count, first = 1)
  Array.new(count) { |i| output_word(first + i, 1, i & 3) }
end

RUNNING = { ucsr0_written: RUN, reset_word_next: 0, slots_running: 2,
            reg: [7, 0xffffffff, 3], q: 9, next_address: 0x200,
            stack: [0x10, 0x20], stack_depth: 2, trap_pending: 1,
            trap_vector: 4, trap_enable: 1, pm_count: (1 << 40) - 1 }.freeze
PENDING = { ucsr0_written: RUN, reset_word_next: 0, ofifo_pending: 0x1234,
            ofifo_pending_valid: 1, ofifo_pending_parity_ok: 1,
            ofifo_pending_quarter: 2 }.freeze
IN_RESET = { ucsr0_written: RESET }.freeze

# One byte past the longest compact form, both FIFOs full.
OVERLONG_LENGTH =
  saved_form(ififo: fifo(words(FIFO_DEPTH)), ofifo: fifo(output_words(FIFO_DEPTH)))
  .length + 1

# Machines of two and four cores, each core in another state.
RUNNING_CORE = { registers: core(RUNNING), ififo: fifo(words(3, 100)),
                 ofifo: fifo(output_words(300, 200)) }.freeze
PENDING_CORE = { registers: core(PENDING),
                 ofifo: fifo(output_words(FIFO_DEPTH)) }.freeze
RESET_CORE = { registers: core(IN_RESET) }.freeze
TWO_CORES = [RUNNING_CORE, RESET_CORE].freeze
FOUR_CORES = [{}, RUNNING_CORE, PENDING_CORE, RESET_CORE].freeze

SEEDS = {
  "power-up" => seed(saved_form, valid: true),
  "running" => seed(saved_form(registers: core(RUNNING),
                               ififo: fifo(words(3, 100)),
                               ofifo: fifo(output_words(300, 200)),
                               generation: 77), valid: true),
  "pending-word" => seed(saved_form(registers: core(PENDING),
                                    ofifo: fifo(output_words(FIFO_DEPTH))),
                         valid: true),
  "reset" => seed(saved_form(registers: core(IN_RESET)), valid: true),
  "strict-halted" => seed(saved_form, strict: true, valid: true),
  "two-cores" => seed(machine_form(TWO_CORES, generation: 5), cores: 2,
                      valid: true),
  "four-cores" => seed(machine_form(FOUR_CORES, generation: 9), cores: 4,
                       valid: true),
  "four-cores-strict-reset" => seed(machine_form([RESET_CORE] * 4),
                                    cores: 4, strict: true, valid: true),
  # Refusals on the last core of a larger machine, and its length.
  "core-3-stack-depth-34" => seed(
    machine_form(FOUR_CORES[0, 3] + [{ registers: core(stack_depth: 34) }]),
    cores: 4
  ),
  "memories-1-reset-with-word" => seed(
    machine_form([{}, { registers: core(IN_RESET),
                        ififo: fifo(words(1)) }]),
    cores: 2
  ),
  "memories-3-ofifo-count-513" => seed(
    machine_form(FOUR_CORES[0, 3] + [{ ofifo: fifo(output_words(FIFO_DEPTH + 1)) }]),
    cores: 4
  ),
  "four-cores-truncated-generation" => seed(
    machine_form(FOUR_CORES)[0...-1], cores: 4
  ),
  # The form's length.
  "truncated-registers" => seed(saved_form[0, 100]),
  "truncated-scratch" => seed(saved_form[0, core.length + 13]),
  "truncated-fifo" => seed(
    saved_form(ififo: fifo(words(2), count: 3))[0...-(2 + 8)]
  ),
  "trailing-byte" => seed(saved_form + "\0"),
  "overlong-input" => seed(saved_form.ljust(OVERLONG_LENGTH, "\0")),
  # Bounds: widths, maxima, codes and masks.
  "stack-depth-34" => seed(saved_form(registers: core(stack_depth: 34))),
  "bank-beyond-width" => seed(saved_form(registers: core(bank: 4))),
  "trap-address-beyond-width" => seed(
    saved_form(registers: core(trap_address: 1 << 18))
  ),
  "page-mode-code-3" => seed(saved_form(registers: core(page_mode: 3))),
  "pm-mode-code-5" => seed(saved_form(registers: core(pm_mode: 5))),
  "pm-next-code-3" => seed(saved_form(registers: core(pm_next: 3))),
  "ofifo-held-code-3" => seed(saved_form(registers: core(ofifo_held: 3))),
  "ucsr1-unlatched-bit" => seed(
    saved_form(registers: core(ucsr1_latched: SYNC))
  ),
  "ucsr0-unwritten-bit" => seed(
    saved_form(registers: core(ucsr0_written: IO_READY))
  ),
  "ififo-count-513" => seed(
    saved_form(ififo: fifo(words(FIFO_DEPTH + 1)))
  ),
  "ofifo-count-513" => seed(
    saved_form(ofifo: fifo(output_words(FIFO_DEPTH + 1)))
  ),
  # Flag bytes.
  "flag-byte-2" => seed(saved_form(registers: core(odd: 2))),
  "status-flag-byte-2" => seed(saved_form(registers: core(zero: 2))),
  "scratch-flag-byte-2" => seed(
    saved_form(scratch: Array.new(SCRATCH_WORDS) { |i| word(i, i == 5 ? 2 : 1) })
  ),
  "fifo-flag-byte-2" => seed(saved_form(ififo: fifo([word(1), word(2, 2)]))),
  "ofifo-flag-byte-2" => seed(
    saved_form(ofifo: fifo([output_word(1), output_word(2, 2)]))
  ),
  # The quarter tag's width, in an output word and the pending registers.
  "ofifo-quarter-4" => seed(
    saved_form(ofifo: fifo([output_word(1), output_word(2, 1, 4)]))
  ),
  "pending-quarter-4" => seed(
    saved_form(registers: core(PENDING.merge(ofifo_pending_quarter: 4)),
               ofifo: fifo(output_words(FIFO_DEPTH)))
  ),
  # Unless rules.
  "ram0-without-shift" => seed(saved_form(registers: core(ram0: 1))),
  "ram31-without-shift" => seed(saved_form(registers: core(ram31: 1))),
  "pending-value-without-word" => seed(
    saved_form(registers: core(ofifo_pending: 5))
  ),
  "pending-parity-without-word" => seed(
    saved_form(registers: core(ofifo_pending_parity_ok: 1))
  ),
  "pending-quarter-without-word" => seed(
    saved_form(registers: core(ofifo_pending_quarter: 1))
  ),
  # Check hooks.
  "scratch-counter-at-size" => seed(
    saved_form(registers: core(scratch_counter: SCRATCH_WORDS))
  ),
  "host-trap-2" => seed(saved_form(registers: core(host_trap: 2))),
  # The relation hooks.
  "zero-and-negative" => seed(
    saved_form(registers: core(zero: 1, negative: 1))
  ),
  "latched-under-reset-error" => seed(
    saved_form(registers: core(ucsr0_written: RESET_ERROR,
                               ucsr1_latched: CM_LOWER))
  ),
  "trap-vector-without-trap" => seed(
    saved_form(registers: core(trap_vector: 5))
  ),
  "trap-vector-1-pending" => seed(
    saved_form(registers: core(trap_pending: 1, trap_vector: 1,
                               reset_word_next: 0))
  ),
  "trap-beside-reset-word" => seed(
    saved_form(registers: core(trap_pending: 1, trap_vector: 4))
  ),
  "trap-enable-beside-reset-word" => seed(
    saved_form(registers: core(trap_enable: 1))
  ),
  "trap-address-without-vector" => seed(
    saved_form(registers: core(trap_address: 5))
  ),
  "slots-running-halted" => seed(
    saved_form(registers: core(slots_running: 1))
  ),
  "pending-beside-held-half" => seed(
    saved_form(registers: core(PENDING.merge(ofifo_held: OFIFO_HELD_LOW)),
               ofifo: fifo(output_words(FIFO_DEPTH)))
  ),
  "pending-under-reset" => seed(
    saved_form(registers: core(PENDING.merge(IN_RESET)),
               ofifo: fifo(output_words(FIFO_DEPTH)))
  ),
  # The relations beyond the registers, at the restore's batch end.
  "pending-beside-room" => seed(
    saved_form(registers: core(PENDING), ofifo: fifo(output_words(3)))
  ),
  "reset-off-image" => seed(
    saved_form(registers: core(IN_RESET.merge(ififo_head_full: 1)))
  ),
  "reset-with-word" => seed(
    saved_form(registers: core(IN_RESET), ififo: fifo(words(1)))
  ),
  "reset-other-record" => seed(saved_form(registers: core(IN_RESET)),
                               other_record: true)
}.freeze

# SEQ_CORE_SAVED_BYTES of src/seq/seq_state_types_gen.h.
unless core.length == 134 + (REGISTERS * 4) + (STACK_DEPTH * 2)
  raise "the registers' layout does not match the schema's length"
end

root = ARGV.fetch(0, File.join(__dir__, "corpus"))
output = File.join(root, "seq_restore")
FileUtils.mkdir_p(output)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(output, "#{name}.bin"), bytes)
end

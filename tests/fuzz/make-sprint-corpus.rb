#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_sprint.c into sprint/ under
# the corpus directory.
#
# A seed is the six-byte header fuzz_sprint.c's comment gives (version,
# machine and FPUs, the sections' clocks, the form's length), a saved
# form in the layout src/sprint/state.schema gives, and steps of four
# bytes: SPRINT words, each clocking the sections of a mask, the FPU
# fields of the next word, and clocked restores in mid-run. The form is
# the root's parameters (version, FPU type, nodes, sections), then one
# control element per section, one block element per block and one node
# element per node, each field in the bytes its width needs,
# little-endian; a node holds the owner of its machine's FPU, and none on
# a machine without FPUs, whose control's FPU part is zero. The seeds
# are valid forms of each machine, some with an address in flight, with
# sections whose clocks differ, or with FPU work in flight, and forms one
# step from valid: one for each relation the FPU's restore checks
# (src/fpu/fpu.c fpu_check_state()).
#
#     ruby tests/fuzz/make-sprint-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

# The machines of fuzz_sprint.c, by index: processors and sections.
SHAPES = [
  [32, 1], [96, 1], [1024, 1], [2048, 2],
  [2048, 1], [64, 1], [4096, 2], [4096, 4]
].freeze

# The FPU types, in byte 0's bits 5:4 and the root's parameter.
FPU_NONE = 0
WTL3132 = 1
WTL3164 = 2

# A node's fields in schema order: name, encoded bytes, element count.
NODE_FIELDS = [
  [:vp_base, 3, 1], [:vp_size, 3, 1], [:vp_scratch, 3, 1], [:status, 3, 1],
  [:config, 3, 1], [:ptr, 1, 4], [:status_ptr, 1, 1], [:ras_cas, 3, 1],
  [:ras_cas_flags, 1, 1], [:fb_low, 2, 1], [:fb_high, 2, 1],
  [:bypass, 4, 1], [:condition, 4, 1], [:rows, 4, 128], [:slices, 4, 13],
  [:ia_addr, 3, 1], [:ia_flags, 1, 1]
].freeze

CONTROL_FIELDS = [
  [:settled, 8, 1], [:last_word, 8, 1], [:last_facts, 1, 1],
  [:captured, 1, 1], [:ia_clock, 8, 1]
].freeze

# The FPU's control owner, fpu_control: the latches, mode, clocks and
# written bits, the pending instruction, then the stages, each stage an
# owner of its own (fpu_result or fpu_drive).
FPU_LATCH_FIELDS = [
  [:static_latch, 2, 1], [:dynamic_latch, 3, 1], [:mode, 2, 1],
  [:mode_clock, 8, 1], [:code_reg, 6, 1], [:code_clock, 8, 1],
  [:fpex_clock, 8, 1], [:written, 8, 2]
].freeze

PENDING_FIELDS = [
  [:valid, 1, 1], [:clock, 8, 1], [:static_field, 2, 1],
  [:dynamic_field, 3, 1], [:bus, 1, 1], [:unwritten, 1, 1],
  [:finishing_writes, 1, 1], [:finishing_reg, 1, 1]
].freeze

RESULT_FIELDS = [[:clock, 8, 1], [:writes, 2, 1], [:reg, 1, 1],
                 [:dreg, 1, 1], [:temp, 1, 1]].freeze
DRIVE_FIELDS = [[:valid, 1, 1], [:clock, 8, 1]].freeze

# The stages: name, the owner's fields, how many.
FPU_STAGES = [
  [:result, RESULT_FIELDS, 3], [:longop, RESULT_FIELDS, 2],
  [:drive, DRIVE_FIELDS, 3]
].freeze

# A node's FPU owner, wtl3132_node or wtl3164_node.
W32_NODE_FIELDS = [
  [:reg, 4, 32], [:treg, 4, 3], [:flags, 1, 1], [:result, 4, 3],
  [:result_flags, 1, 3], [:drive, 4, 3], [:operand, 4, 6]
].freeze

W64_NODE_FIELDS = [
  [:reg, 8, 32], [:xyt, 8, 4], [:sr, 1, 12], [:lines, 1, 1],
  [:result_c, 8, 3], [:result_d, 8, 3], [:result_exc, 1, 3],
  [:result_code, 1, 3], [:longop, 8, 2], [:longop_exc, 1, 2],
  [:longop_code, 1, 2], [:drive, 4, 3]
].freeze

NODE_OWNER_FIELDS = { FPU_NONE => [], WTL3132 => W32_NODE_FIELDS,
                      WTL3164 => W64_NODE_FIELDS }.freeze

def little_endian(value, bytes)
  (0...bytes).map { |i| (value >> (8 * i)) & 0xff }.pack("C*")
end

# The fields in order; a value is a number, true or false, or for a
# field of several elements an array or a hash by index, the elements
# not named 0.
def fields_form(fields, values)
  fields.map do |name, bytes, count|
    elements = values.fetch(name, 0)
    elements = [elements] unless elements.is_a?(Array) || elements.is_a?(Hash)
    (0...count).map do |i|
      value = elements.fetch(i, 0)
      value = 1 if value == true
      value = 0 if value == false
      little_endian(value, bytes)
    end.join
  end.join
end

def node_form(fpu, values = {})
  fields_form(NODE_FIELDS, values) +
    fields_form(NODE_OWNER_FIELDS.fetch(fpu), values.fetch(:fpu, {}))
end

# The FPU's control; each stage kind a hash by position, the stages not
# named empty.
def fpu_control_form(values)
  fields_form(FPU_LATCH_FIELDS, values) +
    fields_form(PENDING_FIELDS, values.fetch(:pending, {})) +
    FPU_STAGES.map do |name, fields, count|
      stages = values.fetch(name, {})
      (0...count).map { |p| fields_form(fields, stages.fetch(p, {})) }.join
    end.join
end

def control_form(values = {})
  fields_form(CONTROL_FIELDS, values) +
    fpu_control_form(values.fetch(:fpu, {}))
end

def block_form(written = [0, 0, 0])
  written.map { |word| little_endian(word, 8) }.join
end

# A machine's saved form; controls, blocks and nodes default to zero.
def saved_form(version, shape, fpu: FPU_NONE, controls: {}, blocks: {},
               nodes: {})
  processors, sections = SHAPES.fetch(shape)
  node_count = processors / 32
  block_count = (processors + 1023) / 1024
  little_endian(version, 1) + little_endian(fpu, 1) +
    little_endian(node_count, 4) + little_endian(sections, 1) +
    (0...sections).map { |s| control_form(controls.fetch(s, {})) }.join +
    (0...block_count).map { |b| block_form(blocks.fetch(b, [0, 0, 0])) }.join +
    (0...node_count).map { |n| node_form(fpu, nodes.fetch(n, {})) }.join
end

# A word that clocks the sections of the mask clocked (0: all of them).
def word(op, instr, maddr = 0, write: false, clocked: 0)
  little_endian(op | (write ? 8 : 0) | (clocked << 4), 1) +
    little_endian(instr, 2) + little_endian(maddr, 1)
end

# A clocked restore in mid-run: section's count changed by delta.
def restore(section, delta)
  little_endian(0xf0, 1) + little_endian(section, 1) +
    little_endian(delta & 0xff, 1) + little_endian(0, 1)
end

# The FPU fields of the next word: LD STAT, the dynamic word (STALL
# negated) and fp_instr<23:0>.
def fpu_fields(fp_instr, ld_stat: false, dynamic: false)
  little_endian(0xe0 | (ld_stat ? 1 : 0) | (dynamic ? 2 : 0), 1) +
    little_endian(fp_instr, 3)
end

# A seed; section s's clock is clock plus offsets[s], each 0 to 3.
def seed(version, shape, clock, form, words = "", offsets: [],
         fpu: FPU_NONE)
  offset_bits = offsets.each_with_index.sum { |o, s| o << (2 * s) }
  little_endian(version | (shape << 1) | (fpu << 4), 1) +
    little_endian(clock, 1) + little_endian(offset_bits, 1) +
    little_endian(form.bytesize, 3) + form + words
end

# SPRINT-OP values and INSTR fields (design-sprint-fpu.md 6.1).
NOP = 0
SOP = 1
LBL = 2
LBH = 3
RUG = 4
ISOP = 5

def sop(mb_read: 0, mb_device: 0, mb_pc: 0, fb_read: 0, fb_device: 0,
        fb_pc: 0, sb_write: 0, sb_pc: 0)
  fb_read | (sb_write << 1) | (sb_pc << 2) | (fb_device << 4) |
    (fb_pc << 7) | (mb_read << 10) | (mb_pc << 11) | (mb_device << 13)
end

def rug(read, reg, mb_enable: false)
  (read ? 1 : 0) | (reg << 1) | (mb_enable ? 0x20 : 0)
end

# Words that touch each operation: load a register, the bypass from and
# to memory, transposers and pointers, a capture, an address formed and
# read back, error enables and a load from a suspect row.
WORDS = [
  word(LBL, 0x0100), word(LBH, 0x0000), word(RUG, rug(false, 0)),
  word(LBL, 0x8000), word(RUG, rug(false, 1)),
  word(LBL, 0x000d), word(RUG, rug(false, 4)),
  word(SOP, sop(mb_device: 1), 3),
  word(SOP, sop(mb_device: 3, mb_pc: 1), 4),
  word(SOP, sop(mb_read: 1, mb_device: 3), 5, write: true),
  word(SOP, sop(fb_device: 4, fb_pc: 1, sb_write: 1, sb_pc: 1)),
  word(SOP, sop(fb_read: 1, fb_device: 1)),
  word(RUG, rug(true, 7)), word(RUG, rug(true, 7)),
  word(RUG, rug(true, 3, mb_enable: true), 6, write: true),
  word(NOP, 0), word(ISOP, 0x31)
].join

# The FPUs' fields (design-fpu.md 6.1, 6.2), as tests/support/fpu_words.h
# encodes them. The WTL3132's static F 6:4 and Cwen- 7; its dynamic
# Aadd 23:19, Badd 18:14, Cadd 13:9, IOCt 6:5, Adst0 4, Adst1 3 and
# ABin 2:0.
W32_F_FADD = 3
W32_IO_FSTORE = 2
W32_IO_FLOAD = 3
W32_ABIN_B = 1
W32_ABIN_ZERO = 7
W32_DST_T1 = 2
W32_DST_NONE = 3
W32_MISC_FABS = 4

def w32_static(function, c_write)
  (function << 4) | (c_write ? 0 : 0x80)
end

def w32_dynamic(aadd: 0, badd: 0, cadd: 0, io: 0, dst: 0, abin: 0)
  (aadd << 19) | (badd << 14) | (cadd << 9) | (io << 5) |
    ((dst & 1) << 4) | (((dst >> 1) & 1) << 3) | abin
end

# The WTL3164's static FUNC 8:4 and ABIN 3, AAIN 2, MAIN 1, MBIN 0; its
# dynamic AADDR 23:19, EFADDR 18:14, CDADDR 13:9, BADDR 8:4, XCNT 3:0.
W64_F_FADDSUB = 4
W64_F_FDIV = 7
W64_F_CHAIN_ADD = 16
W64_F_MONADIC = 31
W64_G_STATUS_LOAD = 3
W64_X_STORE_HIGH = 2
W64_X_XREG_HIGH = 6
W64_X_REG_HIGH = 10

def w64_static(func, abin: false, aain: false, main: false, mbin: false)
  (func << 4) | (abin ? 8 : 0) | (aain ? 4 : 0) | (main ? 2 : 0) |
    (mbin ? 1 : 0)
end

# A MONADIC static naming status register n: n = 8 ABIN + 4 MBIN +
# 2 AAIN + MAIN.
def w64_status_static(n)
  w64_static(W64_F_MONADIC, abin: (n & 8) != 0, mbin: (n & 4) != 0,
                            aain: (n & 2) != 0, main: (n & 1) != 0)
end

def w64_dynamic(aaddr, efaddr, cdaddr, baddr, xcnt)
  (aaddr << 19) | (efaddr << 14) | (cdaddr << 9) | (baddr << 4) | xcnt
end

# A word with FPU fields beside a SPRINT operation.
def fpu_word(fp_instr, op = NOP, instr = 0, ld_stat: false, dynamic: false)
  fpu_fields(fp_instr, ld_stat: ld_stat, dynamic: dynamic) + word(op, instr)
end

def static_word(fp_instr, op = NOP, instr = 0)
  fpu_word(fp_instr, op, instr, ld_stat: true)
end

def dynamic_word(fp_instr, op = NOP, instr = 0)
  fpu_word(fp_instr, op, instr, dynamic: true)
end

def load_bypass(value)
  word(LBL, value & 0xffff) + word(LBH, value >> 16)
end

# The SOPs that drive the bypass on the float bus, that latch the bus
# into it, and that capture the status lines.
FB_READ_BYPASS = sop(fb_read: 1, fb_device: 1)
FB_WRITE_BYPASS = sop(fb_device: 1)
CAPTURE = sop(sb_write: 1)

W32_NOP = w32_dynamic(badd: W32_MISC_FABS, dst: W32_DST_NONE,
                      abin: W32_ABIN_ZERO)
W32_STORE_R6 = w32_dynamic(cadd: 6, io: W32_IO_FSTORE, dst: W32_DST_NONE,
                           abin: W32_ABIN_ZERO)

# tests/test_sprint_state.c's WTL3132 program from power-up: an fload of
# 1.0 into R5, R5 + R5 into R6 issued at w, an fstore of R6 formed at
# w + 1 and decided at w + 2, which leaves it at clock 9 with the
# W32_IN_FLIGHT state below.
W32_PROGRAM = [
  load_bypass(0x3f80_0000), static_word(w32_static(W32_F_FADD, false)),
  dynamic_word(w32_dynamic(cadd: 5, io: W32_IO_FLOAD, dst: W32_DST_NONE,
                           abin: W32_ABIN_ZERO), SOP, FB_READ_BYPASS),
  dynamic_word(W32_NOP), static_word(w32_static(W32_F_FADD, true)),
  dynamic_word(w32_dynamic(aadd: 5, badd: 5, cadd: 6, abin: W32_ABIN_B,
                           dst: W32_DST_T1)),
  dynamic_word(W32_STORE_R6), dynamic_word(W32_NOP)
].join

# Words that land what is in flight, store R6 again and latch the bus
# into the bypass, then capture the status lines.
W32_DRAIN = [
  dynamic_word(W32_NOP), dynamic_word(W32_NOP), dynamic_word(W32_STORE_R6),
  dynamic_word(W32_NOP, SOP, FB_WRITE_BYPASS), dynamic_word(W32_NOP),
  word(SOP, CAPTURE), word(RUG, rug(true, 3))
].join

W64_STATUS_LOAD = w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD, 0)

# tests/test_sprint_state.c's WTL3164 program from power-up: cold boot's
# status loads, R1 = 6.0 and R2 = 3.0, R1 / R2 issued at w and two
# chained multiply-adds at w + 2 and w + 3, the second beside a store of
# R1, which leaves it at clock 24 with the W64_IN_FLIGHT state below.
W64_PROGRAM = [
  load_bypass(0x48 << 24), static_word(w64_status_static(1)),
  dynamic_word(W64_STATUS_LOAD, SOP, FB_READ_BYPASS),
  load_bypass(0x01 << 24), static_word(w64_status_static(0)),
  dynamic_word(W64_STATUS_LOAD, SOP, FB_READ_BYPASS),
  load_bypass(0x28 << 24), static_word(w64_status_static(2)),
  dynamic_word(W64_STATUS_LOAD, SOP, FB_READ_BYPASS),
  load_bypass(0x40c0_0000), static_word(w64_static(W64_F_MONADIC)),
  dynamic_word(w64_dynamic(0, 1, 0, 0, W64_X_REG_HIGH), SOP, FB_READ_BYPASS),
  load_bypass(0x4040_0000),
  dynamic_word(w64_dynamic(0, 2, 0, 0, W64_X_XREG_HIGH), SOP,
               FB_READ_BYPASS),
  static_word(w64_static(W64_F_FDIV, main: true, mbin: true)),
  dynamic_word(w64_dynamic(1, 0, 3, 2, 0)),
  static_word(w64_static(W64_F_CHAIN_ADD, mbin: true)),
  dynamic_word(w64_dynamic(1, 0, 4, 2, 0)),
  dynamic_word(w64_dynamic(1, 1, 5, 2, W64_X_STORE_HIGH))
].join

# Words that land the chained sums, store the high half of R4, latch the
# bus into the bypass and capture the status lines.
W64_DRAIN = [
  dynamic_word(0), dynamic_word(0), dynamic_word(0),
  dynamic_word(w64_dynamic(0, 0, 4, 0, W64_X_STORE_HIGH)),
  dynamic_word(0, SOP, FB_WRITE_BYPASS), word(SOP, CAPTURE),
  word(RUG, rug(true, 3))
].join

# Cold boot's status loads, then 1.0 + 2^-30 in single precision, which
# is inexact: its INX accumulates in an SR3 no word loads, and the
# machine must still save and restore (the fuzzer's round trips).
W64_ACCUMULATED_SR3 = [
  load_bypass(0x48 << 24), static_word(w64_status_static(1)),
  dynamic_word(W64_STATUS_LOAD, SOP, FB_READ_BYPASS),
  load_bypass(0x01 << 24), static_word(w64_status_static(0)),
  dynamic_word(W64_STATUS_LOAD, SOP, FB_READ_BYPASS),
  load_bypass(0x3f80_0000), static_word(w64_static(W64_F_MONADIC)),
  dynamic_word(w64_dynamic(0, 1, 0, 0, W64_X_REG_HIGH), SOP, FB_READ_BYPASS),
  load_bypass(0x3080_0000),
  dynamic_word(w64_dynamic(0, 2, 0, 0, W64_X_REG_HIGH), SOP, FB_READ_BYPASS),
  static_word(w64_static(W64_F_FADDSUB, abin: true, aain: true)),
  dynamic_word(w64_dynamic(1, 0, 3, 2, 0)),
  dynamic_word(0), dynamic_word(0), dynamic_word(0)
].join

# The state each program leaves, as tests/test_sprint_state.c's
# round trip saves it on a 64-processor machine, with node 1's values
# changed: a section's written classes may hold any value.
W32_IN_FLIGHT = {
  controls: {
    0 => {
      settled: 9, last_word: 4, last_facts: 0x40,
      fpu: {
        static_latch: 0x30, dynamic_latch: 0x1001f,
        written: [0x120_0000_010b, 0],
        pending: { valid: true, clock: 8, static_field: 0x30,
                   dynamic_field: 0x1001f, bus: 2, unwritten: true,
                   finishing_writes: 0x09 },
        result: { 0 => { clock: 9, writes: 0x0b, reg: 6, temp: 1 },
                  1 => { clock: 10, writes: 0x09, reg: 6 } },
        drive: { 2 => { valid: true, clock: 8 } }
      }
    }
  },
  blocks: { 0 => [0x6020, 0, 0] },
  nodes: {
    0 => { bypass: 0x3f80_0000,
           fpu: { reg: { 5 => 0x3f80_0000 }, result: { 0 => 0x4000_0000 },
                  result_flags: { 1 => 3 } } },
    1 => { bypass: 0x3f80_0000,
           fpu: { reg: { 5 => 0xc049_0fdb }, treg: { 2 => 0x7f80_0000 },
                  flags: 4, result: { 0 => 0xc0c9_0fdb },
                  result_flags: { 0 => 1, 1 => 3 },
                  drive: { 2 => 0x7fc0_0000 } } }
  }
}.freeze

W64_IN_FLIGHT = {
  controls: {
    0 => {
      settled: 24, last_word: 19, last_facts: 0x40,
      fpu: {
        static_latch: 0x101, dynamic_latch: 0x84a22,
        code_reg: 0x202_1114_a120, fpex_clock: 23,
        written: [0x143, 0xfc0_0e10],
        result: { 0 => { clock: 24, writes: 0x917, reg: 4, dreg: 4, temp: 1 },
                  1 => { clock: 25, writes: 0x917, reg: 5, dreg: 5,
                         temp: 1 } },
        longop: { 0 => { clock: 30, writes: 0x914, dreg: 3 } },
        drive: { 0 => { valid: true, clock: 24 } }
      }
    }
  },
  blocks: { 0 => [0x6020, 0, 0] },
  nodes: {
    0 => { bypass: 0x4040_0000,
           fpu: { reg: { 1 => 0x40c0_0000_0000_0000,
                         2 => 0x4040_0000_0000_0000 },
                  xyt: { 0 => 0x4040_0000_0000_0000 },
                  sr: { 0 => 0x01, 1 => 0x48, 2 => 0x28 },
                  result_c: { 0 => 0x40c0_0000_0000_0000,
                              1 => 0x40c0_0000_0000_0000 },
                  result_d: { 0 => 0x4110_0000_0000_0000,
                              1 => 0x4110_0000_0000_0000 },
                  result_code: { 0 => 4, 1 => 4 },
                  longop: { 0 => 0x4000_0000_0000_0000 },
                  longop_code: { 0 => 4 }, drive: { 0 => 0x40c0_0000 } } },
    1 => { bypass: 0x4040_0000,
           fpu: { reg: { 1 => 0xfff0_0000_0000_0000,
                         2 => 0x8000_0000_0000_0000 },
                  xyt: { 0 => 0x8000_0000_0000_0000 },
                  sr: { 0 => 0x07, 1 => 0x48, 2 => 0xff },
                  result_c: { 1 => 0x7ff8_0000_0000_0000 },
                  result_d: { 0 => 0x0010_0000_0000_0000 },
                  result_exc: { 0 => 0x40, 1 => 0x01 },
                  result_code: { 0 => 0x13, 1 => 0x7f },
                  longop: { 0 => 0x7ff0_0000_0000_0000 },
                  longop_exc: { 0 => 0x08 }, longop_code: { 0 => 0x1a },
                  drive: { 0 => 0xffff_ffff } } }
  }
}.freeze

# A copy of an in-flight state with one change, made by the block.
def variant(state)
  copy = Marshal.load(Marshal.dump(state))
  yield copy
  copy
end

# Section 0's FPU control in a state.
def fpu_of(state)
  state[:controls][0][:fpu]
end

def w32_refusal(&change)
  seed(1, 5, 9, saved_form(1, 5, fpu: WTL3132,
                                 **variant(W32_IN_FLIGHT, &change)),
       W32_DRAIN, fpu: WTL3132)
end

def w64_refusal(&change)
  seed(1, 5, 24, saved_form(1, 5, fpu: WTL3164,
                                  **variant(W64_IN_FLIGHT, &change)),
       W64_DRAIN, fpu: WTL3164)
end

# A power-up WTL3132 at clock 0 with one control change.
def w32_power_up_refusal(fpu_control)
  seed(1, 5, 0, saved_form(1, 5, fpu: WTL3132,
                                 controls: { 0 => { fpu: fpu_control } }),
       W32_PROGRAM, fpu: WTL3132)
end

# A power-up WTL3164 at clock 0 with node 0's FPU fields changed.
def w64_power_up_refusal(node_fpu)
  seed(1, 5, 0, saved_form(1, 5, fpu: WTL3164,
                                 nodes: { 0 => { fpu: node_fpu } }),
       W64_PROGRAM, fpu: WTL3164)
end

# One seed for each relation of fpu_check_state(), named by it, each the
# valid in-flight state above with one change; the two relations a
# field's width already holds (the WTL3164's lines and stage codes, the
# pending bus note) have none.
FPU_REFUSALS = {
  "fpu-empty-stage-fields" =>
    w32_refusal { |s| fpu_of(s)[:result][2] = { reg: 3 } },
  "fpu-stage-window" => w32_refusal { |s| fpu_of(s)[:result][0][:clock] = 12 },
  "fpu-stage-position" =>
    w32_refusal do |s|
      fpu_of(s)[:result][2] = { clock: 10, writes: 1, reg: 7 }
    end,
  "fpu-stage-writes-beyond" =>
    w32_refusal { |s| fpu_of(s)[:result][0][:writes] |= 0x10 },
  "fpu-stage-register-unwritten" =>
    w32_refusal { |s| fpu_of(s)[:result][1][:writes] = 0x08 },
  "fpu-stage-temporary-unwritten" =>
    w32_refusal { |s| fpu_of(s)[:result][1][:temp] = 2 },
  "fpu-long-earlier-late" =>
    w64_refusal do |s|
      fpu_of(s)[:longop][1] = { clock: 40, writes: 0x914, dreg: 7 }
    end,
  "fpu-long-later-early" =>
    w64_refusal do |s|
      fpu_of(s)[:longop][1] = { clock: 24, writes: 0x914, dreg: 7 }
    end,
  "fpu-empty-drive-clock" =>
    w32_refusal { |s| fpu_of(s)[:drive][0] = { clock: 6 } },
  "fpu-drive-window" => w32_refusal { |s| fpu_of(s)[:drive][2][:clock] = 5 },
  "fpu-latch-unwritten" => w32_power_up_refusal(static_latch: 0x30),
  "w32-written-beyond" => w32_refusal { |s| fpu_of(s)[:written][1] = 1 },
  "w32-pending-at-power-up" =>
    w32_power_up_refusal(pending: { valid: true, static_field: 0x30 }),
  "w32-pending-clock" => w32_refusal { |s| fpu_of(s)[:pending][:clock] = 7 },
  "w32-pending-finishing-register" => w32_refusal do |s|
    fpu_of(s)[:pending][:finishing_writes] = 0x08
    fpu_of(s)[:pending][:finishing_reg] = 5
  end,
  "w32-mode-unwritten" => w32_refusal { |s| fpu_of(s)[:mode] = 1 },
  "w32-mode-clock" => w32_refusal { |s| fpu_of(s)[:mode_clock] = 3 },
  "w32-code-register" => w32_refusal { |s| fpu_of(s)[:code_reg] = 1 },
  "w32-code-clock" => w32_refusal { |s| fpu_of(s)[:code_clock] = 1 },
  "w32-fpex-clock" => w32_refusal { |s| fpu_of(s)[:fpex_clock] = 1 },
  "w32-temporary-zero" => w32_refusal { |s| fpu_of(s)[:result][0][:temp] = 0 },
  "w32-sticky" => w32_refusal { |s| fpu_of(s)[:result][1][:writes] = 0x81 },
  "w32-node-unwritten" =>
    w32_refusal { |s| s[:nodes][1][:fpu][:reg][7] = 1 },
  "w32-bank-unnamed" =>
    w32_refusal { |s| s[:nodes][0][:fpu][:operand] = { 3 => 0x3f80_0000 } },
  "w32-empty-result-slot" =>
    w32_refusal { |s| s[:nodes][0][:fpu][:result][2] = 1 },
  "w32-empty-drive-slot" =>
    w32_refusal { |s| s[:nodes][0][:fpu][:drive] = { 0 => 1 } },
  "w64-written-beyond" =>
    w64_refusal { |s| fpu_of(s)[:written][1] |= 1 << 28 },
  "w64-pending" =>
    w64_refusal { |s| fpu_of(s)[:pending] = { valid: true, clock: 23 } },
  "w64-mode-clock" => w64_refusal { |s| fpu_of(s)[:mode_clock] = 11 },
  "w64-code-clock" => w64_refusal { |s| fpu_of(s)[:code_clock] = 5 },
  "w64-fpex-clock" => w64_refusal { |s| fpu_of(s)[:fpex_clock] = 24 },
  "w64-code-register-unwritten" =>
    w64_refusal { |s| fpu_of(s)[:written][1] &= ~(1 << 22) },
  "w64-temporary" => w64_refusal { |s| fpu_of(s)[:result][0][:temp] = 3 },
  "w64-node-unwritten" =>
    w64_refusal { |s| s[:nodes][1][:fpu][:sr][5] = 1 },
  "w64-timing" => w64_refusal { |s| s[:nodes][0][:fpu][:sr][0] = 0x09 },
  "w64-empty-stage-slot" =>
    w64_refusal { |s| s[:nodes][0][:fpu][:result_c][2] = 1 },
  "w64-empty-drive-slot" =>
    w64_refusal { |s| s[:nodes][0][:fpu][:drive][1] = 1 },
  "w64-fpex-at-power-up" => w64_power_up_refusal(lines: 0x10)
}.freeze

IN_FLIGHT = {
  controls: {
    0 => { settled: 5, last_word: 5, last_facts: 0x40, ia_clock: 5 },
    1 => { settled: 5, last_word: 5, last_facts: 0x40, ia_clock: 5 }
  },
  blocks: { 0 => [0xffff_ffff_ffff_ffff, 0, (1 << 29) - 1] },
  nodes: {
    0 => { vp_base: 0x100, vp_size: 0x80000, vp_scratch: 0x77,
           config: 0x7097f, ptr: [1, 2, 3, 4], status_ptr: 12,
           ia_addr: 0x12345, ia_flags: 3, rows: [0xdeadbeef] },
    63 => { rows: Array.new(128) { |i| i * 0x01010101 },
            slices: Array.new(13, 0xffffffff), ia_addr: 0xfffff }
  }
}.freeze

# Section 0 with an address in flight at clock 5, section 1 settled at
# clock 7 with none: the sections' clocks differ.
UNEQUAL_CLOCKS = {
  controls: {
    0 => { settled: 5, last_word: 5, last_facts: 0x40, ia_clock: 5 },
    1 => { settled: 7 }
  },
  nodes: { 0 => { ia_addr: 0x00321 } }
}.freeze

# Words that clock one section and then the other, with clocked restores
# in mid-run that take each section's count back and forward.
CLOCKING = [
  word(LBL, 0x0123, clocked: 1), word(RUG, rug(false, 7), clocked: 1),
  word(SOP, sop(fb_read: 1, fb_device: 1), clocked: 1),
  word(NOP, 0, clocked: 2), word(RUG, rug(true, 7), clocked: 2),
  restore(0, -1), restore(1, -3), word(RUG, rug(true, 7), clocked: 1),
  restore(0, 2), word(RUG, rug(true, 7)), restore(1, 0),
  word(SOP, sop(fb_read: 1, fb_device: 1)), restore(3, 1),
  word(NOP, 0, clocked: 0xa), word(RUG, rug(true, 7), clocked: 4)
].join

POWER_UP_32 = saved_form(1, 0)

SEEDS = {
  "v2-32-power-up" => seed(1, 0, 0, POWER_UP_32, WORDS),
  "v1-96-power-up" => seed(0, 1, 0, saved_form(0, 1), WORDS),
  "v2-1024-power-up" => seed(1, 2, 0, saved_form(1, 2), WORDS),
  "v2-2048-in-flight" => seed(1, 3, 5, saved_form(1, 3, **IN_FLIGHT),
                              CLOCKING + WORDS),
  "v2-2048-unequal-clocks" => seed(1, 3, 5,
                                   saved_form(1, 3, **UNEQUAL_CLOCKS),
                                   CLOCKING, offsets: [0, 2]),
  "v1-4096-two-sections" => seed(0, 6, 0, saved_form(0, 6),
                                 CLOCKING + WORDS),
  "v2-4096-four-sections" => seed(1, 7, 9, saved_form(1, 7, controls: {
    0 => { settled: 9 }, 1 => { settled: 10 }, 2 => { settled: 11 },
    3 => { settled: 12 }
  }), CLOCKING, offsets: [0, 1, 2, 3]),
  "another-version" => seed(0, 0, 0, POWER_UP_32),
  "another-clock" => seed(1, 0, 1, POWER_UP_32),
  "truncated" => seed(1, 0, 0, POWER_UP_32[0, 187]),
  "trailing-byte" => seed(1, 0, 0, "#{POWER_UP_32}\0".b),
  "landing-passed" => seed(1, 0, 4, saved_form(1, 0, controls: {
    0 => { settled: 4, ia_clock: 3 }
  })),
  "written-beyond" => seed(1, 0, 0, saved_form(1, 0, blocks: {
    0 => [0, 0, 1 << 29]
  })),
  "test-mode" => seed(1, 0, 0, saved_form(1, 0, nodes: {
    0 => { config: 0x200 }
  })),
  "reserved-size" => seed(1, 0, 0, saved_form(1, 0, nodes: {
    0 => { config: 0x180 }
  })),
  "pointer-d-version-1" => seed(0, 0, 0, saved_form(0, 0, nodes: {
    0 => { ptr: [0, 0, 0, 1] }
  })),
  "w32-64-program" => seed(1, 5, 0, saved_form(1, 5, fpu: WTL3132),
                           W32_PROGRAM + W32_DRAIN, fpu: WTL3132),
  "w64-64-program" => seed(1, 5, 0, saved_form(1, 5, fpu: WTL3164),
                           W64_PROGRAM + W64_DRAIN, fpu: WTL3164),
  "w64-64-accumulated-sr3" => seed(1, 5, 0, saved_form(1, 5, fpu: WTL3164),
                                   W64_ACCUMULATED_SR3, fpu: WTL3164),
  "w32-64-in-flight" => seed(1, 5, 9, saved_form(1, 5, fpu: WTL3132,
                                                       **W32_IN_FLIGHT),
                             W32_DRAIN + W32_PROGRAM, fpu: WTL3132),
  "w64-64-in-flight" => seed(1, 5, 24, saved_form(1, 5, fpu: WTL3164,
                                                        **W64_IN_FLIGHT),
                             W64_DRAIN + W64_PROGRAM, fpu: WTL3164),
  "w32-v1-4096-two-sections" => seed(0, 6, 0,
                                     saved_form(0, 6, fpu: WTL3132),
                                     W32_PROGRAM + CLOCKING, fpu: WTL3132),
  # The largest form: 4,096 processors in four sections with WTL3164s.
  "w64-4096-four-sections" => seed(1, 7, 0,
                                   saved_form(1, 7, fpu: WTL3164),
                                   W64_PROGRAM + CLOCKING, fpu: WTL3164),
  # A form that names WTL3132s on a machine without FPUs, and one
  # without that holds FPU control.
  "fpu-mismatch" => seed(1, 5, 0, saved_form(1, 5).dup.tap { |form|
    form.setbyte(1, WTL3132)
  }),
  "no-fpu-finishing" => seed(1, 0, 0, saved_form(1, 0, controls: {
    0 => { fpu: { pending: { finishing_writes: 0x01, finishing_reg: 5 } } }
  }))
}.merge(FPU_REFUSALS).freeze

dir = File.join(ARGV.fetch(0, File.join(__dir__, "corpus")), "sprint")
FileUtils.mkdir_p(dir)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(dir, "#{name}.bin"), bytes)
end

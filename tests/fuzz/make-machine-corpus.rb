#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpus of tests/fuzz/fuzz_machine.c into machine/
# under the corpus directory.
#
# A seed is a 10-byte header, raw control-store words for the raw
# program, and 8-byte steps, in the layout fuzz_machine.c's header
# comment gives, scripted to reach one area of the machine: the copy
# loop's traffic, posted and synchronous, a core that pops nothing,
# random loops with long runs for idle skipping, hostile register
# writes, random raw words, and the budget's stop; and on machines of
# two and four sequencers, a gang's traffic across regroupings, a
# regrouping that joins cores out of step, random R0 values, cores
# started apart with host 0 moving among them, and raw words of each
# core's own.
#
# The quiet-loop seeds (option bit 0) run loops of
# seq_loops_quiet_program() (tests/support/seq_loops.c) over memory
# that holds zero, for active skipping: the scan's shape (count up,
# LOADB and LOADA of the counted row, a STORE of flag 7 to a fixed row,
# the global line saved, the jump back) and a loop counting down on one
# sequencer, the scan's shape on a gang of two, each core its own copy
# (option bit 1), and on a gang of four from core 0's words; each with
# option bit 7, so the corpus replay requires an active period applied:
# so do loops of each core's own on two sequencers started apart, with
# host 0 moving between them and resets.
#
#     ruby tests/fuzz/make-machine-corpus.rb [corpus-directory]
#
# The corpus directory defaults to tests/fuzz/corpus.

require "fileutils"

# Header byte 0: the program in bits 1:0.
COPY = 0
SELF_LOOP = 1
LOOPS = 2
RAW = 3
POSTING_PAIR = 0x04

# The machine in bits 5:3: its index in cm2_partitions[]
# (src/core/machine_sizes.h).
MACHINE = {
  "8192/1" => 0, "16384/1" => 1, "16384/2" => 2, "32768/2" => 3,
  "32768/4" => 4, "65536/4" => 5
}.freeze

# The bring-up in bits 7:6, in fuzz_machine.c's order.
BRING_UP = { shared: 0, each: 1, apart: 2 }.freeze

# Header byte 9, the options.
QUIET_LOOPS = 0x01
SAME_LOOPS = 0x02
MUST_SKIP = 0x80

# The quiet loops' draws: a seed of n times this constant draws the n-th
# of the loops the comment above names (checked by replaying them, and
# by the shapes seq_loops_quiet_program() draws): 13 the scan's shape,
# 4 a loop counting down, 6 two loops of their own on two cores, 10 a
# loop with a LOADI.
DRAW = 0x9e37_79b1

# Step kinds.
PUSH = 0
POP = 1
HSTAT = 2
CSR = 3
WRITE = 4
RUN = 5
STEP = 6
READ = 7
REGROUP = 8

# The registers WRITE and READ pick from, in fuzz_machine.c's order.
REGISTER = {
  csr: 0, hstat: 1, r0: 2, ucsr0: 3, ucsr1: 4, uccsa: 5, uccsd: 6, fifo: 7
}.freeze

# The loader's UCSR0 values (tests/support/machine_drive.c).
RESET_LOW = 0x1ce
RESET_HIGH = 0x1cf
HALTED = 0x1c8
RUNNING = 0x1c1

def header(program, seed: 1, machine: "8192/1", bring_up: :shared,
           options: 0)
  byte = program | (MACHINE.fetch(machine) << 3) |
         (BRING_UP.fetch(bring_up) << 6)
  [byte].pack("C") + [seed].pack("Q<") + [options].pack("C")
end

# A quiet-loop seed's header: the loops of draw replace the program.
def quiet(draw, options: 0, machine: "8192/1", bring_up: :shared)
  header(SELF_LOOP, seed: draw * DRAW, machine: machine, bring_up: bring_up,
                    options: QUIET_LOOPS | options)
end

# One step: kind, a 24-bit amount, a 32-bit value.
def step(kind, amount: 0, value: 0, register: nil)
  amount = REGISTER.fetch(register) if register
  [kind, amount & 0xff, (amount >> 8) & 0xff, (amount >> 16) & 0xff,
   value].pack("C4L<")
end

def pulse(final)
  [RESET_LOW, RESET_HIGH, RESET_LOW, final].map do |value|
    step(WRITE, register: :ucsr0, value: value)
  end.join
end

# A regrouping that parks the sequencers of the mask, the others joined
# in host 0's write group.
def regroup(parked, amount: 0)
  step(REGROUP, amount: amount, value: parked)
end

# A fixed xorshift so the raw words are the same on every run.
def xorshift(seed)
  state = seed
  lambda do
    state ^= (state << 13) & 0xffff_ffff_ffff_ffff
    state ^= state >> 7
    state ^= (state << 17) & 0xffff_ffff_ffff_ffff
    state & 0xffff_ffff
  end
end

# count raw words, the i-th at address i % per_core of core i / per_core.
def raw_words(count, seed, per_core: count)
  next_word = xorshift(seed)
  [count].pack("C") + Array.new(count) do |i|
    [i / per_core, i % per_core].pack("CS<") +
      Array.new(4) { next_word.call }.pack("L<4")
  end.join
end

SEEDS = {
  "empty.bin" => "",
  "copy-traffic.bin" =>
    header(COPY | POSTING_PAIR) +
    [step(PUSH, value: 0x11111111), step(RUN, amount: 2000),
     step(POP), step(PUSH, amount: 700, value: 0x22222222),
     step(PUSH, amount: 0, value: 0x33333333), step(HSTAT, amount: 150),
     step(STEP, amount: 40), step(POP, amount: 900), step(POP),
     step(CSR), step(RUN, amount: 30_000), step(POP)].join,
  "copy-resets.bin" =>
    header(COPY | POSTING_PAIR) +
    [step(PUSH, value: 1), pulse(HALTED), step(PUSH, value: 2),
     step(HSTAT), pulse(RUNNING), step(RUN, amount: 5000), step(POP),
     step(POP)].join,
  "self-loop-pushes.bin" =>
    header(SELF_LOOP | POSTING_PAIR) +
    Array.new(40) { |i| step(PUSH, amount: i * 37, value: i) }.join +
    step(RUN, amount: 100_000) + step(HSTAT),
  # Random loops over long runs: seed 36's loops are idle-skipped, and
  # seed 2's skipped actively (checked by replaying them).
  "loops-long-runs.bin" =>
    header(LOOPS, seed: 36) +
    [step(RUN, amount: 400_000), step(STEP, amount: 200),
     step(READ, register: :ucsr0), step(RUN, amount: 1_000_000),
     step(STEP, amount: 7), step(RUN, amount: 3_000_000)].join,
  "loops-other-seed.bin" =>
    header(LOOPS, seed: 2) +
    [step(RUN, amount: 250_000), step(PUSH, value: 5),
     step(RUN, amount: 250_000), step(POP)].join,
  "register-writes.bin" =>
    header(COPY | POSTING_PAIR) +
    [step(WRITE, register: :r0, value: 0x0000_0004), step(PUSH, value: 9),
     step(WRITE, register: :r0, value: 0), step(PUSH, value: 10),
     step(WRITE, register: :uccsa, value: 1),
     step(WRITE, register: :uccsd, value: 0xdead_beef),
     step(WRITE, register: :ucsr1, value: 0xffff_ffff),
     step(WRITE, register: :csr, value: 0), step(PUSH, value: 11),
     step(POP), step(RUN, amount: 20_000)].join,
  "raw-words.bin" =>
    header(RAW) + raw_words(8, 0x9e37_79b9_7f4a_7c15) +
    [step(RUN, amount: 50_000), step(PUSH, value: 3), step(STEP, amount: 30),
     step(POP), step(HSTAT)].join,
  "budget-stop.bin" =>
    header(SELF_LOOP) +
    Array.new(4) { step(RUN, amount: 0xff_ffff) }.join + step(HSTAT),
  # A gang of two copying: split while no word moves and rejoined in
  # step; then each core alone in turn, one halted while the other runs,
  # and pushes that reach one member only.
  "gang2-copy-regroup.bin" =>
    header(COPY | POSTING_PAIR, machine: "16384/2", bring_up: :each) +
    [step(PUSH, value: 0x0a0a0a0a), step(RUN, amount: 3000), step(POP),
     regroup(0b10, amount: 200), step(RUN, amount: 2000), step(HSTAT),
     step(CSR), regroup(0), step(PUSH, value: 0x0b0b0b0b),
     step(RUN, amount: 3000), step(POP), regroup(0b01), pulse(HALTED),
     step(RUN, amount: 3000), step(PUSH, value: 0x0c0c0c0c),
     regroup(0b10), step(PUSH, value: 0x0d0d0d0d),
     step(RUN, amount: 4000), step(POP)].join,
  # A gang of four whose rejoin joins cores out of step: gang-skew.
  "gang4-skew.bin" =>
    header(SELF_LOOP | POSTING_PAIR, machine: "32768/4", bring_up: :each) +
    [step(PUSH, value: 1), regroup(0b0110), step(PUSH, value: 2),
     step(STEP, amount: 20), regroup(0), step(PUSH, value: 3),
     step(HSTAT)].join,
  # Random R0 values on a gang of two: hosts, disable bits and read
  # ports the Nexus derives routes from.
  "gang2-random-r0.bin" =>
    header(COPY, machine: "32768/2", bring_up: :shared) +
    [step(PUSH, value: 7), step(WRITE, register: :r0, value: 0x2492_4925),
     step(PUSH, value: 8), step(RUN, amount: 5000),
     step(WRITE, register: :r0, value: 0x6000_0b6d),
     step(READ, register: :fifo), step(HSTAT),
     step(WRITE, register: :r0, value: 0xffff_ffff),
     step(PUSH, value: 9), step(RUN, amount: 5000), step(POP)].join,
  # The 65,536-processor machine with random loops apart: host 0 moves
  # from core to core, halting and starting each alone.
  "gang64-loops-apart.bin" =>
    header(LOOPS, seed: 0x64_4b, machine: "65536/4", bring_up: :apart) +
    [step(RUN, amount: 200_000), regroup(0b1101), pulse(HALTED),
     step(RUN, amount: 100_000), regroup(0b1011), step(PUSH, value: 4),
     step(STEP, amount: 50), regroup(0b1110), pulse(RUNNING),
     step(RUN, amount: 300_000), step(READ, register: :ucsr0)].join,
  # Raw words of each core's own on a gang of four, started apart.
  "gang4-raw-apart.bin" =>
    header(RAW | POSTING_PAIR, machine: "32768/4", bring_up: :apart) +
    raw_words(16, 0x5151_7e7e_0a0b_0c0d, per_core: 4) +
    [step(RUN, amount: 20_000), regroup(0b0111), step(PUSH, value: 6),
     step(STEP, amount: 40), regroup(0), step(POP), step(HSTAT)].join,
  "quiet-scan-shape.bin" =>
    quiet(13, options: MUST_SKIP) +
    [step(RUN, amount: 2_000_000), step(HSTAT), step(RUN, amount: 3_000_000),
     step(READ, register: :ucsr0), step(STEP, amount: 13),
     step(RUN, amount: 1_000_000)].join,
  "quiet-count-down.bin" =>
    quiet(4, options: MUST_SKIP) +
    [step(RUN, amount: 1_500_000), step(CSR), step(RUN, amount: 1_500_000)]
    .join,
  "quiet-gang2-same.bin" =>
    quiet(13, options: SAME_LOOPS | MUST_SKIP, machine: "16384/2",
              bring_up: :each) +
    [step(RUN, amount: 2_000_000), step(HSTAT),
     step(RUN, amount: 2_000_000)].join,
  "quiet-gang4-shared.bin" =>
    quiet(13, options: MUST_SKIP, machine: "32768/4") +
    [step(RUN, amount: 1_000_000), step(READ, register: :ucsr0),
     step(RUN, amount: 1_000_000)].join,
  "quiet-apart-traffic.bin" =>
    quiet(6, options: MUST_SKIP, machine: "16384/2", bring_up: :apart) +
    [step(RUN, amount: 500_000), regroup(0b10), pulse(HALTED),
     step(RUN, amount: 300_000), regroup(0b01), step(STEP, amount: 30),
     pulse(RUNNING), step(RUN, amount: 500_000), regroup(0),
     step(HSTAT)].join
}.freeze

directory = File.join(ARGV.fetch(0, File.join(__dir__, "corpus")), "machine")
FileUtils.mkdir_p(directory)
SEEDS.each do |name, bytes|
  File.binwrite(File.join(directory, name), bytes)
end

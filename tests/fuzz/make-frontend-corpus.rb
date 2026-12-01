#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Writes the seed corpora of the front-end fuzz targets:
#
#   tests/fuzz/corpus/felink/     control block + the program's bytes +
#                                 QEMU's frames, for tests/fuzz/fuzz_felink.c
#   tests/fuzz/corpus/recording/  recordings, for tests/fuzz/fuzz_recording.c
#
# Each felink seed is a session the target's launch accepts (or a refusal,
# or a malformed stream), scripted to reach one path of the session and
# the funnel. Each recording seed is a run of the recording target's stub
# machine (four units, credit 4, posted writes accepted, no stall, no bus
# error, no stop, no interrupt): every reply in it is the one that stub
# gives, so the seeds marked "replays" replay with no divergence and the
# fuzzer starts from inside the record loop. The frame and record layouts
# are those of src/felink/codec.c and src/frontend/recording.c.
#
#     ruby tests/fuzz/make-frontend-corpus.rb [output-directory]
#
# The output directory defaults to tests/fuzz/corpus.

require "digest"
require "fileutils"

# felink frame types, flags, kinds and statuses.
HELLO = 0x01
ACCESS = 0x02
YIELD = 0x03
DETACH = 0x04
BYE = 0x05
POSTED = 0x01
PAUSABLE = 0x04
RESUME = 0x08
READ = 1
WRITE = 2
IACK = 3
RESET = 4
OK = 0
PASS = 3
# A budget limit left unset (include/cm2/budget.h, CM2_BUDGET_UNLIMITED).
NO_LIMIT = 2**64 - 1

# The fuzz target's launch.
BASE = 0x800000
UNIT_BYTES = 0x10000
AM_MASK = (1 << 0x39) | (1 << 0x3d)
AM = 0x3d
QUANTUM_NS = 1_000_000
BUS_TIMEOUT_NS = 204_800
START_NS = 5000
# The front end's instruction time, which the seeds' HELLOs report and
# their recordings' headers hold, a sample rate. The launch takes any
# value.
INSTRUCTION_NS = 64
LATE_NS = 2**62 - 1
FIFO = 0x4000

# The identity the recording seeds name, and the fixed identity of
# tests/fuzz/fuzz_recording.c's third replay: the canonical text of the
# first machine (tests/data/cm2-8k.conf) and its hash, cost model 1 and an
# initial FEBI EEPROM digest of 0xee bytes.
CONFIG_TEXT = <<~TEXT
  model cm-2
  clock-hz 7000000
  processors 8192
  sequencers 1
  memory-bits 65536
  chip beta
  sprint version-1
  fpu none
  io none
  microcontroller rev-4
  nexus rev-3
  febi sun-vme-rev-2
  febi-units 1
  febi-vme-base 8388608
  febi-vme-am 61
TEXT
# Another machine, the first with two sequencers, for the refusal of
# another configuration.
OTHER_CONFIG_TEXT = CONFIG_TEXT.sub("processors 8192\nsequencers 1\n",
                                    "processors 16384\nsequencers 2\n")
COST_MODEL = 1
EEPROM_SHA256 = "\xee".b * 32

# One felink session from QEMU's side: frames with consecutive sequence
# numbers.
class Session
  attr_reader :bytes

  def initialize
    @bytes = +"".b
    @seq = 0
  end

  def frame(type, flags, payload)
    @seq += 1
    @bytes << ["VMER", type, flags, 16 + payload.bytesize, @seq].pack("a4CCvQ<")
    @bytes << payload
    self
  end

  def hello(units: 2, major: 1, minor: 1, instruction: INSTRUCTION_NS,
            timeout: BUS_TIMEOUT_NS, start: START_NS, flags: 0)
    payload = [major, minor, instruction, AM_MASK, BASE, units * UNIT_BYTES,
               timeout, QUANTUM_NS, start, "QEMU seed"].
      pack("vvVQ<VVQ<Q<Q<a48")
    frame(HELLO, flags, payload)
  end

  def access(kind, stamp, address: 0, width: 4, data: 0, level: 0,
             posted: false)
    am = [READ, WRITE].include?(kind) ? AM : 0
    payload = [stamp, kind, width, am, level, address, data, 0].
      pack("Q<CCCCVVV")
    frame(ACCESS, posted ? POSTED : 0, payload)
  end

  def read(stamp, address, width: 4) = access(READ, stamp, address:, width:)

  def write(stamp, address, data, width: 4, posted: false)
    access(WRITE, stamp, address:, width:, data:, posted:)
  end

  def reset(stamp) = access(RESET, stamp, width: 0)
  def iack(stamp, level) = access(IACK, stamp, width: 1, level:)
  def yield_(stamp) = frame(YIELD, PAUSABLE, [stamp].pack("Q<"))
  def detach(stamp, reason) = frame(DETACH, 0, [stamp, reason, ""].pack("Q<Ca7"))
  def bye(final) = frame(BYE, 0, [final].pack("Q<"))
  def raw(bytes) = (@bytes << bytes.b; self)
  def skip_seq = (@seq += 1; self)
end

# The 20-byte control block of tests/fuzz/fuzz_felink.c, followed by the
# program's bytes.
def control(units: 2, posting: true, accept: true, end_at: nil,
            record: true, credit: 4, stall: 0xff, berr: 0xff, levels: 0,
            vector: 0, stop: 0xffff_ffff, stall_ns: 0, allowance: 0,
            program: "", close_program: false, report_units: 0)
  flags = (posting ? 1 : 0) | (accept ? 2 : 0) | (end_at ? 4 : 0) |
          (record ? 8 : 0) | (close_program ? 0x10 : 0)
  [units - 1, flags, credit, stall, berr, levels, vector, stop,
   stall_ns / 16, end_at || 0, allowance, program.bytesize, report_units, 0].
    pack("CCvCCCCVvCCvCC") + program.b
end

def felink_seeds
  t = START_NS
  unit1 = BASE + UNIT_BYTES
  {
    "exit" => [control, Session.new.hello.reset(t).write(t + 10, unit1 + 0x800, 0x12345678).
      read(t + 20, unit1 + 0x800).read(t + 30, unit1 + 0x802, width: 2).
      yield_(t + 30 + QUANTUM_NS).bye(t + 30 + QUANTUM_NS)],
    "posted" => [control(credit: 2), Session.new.hello.reset(t).
      write(t + 10, BASE + FIFO, 1, posted: true).write(t + 20, unit1 + FIFO, 2, posted: true).
      yield_(t + QUANTUM_NS).bye(t + QUANTUM_NS)],
    "posted-refused" => [control(accept: false), Session.new.hello.reset(t).
      write(t + 10, BASE + FIFO, 1, posted: true).write(t + 20, BASE + FIFO, 2, posted: true).
      read(t + 30, BASE).bye(t + 30)],
    "posted-sync" => [control(posting: false), Session.new.hello.reset(t).
      write(t + 10, BASE + FIFO, 1, posted: true).yield_(t + QUANTUM_NS).bye(t + QUANTUM_NS)],
    "stall-timeout" => [control(stall: 1, stall_ns: 300_000), Session.new.hello.reset(t).
      read(t + 10, BASE + 0x400).write(t + 20 + BUS_TIMEOUT_NS, BASE + 0x404, 9).
      bye(t + 20 + 2 * BUS_TIMEOUT_NS)],
    "stall-short" => [control(stall: 1, stall_ns: 1600), Session.new.hello.reset(t).
      read(t + 10, BASE + 0x400).bye(t + 1610)],
    "berr" => [control(berr: 2), Session.new.hello.reset(t).read(t + 10, BASE + 0x800).
      bye(t + 10)],
    "stop" => [control(stop: t + 100), Session.new.hello.reset(t).read(t + 50, BASE).
      read(t + 100, BASE).bye(t + 200)],
    "end" => [control(end_at: 1), Session.new.hello.reset(t).
      read(t + 10, BASE).iack(t + 20, 3).bye(t + 30)],
    "end-before-hello" => [control(program: "end\n"), Session.new.hello.reset(t).bye(t)],
    "misplaced-request" => [control(program: "pause\n"), Session.new.hello.reset(t).bye(t)],
    "malformed-request" => [control(program: "end now\n"), Session.new.hello.reset(t).bye(t)],
    "program-closed" => [control(close_program: true), Session.new.hello.reset(t).bye(t)],
    "time-reports" => [control(report_units: 15), Session.new.hello.reset(t).
      yield_(t + QUANTUM_NS).yield_(t + 2 * QUANTUM_NS).yield_(t + 3 * QUANTUM_NS).
      bye(t + 3 * QUANTUM_NS)],
    "iack" => [control(levels: 0x08, vector: 0x42), Session.new.hello.reset(t).
      iack(t + 10, 4).iack(t + 20, 2).bye(t + 20)],
    # Too small for the header and the two records kept ahead: the
    # recording stays empty.
    "trace-allowance-header" => [control(allowance: 10), Session.new.hello.reset(t).
      bye(t)],
    "trace-allowance" => [control(allowance: 12), Session.new.hello.reset(t).
      read(t + 10, BASE).bye(t + 20)],
    # DETACH carries the stamp of the request whose reply it rejects;
    # another stamp is a breach.
    "detach" => [control, Session.new.hello.reset(t).detach(t, 3).bye(t + 5_000_000)],
    "detach-wrong-stamp" => [control, Session.new.hello.reset(t).detach(t + 10, 3).
      bye(t + 5_000_000)],
    "lost" => [control, Session.new.hello.reset(t).read(t + 10, BASE)],
    "four-units" => [control(units: 4), Session.new.hello(units: 4).reset(t).
      write(t + 10, BASE + 3 * UNIT_BYTES + 0xfffc, 7).bye(t + 10)],
    "minor-0" => [control, Session.new.hello(minor: 0).reset(t).yield_(t + QUANTUM_NS).bye(t + QUANTUM_NS)],
    "refused-major" => [control, Session.new.hello(major: 2)],
    "instruction-32" => [control, Session.new.hello(instruction: 32).bye(t)],
    "uncounted-instructions" => [control, Session.new.hello(instruction: 0).bye(t)],
    "refused-timer" => [control, Session.new.hello(timeout: 1_000_000)],
    "refused-resume" => [control, Session.new.hello(flags: RESUME)],
    "malformed" => [control, Session.new.hello.reset(t).raw("VMEX" + "\0" * 20)],
    "sequence-gap" => [control, Session.new.hello.skip_seq.reset(t)],
    "outside-window" => [control, Session.new.hello.reset(t).read(t + 10, BASE - 4)],
    "no-hello" => [control, Session.new.reset(t)],
    # A stream at the end of the protocol's time range, whose BYE at 2^62
    # is malformed; and a HELLO that starts at 2^62, which is.
    "time-limit" => [control, Session.new.hello(start: LATE_NS).reset(LATE_NS).bye(LATE_NS + 1)],
    "hello-past-limit" => [control, Session.new.hello(start: LATE_NS + 1)],
    "first-frame-write" => [control, Session.new.hello.write(t, BASE, 1).bye(t)],
    "posted-narrow" => [control, Session.new.hello.reset(t).
      write(t + 10, BASE + FIFO, 1, width: 2, posted: true).read(t + 20, BASE).bye(t + 20)],
    "detach-after-stall" => [control(stall: 0, stall_ns: 1000), Session.new.hello.reset(t).
      read(t + 10, BASE).detach(t + 10, 3).bye(t + 10)],
    "empty" => [control, Session.new]
  }.transform_values { |c, s| c + s.bytes }
end

# A recording of a run on the recording target's stub, record by record.
class Recording
  attr_reader :records

  def initialize(version: 3, instruction: INSTRUCTION_NS, snapshot: "\0" * 32,
                 config: CONFIG_TEXT, cost_model: COST_MODEL,
                 eeprom: EEPROM_SHA256)
    @version = version
    @instruction = instruction
    @snapshot = snapshot
    @config = config
    @cost_model = cost_model
    @eeprom = eeprom
    @records = []
  end

  # The 1,248-byte header of format version 3: the configuration hash,
  # the cost model, the full-system route with posting, felink 1.1, the
  # strict switch off and the reserved byte, the instruction time at
  # offset 60, the rest of the stream, the version string, the initial
  # EEPROM digest, the starting snapshot, no budget limit on any of the
  # three resources, and the canonical configuration text the hash
  # names. By default the identity is the fixed one the target's third
  # replay expects, and the other two expect whatever the header names.
  # A header given version 2 and an instruction time of 0 is laid out as
  # format version 2 was, whose bytes 60 to 63 were reserved zeros.
  def header
    [
      "CM2FREC\0", @version, 1248, Digest::SHA256.digest(@config),
      @cost_model, 1, 1, 1, 1, "", @instruction, START_NS, QUANTUM_NS,
      BUS_TIMEOUT_NS, "QEMU seed", @eeprom, @snapshot, *[NO_LIMIT] * 3, @config
    ].pack("a8VVa32VCCvva2VQ<Q<Q<a48a32a32Q<Q<Q<a1024")
  end

  # A header that says it is of the old format version 1: the magic,
  # version 1 and its header size, 256, and zero bytes, which replay never
  # reads past the version.
  def version_1_header
    ["CM2FREC\0", 1, 256, ""].pack("a8VVa240")
  end

  def access(kind, stamp, unit: 0, offset: 0, width: 4, data: 0, level: 0,
             posted: false)
    @records << [1, posted ? 1 : 0, kind, width, unit, level, 0, offset, data,
                 stamp, 0].pack("CCCCCCvVVQ<Q<")
    self
  end

  def reply(completion, data: 0, status: OK, levels: 0, credit: 4)
    @records << [2, 0, status, levels, 0, data, credit, completion, 0].
      pack("CCCCVVVQ<Q<")
    self
  end

  def yield_(stamp, pausable: false)
    @records << [3, pausable ? 2 : 0, 0, 0, stamp, 0, 0].pack("CCvVQ<Q<Q<")
    self
  end

  def end_(why, time, stop: 0, records: @records.size)
    @records << [4, why, 0, stop, records, time, 0].pack("CCvVQ<Q<Q<")
    self
  end

  def bytes = header + @records.join
  def version_1_bytes = version_1_header + @records.join
end

# Every kind of record: a reset, a write and reads back, a yield, a posted
# write and a read of it, and an acknowledge nobody claims. No END.
def full_run
  t = START_NS
  q = QUANTUM_NS
  Recording.new.
    access(RESET, t, width: 0).reply(t).
    access(WRITE, t + 100, unit: 1, offset: 0x800, data: 0x12345678).reply(t + 100).
    access(READ, t + 200, unit: 1, offset: 0x800).reply(t + 200, data: 0x12345678).
    access(READ, t + 300, unit: 1, offset: 0x802, width: 2).reply(t + 300, data: 0x5678).
    yield_(t + 300 + q).reply(t + 300 + q).
    access(WRITE, t + 300 + q, unit: 2, offset: FIFO, data: 7, posted: true).
    access(READ, t + 400 + q, unit: 2, offset: FIFO).reply(t + 400 + q, data: 7).
    access(IACK, t + 500 + q, width: 1, level: 5).reply(t + 500 + q, status: PASS)
end

# A reset and 300 yields: longer than some hosts' pipe buffers.
def long_run
  run = Recording.new.access(RESET, START_NS, width: 0).reply(START_NS)
  stamp = START_NS
  300.times do
    stamp += QUANTUM_NS
    run.yield_(stamp).reply(stamp)
  end
  run.end_(1, stamp)
end

# The first four and "long" replay with no divergence; the rest fail one
# way each.
def recording_seeds
  t = START_NS
  end_time = t + 600 + QUANTUM_NS
  diverged = full_run
  diverged.records[5] = Recording.new.reply(t + 200, data: 0x12345679).records.first
  {
    "exit" => full_run.end_(1, end_time).bytes,
    "exit-at-start" => Recording.new.end_(1, t).bytes,
    "detached" => Recording.new.access(RESET, t, width: 0).reply(t).end_(4, t + 50).bytes,
    "lost" => Recording.new.access(RESET, t, width: 0).reply(t).end_(6, t).bytes,
    "truncated" => full_run.bytes,
    "diverged" => diverged.end_(1, end_time).bytes,
    "unexpected-stop" => Recording.new.access(RESET, t, width: 0).reply(t).
      end_(2, t, stop: 1).bytes,
    "version-1" => Recording.new.end_(1, t).version_1_bytes,
    "version-2" => Recording.new(version: 2, instruction: 0).end_(1, t).bytes,
    "other-config" => Recording.new(config: OTHER_CONFIG_TEXT).end_(1, t).bytes,
    "other-cost-model" => Recording.new(cost_model: 2).end_(1, t).bytes,
    "other-eeprom" => Recording.new(eeprom: "\xef".b * 32).end_(1, t).bytes,
    "snapshot" => Recording.new(snapshot: "\x5a" * 32).end_(1, t).bytes,
    "breach" => Recording.new.access(READ, t - 1, offset: 0x800).end_(3, t - 1).bytes,
    "end-count" => Recording.new.access(RESET, t, width: 0).reply(t).end_(1, t, records: 3).bytes,
    "end-time" => Recording.new.access(RESET, t, width: 0).reply(t).end_(6, t + 1).bytes,
    "long" => long_run.bytes,
    "header-only" => Recording.new.header
  }
end

out = ARGV[0] || File.expand_path("corpus", __dir__)
{ "felink" => felink_seeds, "recording" => recording_seeds }.each do |dir, seeds|
  FileUtils.mkdir_p(File.join(out, dir))
  seeds.each { |name, bytes| File.binwrite(File.join(out, dir, "#{name}.bin"), bytes) }
end

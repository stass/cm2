# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Frames of the vme-remote protocol, which felink carries, for the
# launcher tests' fake peers: fixed-size little-endian frames, a 16-byte
# header (magic "VMER", type, flags, length, sequence number) and a payload
# whose size the type fixes, laid out as cm2-qemu docs/interop/vme-remote.rst
# gives them. Only the fields the fakes use are named; every other field
# is written zero.

module FelinkFrames
  MAGIC = "VMER"
  HELLO = 0x01
  ACCESS = 0x02
  YIELD = 0x03
  DETACH = 0x04
  BYE = 0x05
  HELLO_REPLY = 0x81
  REPLY = 0x82

  SIZES = { HELLO => 112, ACCESS => 40, YIELD => 24, DETACH => 32, BYE => 24,
            HELLO_REPLY => 296, REPLY => 40 }.freeze

  REPLY_OK = 0
  REPLY_BERR = 1
  REPLY_PASS = 3
  REPLY_DISCONNECT = 4

  # ACCESS's kinds.
  ACCESS_READ = 1
  ACCESS_WRITE = 2
  ACCESS_IACK = 3
  ACCESS_RESET = 4

  # HELLO_REPLY's status values, and the HELLO fields, by offset, that a
  # refusal of status 2 names.
  HELLO_ACCEPTED = 0
  HELLO_REFUSED_MAJOR = 1
  HELLO_REFUSED_FIELD = 2
  FIELD_FLAGS = 5
  FIELD_INSTRUCTION = 20
  FIELD_AM_MASK = 24
  FIELD_BASE = 32
  FIELD_SIZE = 36
  FIELD_BUS_TIMEOUT = 40
  FIELD_QUANTUM = 48

  Frame = Struct.new(:type, :flags, :seq, :payload)

  def self.header(type, seq, flags = 0)
    [MAGIC, type, flags, SIZES.fetch(type), seq].pack("a4CCvQ<")
  end

  def self.hello(seq:, instruction_ns:, am_mask:, base:, size:,
                 bus_timeout_ns:, quantum_ns:, start_ns:, version:,
                 flags: 0)
    header(HELLO, seq, flags) +
      [1, 1, instruction_ns, am_mask, base, size, bus_timeout_ns, quantum_ns,
       start_ns, version].pack("vvVQ<VVQ<Q<Q<a48")
  end

  # The fields of a HELLO's payload.
  def self.hello_fields(payload)
    names = %i[major minor instruction_ns am_mask base size bus_timeout_ns
               quantum_ns start_ns]
    names.zip(payload.unpack("vvVQ<VVQ<Q<Q<")).to_h
  end

  # A HELLO_REPLY of minor 0 with no image, or a refusal naming field:
  # major, minor, status, field, then zero levels, windows, image entries,
  # reserved bytes, credit, image default, reserved bytes and tables.
  def self.hello_reply(seq:, status:, field: 0)
    header(HELLO_REPLY, seq) +
      [1, 0, status, field].pack("vvCC") + ("\0" * 274)
  end

  def self.hello_reply_status(payload)
    payload.byteslice(4, 1).unpack1("C")
  end

  def self.yield_frame(seq:, stamp_ns:)
    header(YIELD, seq) + [stamp_ns].pack("Q<")
  end

  def self.bye(seq:, final_ns:)
    header(BYE, seq) + [final_ns].pack("Q<")
  end

  def self.reply(seq:, completion_ns:, status:)
    header(REPLY, seq) + [completion_ns, status, 0, 0, 0, 0, 0].pack("Q<CCvVVV")
  end

  # The completion and status of a REPLY's payload.
  def self.reply_fields(payload)
    completion_ns, status = payload.unpack("Q<C")
    { completion_ns: completion_ns, status: status }
  end

  # The stamp of an ACCESS, YIELD, DETACH or BYE: its first payload field.
  def self.stamp(payload)
    payload.unpack1("Q<")
  end

  # The next frame on io, or nil at end of file. A frame that breaks the
  # framing raises, which ends the fake as a protocol error would.
  def self.read(io)
    header = read_exactly(io, 16)
    return nil if header.nil?

    magic, type, flags, length, seq = header.unpack("a4CCvQ<")
    raise "bad felink magic #{magic.inspect}" unless magic == MAGIC
    unless SIZES[type] == length
      raise "bad felink length #{length} for type #{type}"
    end

    payload = read_exactly(io, length - 16)
    raise "felink frame cut short" if payload.nil?

    Frame.new(type, flags, seq, payload)
  end

  def self.read_exactly(io, count)
    data = +"".b
    while data.bytesize < count
      chunk = io.read(count - data.bytesize)
      return nil if chunk.nil? || chunk.empty?

      data << chunk
    end
    data
  rescue Errno::ECONNRESET
    nil
  end
end

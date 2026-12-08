#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Answer FEBI register accesses forwarded by the patched QEMU.
#
#   febi-responder.rb [-r] SOCKET [LOG]
#
# The socket-channel build of the archived cm2-qemu-patches repository
# (commit a69cf87; research-methods section 6) gives QEMU's SPARCserver 600MP model a VME
# interface that forwards every access to the FEBI window (four 64 KB units
# in VME A24 space) over a Unix socket on which QEMU listens; no other
# other build of cm2-qemu has that channel. This program connects to that socket
# and answers each access: reads return zero and writes are accepted, which
# is enough for the Thinking Machines driver's probe (one 32-bit read that
# must not fault), its reset sequence and a guest program that opens the
# device and reads its registers. It stands in for cm2's FEBI model, which
# the full-system front end connects instead (design section 10.3).
#
# With -r it models the registers far enough for the CM software's cold boot
# to run until the sequencer has to execute microcode (research survey
# section 11). Each rule is an approximation chosen for that purpose:
#
# - Each register is decoded over 1 KB (cm2-manual section 10.2) and reads
#   back the full value last written to it, and so does each 32-bit word
#   from 0x8000 up, although the EEPROM there holds one byte per word.
#   UCSR0 is such a plain register: its bits do not change what UCCSA
#   reaches, although research survey section 11 infers that bits 13 and
#   14 route UCCSA to sequencer registers 2 and 3.
# - The read-only registers (HSTAT, UCSR1, UCSR2) and the FIFO read zero:
#   no status is reported and no sequencer answers.
# - The CSR's top byte, the latched interrupt conditions, reads zero:
#   nothing pending. The driver writes ones there, which clears them (an
#   inference, cm2-manual section 10.2), so reading such a write back would
#   report conditions it has just cleared.
# - UCCSA reads back what was written to it, and its low 18 bits (the width
#   the driver reads as a micro-PC) select a control-store entry of four
#   words; a CM-2 loader uses the first 65,536 entries. Writing UCCSA
#   selects word 0, and each UCCSD read or write reaches the current word
#   and moves to the next, wrapping after word 3. The word order follows
#   cm2-manual section 10.3's inference; the wrap is this model's choice.
# - An access of one or two bytes is taken as an access to the whole
#   register, its data as the register's value.
#
# No interrupt is ever raised, so a cold boot stops when it waits for the
# sequencer.
#
# Every access is appended to LOG, or printed if no LOG is given, as
#
#   <seq> <time> <R|W> unit <n> offset 0x<oooo> size <s> data 0x<dddddddd>
#
# where <time> is the guest's virtual time of the access in nanoseconds and
# <data> is the value written, or the value a read returned. A malformed
# request (an unknown op or size, an offset outside the window, or a
# non-zero reserved field) gets a bus-error reply and is logged with a
# BUS-ERROR mark, and with "?" for an unknown operation.
#
# Messages, all fields big-endian: request, 20 bytes: u8 op ('R' or 'W'), u8
# size (1, 2 or 4), u16 reserved (zero), u32 offset within the FEBI window,
# u32 data, u64 guest virtual time in ns; reply, 8 bytes: u8 status (0 =
# done, 1 = bus error), three zero bytes, u32 data.
#
# Exit status: 0 when QEMU closes the connection, 1 when the socket or the
# log cannot be used, 2 on a usage error.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "febi-responder.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 1
end

require "socket"

REQUEST_SIZE = 20
REQUEST_FORMAT = "CCnNNQ>"      # op, size, reserved, offset, data, time
REPLY_FORMAT = "Cx3N"           # status, three zero bytes, data
UNIT_SIZE = 0x10000
UNITS = 4
STATUS_DONE, STATUS_BUS_ERROR = 0, 1
OP_READ, OP_WRITE = "R".ord, "W".ord
READ_VALUE = 0                  # what every read returns without -r

# Register offsets within a unit (cm2-manual section 10.2), for -r.
CSR, HSTAT, UCSR1, UCSR2 = 0x0000, 0x0c00, 0x1c00, 0x2000
UCCSA, UCCSD, FIFO, EEPROM = 0x2400, 0x2800, 0x4000, 0x8000
READS_AS_ZERO = [HSTAT, UCSR1, UCSR2, FIFO].freeze
REGISTER_WINDOW = 0x400
CSR_LATCHED = 0xff00_0000       # the latched interrupt conditions
CS_ENTRIES = 1 << 18            # entries UCCSA's low 18 bits can select
CS_WORDS = 4

# QEMU creates the socket file when it binds and accepts connections only
# after it listens, so a connection attempted in between is refused.
CONNECT_ATTEMPTS = 50
CONNECT_RETRY_WAIT = 0.1        # seconds

# A socket connected to PATH, retrying while QEMU is not yet listening.
def connect(path)
  attempt = 0
  begin
    UNIXSocket.new(path)
  rescue Errno::ECONNREFUSED, Errno::ENOENT
    attempt += 1
    raise if attempt == CONNECT_ATTEMPTS

    sleep CONNECT_RETRY_WAIT
    retry
  end
end

# Without -r: every read returns READ_VALUE and writes change nothing.
class ZeroModel
  def read(_unit, _offset)
    READ_VALUE
  end

  def write(_unit, _offset, _data); end
end

# The registers of one FEBI unit, as -r models them (see the header). Its
# memory is bounded whatever the guest writes: one value per 1 KB register
# or EEPROM word, and one control store of CS_ENTRIES * CS_WORDS words.
class UnitModel
  def initialize
    @registers = Hash.new(0)    # register offset => last value written
    @store = nil                # control-store words, made at the first write
    @entry = 0                  # the control-store entry UCCSA selects
    @word = 0                   # the word of that entry UCCSD reaches next
  end

  # The value a read of OFFSET returns.
  def read(offset)
    register = register_of(offset)
    return READ_VALUE if READS_AS_ZERO.include?(register)

    if register == UCCSD
      index = advance_store_word
      return @store.nil? ? 0 : @store[index]
    end
    value = @registers[register]
    register == CSR ? value & ~CSR_LATCHED : value
  end

  # Record a write of DATA to OFFSET.
  def write(offset, data)
    register = register_of(offset)
    if register == UCCSD
      index = advance_store_word
      @store ||= Array.new(CS_ENTRIES * CS_WORDS, 0)
      @store[index] = data
      return
    end
    if register == UCCSA
      @entry = data % CS_ENTRIES
      @word = 0
    end
    @registers[register] = data
  end

  private

  # The register OFFSET reaches: its 1 KB window, or its EEPROM word.
  def register_of(offset)
    offset >= EEPROM ? offset & ~3 : offset & ~(REGISTER_WINDOW - 1)
  end

  # The index of the control-store word UCCSD reaches now. Moves on to the
  # next word of the same entry.
  def advance_store_word
    index = (@entry * CS_WORDS) + @word
    @word = (@word + 1) % CS_WORDS
    index
  end
end

# The four units, as -r models them.
class RegisterModel
  def initialize
    @units = Array.new(UNITS) { UnitModel.new }
  end

  def read(unit, offset)
    @units.fetch(unit).read(offset)
  end

  def write(unit, offset, data)
    @units.fetch(unit).write(offset, data)
  end
end

# The outcome of one request: the reply's status and data, and the value
# the log shows (the data written, or the value a read returned).
Answer = Data.define(:status, :reply_data, :logged)

# The Answer to one request, from MODEL: a ZeroModel, or a RegisterModel
# with -r.
def answer(op, size, reserved, offset, data, model)
  well_formed = [OP_READ, OP_WRITE].include?(op) && [1, 2, 4].include?(size) &&
                reserved.zero? && offset < UNITS * UNIT_SIZE
  return Answer.new(STATUS_BUS_ERROR, 0, data) unless well_formed

  unit, unit_offset = offset.divmod(UNIT_SIZE)
  if op == OP_WRITE
    model.write(unit, unit_offset, data)
    return Answer.new(STATUS_DONE, 0, data)
  end
  value = model.read(unit, unit_offset)
  Answer.new(STATUS_DONE, value, value)
end

# Answer requests until QEMU closes the connection.
def serve(sock, log, model)
  seq = 0
  loop do
    # IO#read returns fewer bytes, or nil, only when the peer has closed.
    msg = sock.read(REQUEST_SIZE)
    return if msg.nil? || msg.bytesize < REQUEST_SIZE

    op, size, reserved, offset, data, vtime = msg.unpack(REQUEST_FORMAT)
    result = answer(op, size, reserved, offset, data, model)
    sock.write([result.status, result.reply_data].pack(REPLY_FORMAT))

    op_name = [OP_READ, OP_WRITE].include?(op) ? op.chr : "?"
    mark = result.status == STATUS_BUS_ERROR ? " BUS-ERROR" : ""
    log.write(format("%d %d %s unit %d offset 0x%04x size %d data 0x%08x%s\n",
                     seq, vtime, op_name, offset / UNIT_SIZE,
                     offset % UNIT_SIZE, size, result.logged, mark))
    log.flush
    seq += 1
  end
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# The header comment of this file, without its comment marks: the comment
# lines after the shebang, the SPDX line and the bare "#" below them.
def usage
  lines = File.foreach(__FILE__).drop_while do |line|
    line.start_with?("#!", "# SPDX-") || line.chomp == "#"
  end
  lines.take_while { |line| line.start_with?("#") }
       .map { |line| line.sub(/\A# ?/, "") }.join
end

def main(argv)
  modeled = argv.first == "-r"
  args = modeled ? argv.drop(1) : argv
  # -r is the only option, and comes first; any other word starting with
  # "-" is a mistake, not a path.
  if !(1..2).cover?(args.size) || args.any? { |arg| arg.start_with?("-") }
    $stderr.puts usage
    return 2
  end
  socket_path, log_path = args
  # The log is opened first, so a bad LOG fails before QEMU, which waits
  # for this peer, starts the guest.
  begin
    log = log_path.nil? ? $stdout : File.open(log_path, "a")
  rescue SystemCallError => e
    $stderr.puts "febi-responder.rb: #{log_path}: #{strerror(e)}"
    return 1
  end
  begin
    sock = connect(socket_path)
  rescue SystemCallError => e
    $stderr.puts "febi-responder.rb: #{socket_path}: #{strerror(e)}"
    return 1
  rescue ArgumentError => e # a path too long for a Unix socket address
    $stderr.puts "febi-responder.rb: #{socket_path}: #{e.message}"
    return 1
  end
  serve(sock, log, modeled ? RegisterModel.new : ZeroModel.new)
  0
rescue SystemCallError => e # the socket, or writing the log
  $stderr.puts "febi-responder.rb: #{strerror(e)}"
  1
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "febi-responder.rb: unexpected #{e.class}: #{first_line}"
  1
ensure
  sock&.close
  log.close unless log.nil? || log == $stdout
end

exit main(ARGV)

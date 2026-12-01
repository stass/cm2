#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# iocensus.rb: count the I/O controls of one layout of a microcode image,
# from what research/ucdecode.rb prints for every address of the layout.
#
# usage: research/iocensus.rb SHOW-OUTPUT
#
# SHOW-OUTPUT is what
#
#   ruby research/ucdecode.rb show TABLE IMAGE.cs LAYOUT 0-0xffff
#
# prints: one record for each address from 0 to 65,535, in order. A record
# is one of the forms show documents (research/ucdecode.rb, its header):
#
#   ADDR unmapped
#   ADDR [POOL] W3 W2 W1 W0  FIELD=VALUE(NAME) FIELD=VALUE ...
#
# ADDR is decimal and right-aligned in five columns; W3 to W0 are eight
# hexadecimal digits each; a field is its name, "=", its value in decimal
# or as "0x" and lowercase hexadecimal, and the code's name in parentheses
# when the code has one. A word line may be followed by one explanation
# line, ";" and three spaces, which names the word's faults; it is not a
# record and nothing in it is counted.
#
# Over the mapped words the script counts the IO-CNTL code of each word
# that has the field; the CM and SPRINT opcodes beside each register
# command and each block command; the words that load the I/O select
# (YBUS-DEST-SEL 7) and how many of them carry an I/O command; and the
# READ words, with how many carry a SPRINT opcode or an I/O command. A
# field the word line leaves out is 0.
#
# Exit status: 0 when the listing was read and counted; 2 for a usage
# error or a listing that cannot be read, is larger than MAX_LISTING
# bytes, has a line longer than MAX_LINE bytes, a line of no form show
# prints, an explanation line that follows no word line, a field twice or
# a counted field past its width, or records that do not cover each
# address from 0 to 65,535 once and in order; 3 for an internal error,
# which is a bug. It reads only its argument, as data, and writes to
# standard output.

# The bounds on the listing. show prints a word line of about 60 bytes
# before its fields and one field for each of the table's fields at most,
# and an explanation of one clause per fault, so no line of a real
# listing comes near MAX_LINE. Each address has a record and at most one
# explanation line, so a whole layout stays under MAX_LISTING.
MAX_LINE = 4096
MAX_LISTING = 2 * 65_536 * MAX_LINE
ADDRESSES = 65_536

UNMAPPED_LINE = /\A {0,4}(\d{1,5}) unmapped\z/
WORD_LINE = /\A {0,4}(\d{1,5}) \[\d{1,10}\] \h{8} \h{8} \h{8} \h{8}  (.*)\z/
EXPLANATION_LINE = /\A;   \S/
FIELD = /\A([A-Z0-9][A-Z0-9-]*)=(0x\h+|\d+)(?:\([!-'*-~]+\))?\z/

# The fields counted, with the largest value each can hold: YBUS-DEST-SEL
# is 4 bits wide, the others 3 (research/microword-fields.txt).
COUNTED = { "IO-CNTL-SF" => 7, "CM-OP-SF" => 7, "SPRINT-OP-SF" => 7,
            "YBUS-DEST-SEL" => 15 }.freeze

IO_NAMES = { 1 => "READ-REG", 2 => "WRITE-REG", 3 => "READ-BLOCK-A",
             4 => "WRITE-BLOCK-A", 5 => "READ-BLOCK-B",
             6 => "WRITE-BLOCK-B", 7 => "reserved 7" }.freeze
CM_NAMES = %w[NOP LOADA LOADB STORE READ LOADI ROUTE RUG].freeze
CM_READ = 4
YBUS_IO_SELECT = 7

# A listing the script refuses: the message names the problem.
class InputError < StandardError; end

# The counts of one layout.
Census = Struct.new(:mapped, :io_codes, :register, :block, :block_cm,
                    :select, :read) do
  def self.empty
    new(0, Hash.new(0), { total: 0, cm: 0, sprint: 0 },
        { total: 0, sprint: 0 }, Hash.new(0), { total: 0, with_io: 0 },
        { total: 0, sprint: 0, io: 0 })
  end
end

# The fields of a word line's field text, by name; refuses a token of no
# field form, a field given twice and a counted field past its width.
def word_fields(text, number)
  fields = {}
  text.split(" ").each do |token|
    match = FIELD.match(token)
    raise InputError, "line #{number}: #{token[0, 40].inspect} is no " \
                      "field" if match.nil?

    name, value = match.captures
    raise InputError, "line #{number}: #{name} twice" if fields.key?(name)

    fields[name] = value.start_with?("0x") ? Integer(value[2..], 16) :
                                             Integer(value, 10)
    limit = COUNTED[name]
    raise InputError, "line #{number}: #{name}=#{fields[name]} is past " \
                      "#{limit}" if limit && fields[name] > limit
  end
  fields
end

# Add one mapped word's fields to census.
def count_word(census, fields)
  census.mapped += 1
  io = fields.fetch("IO-CNTL-SF", 0)
  cm = fields.fetch("CM-OP-SF", 0)
  sprint = fields.fetch("SPRINT-OP-SF", 0)
  census.io_codes[io] += 1 if io != 0
  if [1, 2].include?(io)
    census.register[:total] += 1
    census.register[:cm] += 1 if cm != 0
    census.register[:sprint] += 1 if sprint != 0
  elsif (3..6).cover?(io)
    census.block[:total] += 1
    census.block_cm[CM_NAMES[cm]] += 1
    census.block[:sprint] += 1 if sprint != 0
  end
  if fields.fetch("YBUS-DEST-SEL", 0) == YBUS_IO_SELECT
    census.select[:total] += 1
    census.select[:with_io] += 1 if io != 0
  end
  return unless cm == CM_READ

  census.read[:total] += 1
  census.read[:sprint] += 1 if sprint != 0
  census.read[:io] += 1 if io != 0
end

# The address a record line gives, and its field text (nil for an
# unmapped address); refuses a line of no form show prints.
def record(line, number)
  if (match = UNMAPPED_LINE.match(line))
    [Integer(match[1], 10), nil]
  elsif (match = WORD_LINE.match(line))
    [Integer(match[1], 10), match[2]]
  else
    raise InputError, "line #{number}: no record show prints"
  end
end

# Count the listing's lines; refuses records that do not cover each
# address from 0 to ADDRESSES - 1 once and in order.
def io_census(lines)
  census = Census.empty
  expected = 0
  after_word = false
  lines.each.with_index(1) do |raw, number|
    line = raw.chomp
    if line.start_with?(";")
      raise InputError, "line #{number}: an explanation line that follows " \
                        "no word line" unless after_word &&
                                              line.match?(EXPLANATION_LINE)

      after_word = false
      next
    end
    address, text = record(line, number)
    raise InputError, "line #{number}: address #{address} where " \
                      "#{expected} was expected" if address != expected

    expected += 1
    after_word = !text.nil?
    count_word(census, word_fields(text, number)) if text
  end
  raise InputError, "no record" if expected.zero?
  raise InputError, "the records cover addresses 0 to #{expected - 1}, " \
                    "not 0 to #{ADDRESSES - 1}" if expected != ADDRESSES

  census
end

# The report of a census, as lines.
def report(census)
  [
    "mapped words: #{census.mapped}",
    *IO_NAMES.map do |code, name|
      "IO-CNTL #{code} (#{name}): #{census.io_codes[code]}"
    end,
    "register commands: #{census.register[:total]}, with a CM opcode: " \
    "#{census.register[:cm]}, with a SPRINT opcode: " \
    "#{census.register[:sprint]}",
    "block commands: #{census.block[:total]}, with a SPRINT opcode: " \
    "#{census.block[:sprint]}; CM opcodes: " +
    census.block_cm.sort.map { |name, n| "#{name} #{n}" }.join(", "),
    "loads of the I/O select: #{census.select[:total]}, with an I/O " \
    "command: #{census.select[:with_io]}",
    "READ words: #{census.read[:total]}, with a SPRINT opcode: " \
    "#{census.read[:sprint]}, with an I/O command: #{census.read[:io]}"
  ]
end

# The lines of the listing at path, each at most MAX_LINE bytes before its
# line feed, from a file of at most MAX_LISTING bytes.
def listing_lines(path)
  raise InputError, "larger than #{MAX_LISTING} bytes" if
    File.size(path) > MAX_LISTING

  Enumerator.new do |lines|
    File.foreach(path, MAX_LINE + 1, encoding: "BINARY").with_index(1) do
      |line, number|
      # A piece of MAX_LINE + 1 bytes without its line feed is a longer
      # line cut short by the limit.
      raise InputError, "line #{number}: longer than #{MAX_LINE} bytes" if
        line.bytesize > MAX_LINE && !line.end_with?("\n")

      lines << line
    end
  end
end

EXIT_REFUSED = 2
EXIT_BUG = 3

def main(argv)
  if argv.size != 1
    warn "iocensus: usage: iocensus.rb SHOW-OUTPUT"
    return EXIT_REFUSED
  end
  puts report(io_census(listing_lines(argv[0])))
  0
rescue InputError, SystemCallError => e
  warn "iocensus: #{argv[0].inspect}: #{e.message.lines.first&.chomp}"
  EXIT_REFUSED
rescue StandardError => e # a bug, reported in one line
  warn "iocensus: unexpected #{e.class}: #{e.message.lines.first&.chomp}"
  EXIT_BUG
end

exit main(ARGV) if $PROGRAM_NAME == __FILE__

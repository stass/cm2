#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Lists the routines of one layout of a microcode image that read or
# write one register of the sequencer's 2901 register file, from a
# listing of the whole layout with routine names.
#
# Usage:
#
#   register-uses.rb LISTING REGISTER [ROUTINE ...]
#
# LISTING is what cm2-dis prints with the image's symbol file for one
# layout's whole address range:
#
#   build/default/bin/cm2-dis -s SYMBOLS.mis -L LAYOUT IMAGE.cs > LISTING
#
# REGISTER is 0 to 63. The script reads each word's DP-SOURCE, DP-ALU,
# DP-DESTINATION, DP-A, DP-B and DBUS-SRC-SEL, a field the listing leaves
# out being 0 (docs/cm2-manual-microcode.md 3.4 and 3.5;
# research/microword-fields.txt), a decimal value being read in base 10
# even with leading zeros. It gives each word to the routine whose name
# line, "; NAME", comes last before it; an entry line such as "; NAME,
# after the FIFO pops" counts as NAME, any byte outside printable ASCII
# in a name is shown as "?", and the explanation line cm2-dis prints
# after a faulty word, ";   EXPLANATION", names no routine (tools/cm2-dis.c,
# print_marks and print_word). It prints:
#
# - the routines with a word that writes the register: a destination
#   that loads register B (codes 0-3, 5 and 10-15) with B the register;
# - the routines with a word that masks a FIFO word with it: the A port
#   on the register, source DA, ALU AND and an input-FIFO D-bus source
#   (IFIFO, IFIFO-SWAP or IFIFO-UPPER), the dispatch cycles, whose names
#   hold DISPATCH, apart from the others;
# - the routines with any other word that reads it: the A port on the
#   register with a source that takes A (AQ, AB, ZA, DA) or a destination
#   that puts A on Y (codes 1, 3 and 10), or the B port on it with a
#   source that takes B (AB, ZB);
# - for each ROUTINE named, how many of its words mask a FIFO word.
#
# Exit status: 0 when the listing was read; 2 for a usage error or a
# listing that cannot be read, is larger than MAX_LISTING bytes, has a
# line longer than MAX_LINE bytes, a comment line of no form cm2-dis
# prints, more than MAX_ROUTINES routine names or no word line; 3 for an
# internal error, which is a bug. The listing is read as data; nothing in
# it is run.

require "set"

# The bounds on the listing. cm2-dis prints a word's description and its
# explanation in at most CM2_MICROWORD_TEXT_MAX (2,048) bytes each, a word
# line adds at most about 60 bytes of address, pool index and words, and a
# name line holds a symbol name of at most 128 bytes and a suffix
# (include/cm2/microcode.h; src/load/symbols.c), so no line it prints
# reaches MAX_LINE. Each of a layout's 65,536 addresses has at most a word
# line, an explanation line and three name lines, under 4,700 bytes, so a
# whole listing stays under 310 MB, below MAX_LISTING. A routine starts at
# an address, so a listing names at most 65,536 routines.
MAX_LINE = 4096
MAX_LISTING = 320 << 20
MAX_ROUTINES = 65_536

WORD_LINE = /\A\s*(\d+) \[\d+\]/
NAME_LINE = /\A; (\S+?)(?:, (?:IMP entry|after the FIFO pops))?\n?\z/n
EXPLANATION_LINE = /\A;   /
FIELD = /([A-Z0-9-]+)=(0x[0-9a-f]+|\d+)/

# A listing the script refuses: the message names the problem.
class InputError < StandardError; end

# The sources that read the A port, and those that read the B port.
SOURCES_READING_A = [0, 1, 4, 5].freeze
SOURCES_READING_B = [1, 3].freeze
SOURCE_DA = 5
ALU_AND = 4
# The destinations that load register B, and those that put A on Y.
DESTINATIONS_WRITING_B = [0, 1, 2, 3, 5, 10, 11, 12, 13, 14, 15].freeze
DESTINATIONS_A_ON_Y = [1, 3, 10].freeze
# The input-FIFO D-bus sources: IFIFO-SWAP, IFIFO, IFIFO-UPPER.
FIFO_DBUS = [0, 1, 2].freeze

# What each routine does with the register: words that write it, words
# that mask a FIFO word with it, and words that read it otherwise.
Uses = Struct.new(:writes, :masks, :other_reads) do
  def self.empty
    new(Hash.new(0), Hash.new(0), Hash.new(0))
  end
end

# The fields of a word line, every field the line leaves out being 0.
def word_fields(line)
  fields = Hash.new(0)
  line.scan(FIELD) do |name, value|
    fields[name] = if value.start_with?("0x")
                     Integer(value.delete_prefix("0x"), 16)
                   else
                     Integer(value, 10)
                   end
  end
  fields
end

# The routine a comment line names, nil for an explanation line; refuses
# any other comment line.
def routine_named(line, number)
  return nil if line.match?(EXPLANATION_LINE)

  name = line[NAME_LINE, 1]
  raise InputError, "line #{number}: a comment line of no form cm2-dis " \
                    "prints" if name.nil?

  name.gsub(/[^ -~]/n, "?")
end

# Read the listing's lines into Uses for register; nil when no line is a
# word.
def register_uses(lines, register)
  uses = Uses.empty
  routine = "(before the first routine)"
  routines = Set.new
  words = 0
  lines.each.with_index(1) do |line, number|
    if line.start_with?(";")
      name = routine_named(line, number)
      next if name.nil?

      routine = name
      routines << routine
      raise InputError, "more than #{MAX_ROUTINES} routines" if
        routines.size > MAX_ROUTINES
      next
    end
    next unless line.match?(WORD_LINE)

    words += 1
    f = word_fields(line)
    a_is = f["DP-A"] == register
    b_is = f["DP-B"] == register
    source = f["DP-SOURCE"]
    destination = f["DP-DESTINATION"]
    uses.writes[routine] += 1 if b_is &&
                                 DESTINATIONS_WRITING_B.include?(destination)
    if a_is && source == SOURCE_DA && f["DP-ALU"] == ALU_AND &&
       FIFO_DBUS.include?(f["DBUS-SRC-SEL"])
      uses.masks[routine] += 1
    elsif (a_is && (SOURCES_READING_A.include?(source) ||
                    DESTINATIONS_A_ON_Y.include?(destination))) ||
          (b_is && SOURCES_READING_B.include?(source))
      uses.other_reads[routine] += 1
    end
  end
  words.zero? ? nil : uses
end

# The report register_uses' result gives, as lines.
def report(uses, named)
  dispatch, others = uses.masks.keys.partition { |r| r.include?("DISPATCH") }
  [
    "writers: #{uses.writes.keys.join(', ')}",
    "dispatch cycles masking a FIFO word: #{dispatch.size}: " \
    "#{dispatch.join(', ')}",
    "other routines masking a FIFO word: #{others.size}, " \
    "#{others.sum { |r| uses.masks[r] }} words",
    "other readers: #{uses.other_reads.keys.join(', ')}",
    *named.map { |r| "#{r}: #{uses.masks[r]} masking words" }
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
  listing, register_text, *named = argv
  register = Integer(register_text || "", 10, exception: false)
  if listing.nil? || register.nil? || !register.between?(0, 63)
    warn "register-uses: usage: register-uses.rb LISTING REGISTER " \
         "[ROUTINE ...]"
    return EXIT_REFUSED
  end
  uses = register_uses(listing_lines(listing), register)
  if uses.nil?
    warn "register-uses: #{listing.inspect} holds no word line"
    return EXIT_REFUSED
  end
  puts report(uses, named)
  0
rescue InputError, SystemCallError => e
  warn "register-uses: #{listing.inspect}: #{e.message.lines.first&.chomp}"
  EXIT_REFUSED
rescue StandardError => e # a bug, reported in one line
  warn "register-uses: unexpected #{e.class}: #{e.message.lines.first&.chomp}"
  EXIT_BUG
end

exit main(ARGV) if $PROGRAM_NAME == __FILE__

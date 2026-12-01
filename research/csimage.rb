#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Measure the structure of a CM-2 microcode image (paris-ucode.cs).
#
# Usage:
#
#     csimage.rb IMAGE.cs [SYMBOLS.mis]
#
# The image has three parts, each a little-endian 32-bit count followed by
# that many little-endian items: the primary and the alternate address map
# (65,536 32-bit pool indices each, 0xFFFFFFFF for an unused control-store
# address), and the microword pool as 16-bit halfwords, eight per 128-bit
# microword.
#
# The symbol file holds one "(NAME n1 ... n10)" entry per routine, as the
# assembler's writer defines it (research survey section 16.4, finding
# 39): n1 the properties word, n2 the front-end dispatch code (0 if none),
# n3-n6 the primary (WTL3132) addresses of the IMP inline entry, the entry
# after the input-FIFO pops, and the routine's first and last word, and
# n7-n10 the same four in the alternate (WTL3164) layout.
#
# The script prints:
#   - the pool size, and for several groupings of halfwords the fraction of
#     groups with odd parity. Each microword carries odd parity, so the true
#     grouping at the true phase gives 1.0, while a wrong one gives about 0.5;
#   - for each map, the addresses it uses and the pool words they reach;
#   - the control-store address ranges where the two maps differ;
#   - with the symbol file: the dispatch codes, how many entries give the
#     same primary and alternate addresses, and the routines whose primary
#     first address lies in each differing range.
#
# The files are untrusted data. Sizes are checked before anything is read,
# symbol-file numbers are bounded, and a malformed file produces a
# diagnostic.
#
# Exit status: 0 on success; 2 for a usage error or a file the script
# refuses (with its diagnostic); 3 for an internal error, which is a bug.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "csimage.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

ADDRESSES = 65_536
UNUSED = 0xffffffff
HALFWORDS_PER_WORD = 8
PARITY_GROUPS = [2, 4, 6, 8, 10, 12, 16].freeze
MAX_FILE = 64 << 20         # far above the 1.8 MB image; bounds memory
RANGES_SHOWN = 16
NAMES_SHOWN = 8

# "(NAME n1 ... n10)": a bounded name and ten bounded integers.
ENTRY_RE = /\(([^\s()]{1,256})((?:\s+-?\d{1,10}){10})\)/n

class InputError < StandardError
end

Image = Data.define(:primary, :alternate, :halfwords)
# The phase whose odd-parity fraction is farthest from 0.5 for one grouping.
Parity = Data.define(:group, :phase, :fraction)
MapSummary = Data.define(:used, :lowest, :highest, :distinct, :out_of_range)
# primary and alternate are [imp_entry, after_pops, first, last] arrays.
Entry = Data.define(:name, :properties, :dispatch, :primary, :alternate)

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

def read_file(path)
  data = File.open(path, "rb") { |f| f.read(MAX_FILE + 1) } || "".b
  raise InputError, "#{path} is larger than #{MAX_FILE} bytes" if
    data.bytesize > MAX_FILE

  data
rescue SystemCallError => e
  raise InputError, "#{path}: #{strerror(e)}"
end

# Read a counted little-endian array at offset; return [items, end]. The
# items are item_size bytes each, unpacked with directive.
def read_part(data, offset, item_size, directive, what)
  raise InputError, "truncated count for the #{what}" if
    offset + 4 > data.bytesize

  count = data.unpack1("V", offset: offset)
  part_end = offset + 4 + count * item_size
  raise InputError, "the #{what} runs past the end of the file" if
    part_end > data.bytesize

  [data.byteslice(offset + 4, count * item_size).unpack("#{directive}*"),
   part_end]
end

def parse_image(data)
  primary, offset = read_part(data, 0, 4, "V", "primary map")
  alternate, offset = read_part(data, offset, 4, "V", "alternate map")
  halfwords, offset = read_part(data, offset, 2, "v", "microword pool")
  if primary.size != ADDRESSES || alternate.size != ADDRESSES
    raise InputError, "address maps are not #{ADDRESSES} entries"
  end
  if offset != data.bytesize
    raise InputError,
          "#{data.bytesize - offset} bytes follow the microword pool"
  end
  Image.new(primary, alternate, halfwords)
end

# Fraction of groups of `group` halfwords, starting at `phase`, whose bits
# have odd parity. prefix[i] is the parity of halfwords 0..i-1.
def odd_fraction(prefix, group, phase)
  count = (prefix.size - 1 - phase) / group
  return 0.0 if count.zero?

  odd = (0...count).sum do |k|
    prefix[phase + (k + 1) * group] ^ prefix[phase + k * group]
  end
  odd.fdiv(count)
end

# A Parity record for each grouping in PARITY_GROUPS.
def parity_profile(halfwords)
  prefix = [0]
  halfwords.each { |h| prefix << (prefix.last ^ (h.to_s(2).count("1") & 1)) }
  PARITY_GROUPS.map do |group|
    fractions = (0...group).map do |phase|
      [odd_fraction(prefix, group, phase), phase]
    end
    # On a tie, the lowest phase.
    fraction, phase = fractions.max_by { |f, phase| [(f - 0.5).abs, -phase] }
    Parity.new(group, phase, fraction)
  end
end

def summarize_map(table, pool_words)
  used = table.reject { |x| x == UNUSED }
  return MapSummary.new(0, nil, nil, 0, 0) if used.empty?

  MapSummary.new(used.size, used.min, used.max, used.uniq.size,
                 used.count { |x| x >= pool_words })
end

# Collapse sorted integers into inclusive [first, last] runs.
def runs(indices)
  result = []
  indices.each do |i|
    if !result.empty? && result.last[1] == i - 1
      result.last[1] = i
    else
      result << [i, i]
    end
  end
  result
end

# Inclusive [first, last] address ranges where the two maps differ.
def differing_ranges(image)
  runs((0...ADDRESSES).select { |a| image.primary[a] != image.alternate[a] })
end

def print_image_report(image, differing)
  pool_words, remainder = image.halfwords.size.divmod(HALFWORDS_PER_WORD)
  puts format("pool: %d halfwords = %d microwords of 128 bits, remainder %d",
              image.halfwords.size, pool_words, remainder)

  puts "odd-parity fraction by grouping (best phase):"
  parity_profile(image.halfwords).each do |p|
    puts format("  %2d halfwords, phase %2d: %.4f", p.group, p.phase,
                p.fraction)
  end

  maps = { "primary" => image.primary, "alternate" => image.alternate }
  maps.each do |name, table|
    s = summarize_map(table, pool_words)
    if s.used.zero?
      puts "#{name} map: no addresses used"
      next
    end
    puts format("%s map: %d addresses used, pool words %d-%d, %d distinct, " \
                "%d out of range", name, s.used, s.lowest, s.highest,
                s.distinct, s.out_of_range)
  end
  shared = (image.primary & image.alternate) - [UNUSED]
  puts "pool words used by both maps: #{shared.size}"

  total = differing.sum { |first, last| last - first + 1 }
  if differing.empty?
    puts "maps are identical"
  else
    shown = differing.first(RANGES_SHOWN).map { |r| format("%d-%d", *r) }
    puts format("maps differ at %d addresses in %d ranges: %s%s",
                total, differing.size, shown.join(", "),
                differing.size > RANGES_SHOWN ? " ..." : "")
  end
end

# A routine name as the report shows it: each byte outside 0x21-0x7e
# (printable ASCII other than space) becomes "?", so no terminal control
# from the file reaches the output.
def printable_name(raw)
  raw.b.gsub(/[^\x21-\x7e]/n, "?")
end

def parse_symbols(data)
  data.b.scan(ENTRY_RE).map do |name, numbers|
    n = numbers.split.map(&:to_i)
    Entry.new(printable_name(name), n[0], n[1], n[2, 4], n[6, 4])
  end
end

def print_symbol_report(entries, differing)
  puts "symbol entries: #{entries.size}"
  codes = (entries.map(&:dispatch).uniq - [0]).sort
  unless codes.empty?
    puts format("dispatch codes: %d distinct, %d-%d",
                codes.size, codes.first, codes.last)
  end
  same = entries.count { |e| e.primary == e.alternate }
  puts format("entries with the same primary and alternate addresses: %d; " \
              "different: %d", same, entries.size - same)

  starts = entries.map { |e| [e.primary[2], e.name] }.sort
  keys = starts.map(&:first)
  differing.first(RANGES_SHOWN).each do |first, last|
    from = keys.bsearch_index { |address| address >= first } || keys.size
    to = keys.bsearch_index { |address| address > last } || keys.size
    inside = starts[from...to]
    step = [1, inside.size / NAMES_SHOWN].max
    sample = inside.each_slice(step).map { |slice| slice.first[1] }
                   .first(NAMES_SHOWN).join(", ")
    puts format("routines starting in %d-%d: %d%s", first, last, inside.size,
                sample.empty? ? "" : ", e.g. #{sample}")
  end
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
  unless [1, 2].include?(argv.size)
    $stderr.puts usage
    return 2
  end
  begin
    image = parse_image(read_file(argv[0]))
    differing = differing_ranges(image)
    print_image_report(image, differing)
    print_symbol_report(parse_symbols(read_file(argv[1])), differing) if
      argv.size == 2
  rescue InputError => e
    $stderr.puts "csimage.rb: #{e.message}"
    return 2
  end
  0
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "csimage.rb: unexpected #{e.class}: #{first_line}"
  3
end

exit main(ARGV)

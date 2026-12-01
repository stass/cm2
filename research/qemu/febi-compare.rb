#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Compare the FEBI access logs of two runs of one guest workload.
#
#   febi-compare.rb LOG_A LOG_B
#
# Each LOG is a febi.log written by febi-responder.rb or febi-echo, one line
# of printable ASCII per access, its fields separated by single spaces:
# "<seq> <time> <R|W> unit <n> offset 0x<oooo> size <s> data 0x<dddddddd>",
# where <time> is the guest's virtual time in ns, optionally followed by
# "BUS-ERROR". A last line without its newline, as a peer killed mid-write
# leaves, is ignored; any other line in another form makes the log
# malformed.
#
# The report says:
#
# - whether the two runs made the same accesses in the same order, ignoring
#   time, and if not, the first access where they differ;
# - for the accesses that match, how many have equal time stamps and the
#   largest difference between them;
# - for each run, the spacing of consecutive time stamps inside its longest
#   stretch of identical accesses, such as a guest loop that loads one FEBI
#   register: median, 10th, 90th and 99th percentile. The stretch can take in
#   an identical access just before or after the loop, from whatever else
#   touches that register, so one gap in it may not belong to the loop; the
#   percentiles are robust to that, and the maximum is not reported.
#
# What that spacing measures depends on the clock. Under -icount the virtual
# clock counts guest instructions, so the spacing is the loop's instruction
# count times 2^shift ns and contains none of the host's cost. Without
# -icount the virtual clock follows the host's monotonic clock (microsecond
# resolution on macOS), so the spacing is the host time of one forwarded
# access: the guest's load, QEMU's MMIO exit, the socket round trip and the
# peer's reply.
#
# Exit status: 0 after a report, 2 on a usage error or a log that cannot be
# read or is malformed.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "febi-compare.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

# A line as the peers write it: printable ASCII, so nothing in a log can
# send a terminal control to the report.
PRINTABLE_LINE = /\A[\x20-\x7e]*\z/

class LogError < StandardError
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# [[time_ns, access]], where access is the line without seq and time.
#
# A line is 11 fields, or 12 when the peer marked a bus error. A last line
# without its newline is incomplete and dropped; any other malformed line,
# including one with a byte outside printable ASCII, is an error.
def read_log(path)
  begin
    text = File.binread(path)
  rescue SystemCallError => e
    raise LogError, "#{path}: #{strerror(e)}"
  end
  lines = text.split("\n", -1)
  lines.pop # "" after the final newline, or an incomplete last line
  lines.each_with_index.map do |line, index|
    fields = line.split(/ /, -1)
    well_formed = line.match?(PRINTABLE_LINE) &&
                  (fields.size == 11 ||
                   (fields.size == 12 && fields[11] == "BUS-ERROR"))
    unless well_formed && fields[1].match?(/\A[0-9]+\z/)
      raise LogError, "#{path}:#{index + 1}: malformed line"
    end

    [Integer(fields[1], 10), fields[2..].join(" ")]
  end
end

# [start, end] of the longest stretch of one repeated access.
def longest_repeat(accesses)
  best_start = best_end = 0
  stretch_start = 0
  (1..accesses.size).each do |i|
    stretch_ends = i == accesses.size ||
                   accesses[i][1] != accesses[stretch_start][1]
    next unless stretch_ends

    if i - stretch_start > best_end - best_start
      best_start = stretch_start
      best_end = i
    end
    stretch_start = i
  end
  [best_start, best_end]
end

def percentile(sorted_values, fraction)
  sorted_values[(fraction * (sorted_values.size - 1)).to_i]
end

# The median of sorted integers; for an even count, the mean of the middle
# two, which the report's %d truncates toward zero.
def median(sorted_values)
  middle = sorted_values.size / 2
  return sorted_values[middle] if sorted_values.size.odd?

  (sorted_values[middle - 1] + sorted_values[middle]) / 2.0
end

def report_spacing(name, accesses)
  start, stop = longest_repeat(accesses)
  times = accesses[start...stop].map(&:first)
  if times.size < 2
    puts "run #{name}: no repeated access"
    return
  end
  gaps = times.each_cons(2).map { |a, b| b - a }.sort
  puts format("run %s: %d repeated accesses; spacing (ns) median %d, " \
              "p10 %d, p90 %d, p99 %d", name, times.size, median(gaps),
              percentile(gaps, 0.10), percentile(gaps, 0.90),
              percentile(gaps, 0.99))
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
  if argv.size != 2
    $stderr.puts usage
    return 2
  end
  begin
    a = read_log(argv[0])
    b = read_log(argv[1])
  rescue LogError => e
    $stderr.puts "febi-compare.rb: #{e.message}"
    return 2
  end
  puts "accesses: #{a.size} and #{b.size}"

  common = [a.size, b.size].min
  first_difference = (0...common).find { |i| a[i][1] != b[i][1] }
  if !first_difference.nil?
    puts "first difference at access #{first_difference}:\n" \
         "  #{a[first_difference][1]}\n  #{b[first_difference][1]}"
    matched = first_difference
  elsif a.size == b.size
    puts "same accesses in the same order"
    matched = common
  else
    puts "one log is a prefix of the other (first #{common} accesses)"
    matched = common
  end

  if matched.positive?
    deltas = (0...matched).map { |i| b[i][0] - a[i][0] }
    equal = deltas.count(&:zero?)
    puts "time stamps equal for #{equal} of #{matched} matching accesses"
    puts "largest time difference: #{deltas.map(&:abs).max} ns " \
         "(B-A ranges from #{deltas.min} to #{deltas.max})"
  end

  report_spacing("A", a)
  report_spacing("B", b)
  0
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "febi-compare.rb: unexpected #{e.class}: #{first_line}"
  2
end

exit main(ARGV)

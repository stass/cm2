#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# loops.rb: list the inner loops of a clang assembly listing, for the
# instruction counts of docs/host-measurements.md section 21.
#
# usage: ruby research/arrayprof/loops.rb listing.s
#
#   listing.s   clang -S output for arm64 (Mach-O), for example of
#               src/array/packed_engine.c built with the default flags;
#               with -g as well, each loop also shows its source lines
#
# A loop starts at a block label that clang marks "Inner Loop Header",
# on the label's line or on the comment lines under it, and ends at the
# first instruction after the header that branches back to that label.
# For each loop it prints the function, the header's label and the
# number of instructions from the header through that branch, then the
# file:line pairs of the .loc directives among them, if any, then the
# instructions, with comments and directives left out, to standard
# output. Labels and clang's unlabelled block comments ("; %bb.N:")
# inside the loop are kept in the count's span, since the loop runs
# through them. A loop whose branch back lies before its header, as
# clang lays out some rotated loops, is reported without a count when
# the next header or function begins.

abort("usage: ruby #{$PROGRAM_NAME} listing.s") unless ARGV.size == 1

BRANCH = /\A(?:b|b\.\w+|cbn?z|tbn?z)\z/
LABEL = /\A(LBB\d+_\d+):/
FUNCTION = /\A(_[A-Za-z_0-9]+):/
INSTRUCTION = /\A\t([a-z][a-z0-9.]*)(?:\s+(.*?))?\s*(?:;.*)?\z/

files = {}
function = nil
pending = nil   # a label whose comment lines may still name it a header
loop = nil      # the loop being read: label, body, lines
report = lambda do |l, closed|
  if closed
    puts "#{l[:function]} #{l[:label]} #{l[:body].size} instructions"
  else
    puts "#{l[:function]} #{l[:label]} no branch back after the header"
  end
  puts "    lines #{l[:lines].uniq.join(' ')}" unless l[:lines].empty?
  l[:body].each { |i| puts "    #{i}" } if closed
end

File.foreach(ARGV[0]) do |raw|
  line = raw.chomp
  if (m = /\A\t\.file\s+(\d+)\s+(?:"[^"]*"\s+)?"([^"]*)"/.match(line))
    files[m[1]] = File.basename(m[2])
    next
  end
  if (m = FUNCTION.match(line))
    report.call(loop, false) if loop
    loop = nil
    pending = nil
    function = m[1]
    next
  end
  if (m = LABEL.match(line))
    pending = m[1]
  elsif !line.start_with?(" ")
    pending = nil unless line.start_with?("\t.loc")
  end
  if pending && line.include?("Inner Loop Header")
    report.call(loop, false) if loop
    loop = { function: function, label: pending, body: [], lines: [] }
    pending = nil
    next
  end
  next unless loop

  if (m = /\A\t\.loc\s+(\d+)\s+(\d+)/.match(line))
    loop[:lines] << "#{files.fetch(m[1], m[1])}:#{m[2]}" if m[2] != "0"
  elsif (m = INSTRUCTION.match(line))
    loop[:body] << line.strip.sub(/\s*;.*\z/, "")
    target = m[2].to_s.split(/,\s*/).last
    if BRANCH.match?(m[1]) && target == loop[:label]
      report.call(loop, true)
      loop = nil
    end
  end
end
report.call(loop, false) if loop

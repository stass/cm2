#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# table.rb: one column per recording, its categories in nanoseconds per
# bundle grouped into the buckets of docs/host-measurements.md section
# 21: decode at issue, step bookkeeping, tracking, ECC and kernels.
#
# usage: ruby research/arrayprof/table.rb dir name...
#
#   dir    a directory holding all.rb's reports
#   name   a recording; its report is dir/name.report.txt
#
# It reads each report's "Categories in ns per bundle" table and prints
# the buckets, each followed by its categories, then the categories no
# bucket names ("other") and the total, to standard output. A report
# without that table, or with a line in it that does not read as a
# number and a name, ends the run with a one-line diagnostic and exit
# status 1.

BUCKETS = [
  ["decode at issue", [
    "issue: decode of the cycle",
    "issue: selection, grouping, chips-alone",
    "issue: marks",
    "issue: acceptance and queue"]],
  ["step bookkeeping", [
    "step setup and section plumbing",
    "driver commit (latches, parts, counters)",
    "engine commit (packed_commit, commit_element)",
    "execute_bundle and drain loop",
    "row lookup"]],
  ["written, inference and error tracking", [
    "tracking: inferences, errors, coverage, written bits"]],
  ["ECC and memory check", ["ECC and memory check"]],
  ["kernels", [
    "kernel: STORE global latch, cube select, lines (receive_store)",
    "kernel: STORE carry/flag (store_flag)",
    "kernel: STORE sum/flip/select (compute_store_lanes)",
    "kernel: STORE flip skip test (flip_section)",
    "kernel: LOADA/LOADB plane copies (bcopy)",
    "kernel: LOADA (receive_loada)",
    "kernel: LOADB (receive_loadb)",
    "kernel: LOADI (receive_loadi)",
    "kernel: other ops",
    "memory write (prepare, reserve, funnel)"]]
].freeze

# A string as printable ASCII, any other character shown as "?".
def printable(text)
  text.gsub(/[^\x20-\x7e]/, "?")
end

# End the run with message, whole, as printable ASCII on standard error.
def fail_with(message)
  abort(printable(message))
end

# A report's categories, name to nanoseconds per bundle. Every line of
# the table must read as a number with one decimal and a name.
def categories(path)
  h = Hash.new(0.0)
  text = File.read(path)
  section = text[/Categories in ns per bundle:\n(.*?)(?:\n\n|\z)/m, 1]
  fail_with("table.rb: #{path}: no table of categories in ns") unless section
  section.each_line.with_index(1) do |l, i|
    m = /\A\s+(\d+\.\d)\s+(\S.*)\n?\z/.match(l)
    fail_with("table.rb: #{path}: line #{i} of the table cannot be read") unless
      m
    h[m[2].strip] += m[1].to_f
  end
  h
rescue SystemCallError => e
  fail_with("table.rb: #{e.message}")
end

fail_with("usage: ruby #{$PROGRAM_NAME} dir name...") if ARGV.size < 2

dir, *names = ARGV
cols = names.map { |n| categories(File.join(dir, "#{n}.report.txt")) }

printf("%-62s", "bucket / category")
names.each { |n| printf("%9s", printable(n)) }
puts
BUCKETS.each do |bucket, list|
  printf("%-62s", bucket)
  cols.each { |h| printf("%9.0f", list.sum { |c| h[c] }) }
  puts
  list.each do |c|
    printf("  %-60s", c[0, 60])
    cols.each { |h| printf("%9.0f", h[c]) }
    puts
  end
end
known = BUCKETS.flat_map(&:last)
printf("%-62s", "other")
cols.each do |h|
  printf("%9.0f", h.reject { |k, _| known.include?(k) }.values.sum)
end
puts
printf("%-62s", "total")
cols.each { |h| printf("%9.0f", h.values.sum) }
puts

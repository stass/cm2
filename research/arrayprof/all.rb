#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# all.rb: run analyze.rb over every recording of a directory, for the
# packed engine's profile (docs/host-measurements.md section 21).
#
# usage: ruby research/arrayprof/all.rb dir
#
#   dir   a directory of xprofile.sh outputs: for each recording NAME,
#         NAME.bench.txt (cm2-bench's report) and NAME.xml (the export)
#
# For each NAME with both files it reads the report's workload line, the
# line starting "array-", into its fields (REPORT_LINE) and writes
# analyze.rb's output, with -s and -n at the line's nanoseconds per
# bundle, to dir/NAME.report.txt. A report with several workload lines
# names no one rate, and one whose line does not read as REPORT_LINE
# names none, so the recording is refused. It prints one line per report
# and exits 1 if any recording was refused or any analysis failed; every
# line it prints is printable ASCII.

require "rbconfig"

# A cm2-bench report line: workload, processors, sections, fast-path set
# (which may hold spaces), shards, bundles, nanoseconds per bundle and
# millions of bundles per second (tools/cm2-bench.c, the report's header).
REPORT_LINE = /\A(?<workload>array-\S+)\s+(?<processors>\d+)\s+
  (?<sections>\d+)\s+(?<fast_paths>\S(?:.*\S)?)\s+(?<shards>\d+)\s+
  (?<bundles>\d+)\s+(?<ns>\d+\.\d+)\s+(?<mbundles>\d+\.\d+)\s*\z/x

# A string as printable ASCII, any other character shown as "?".
def printable(text)
  text.to_s.gsub(/[^\x20-\x7e]/, "?")
end

# The workload line of report bench as its fields, or nil after a
# diagnostic naming the recording.
def report_fields(name, bench)
  lines = File.readlines(bench).select { |l| l.start_with?("array-") }
  return nil if lines.empty?

  if lines.size > 1
    warn printable("#{name}: #{lines.size} workload lines in #{bench}; " \
                   "refused")
    return false
  end
  fields = REPORT_LINE.match(lines.first.chomp)
  return fields if fields

  warn printable("#{name}: the workload line of #{bench} cannot be read; " \
                 "refused")
  false
end

abort(printable("usage: ruby #{$PROGRAM_NAME} dir")) unless ARGV.size == 1

dir = ARGV[0]
analyzer = File.join(__dir__, "analyze.rb")
failed = false
Dir.glob(File.join(dir, "*.bench.txt")).sort.each do |bench|
  name = File.basename(bench, ".bench.txt")
  xml = File.join(dir, "#{name}.xml")
  next unless File.exist?(xml)

  fields = report_fields(name, bench)
  next if fields.nil?

  unless fields
    failed = true
    next
  end
  ns = fields[:ns]
  out = File.join(dir, "#{name}.report.txt")
  pid = Process.spawn([RbConfig.ruby, "ruby"], analyzer, "-s", "-n", ns, xml,
                      out: out)
  Process.wait(pid)
  if $?.success?
    puts printable("#{name}: #{ns} ns/bundle -> #{out}")
  else
    warn printable("#{name}: analyze.rb failed (#{$?})")
    failed = true
  end
end
exit(failed ? 1 : 0)

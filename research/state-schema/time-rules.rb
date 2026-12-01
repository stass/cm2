#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Time the state schema's rules under awklog, run as check-rules.rb runs
# them (state-gen's way, docs/design-state-schema.md 6.1, step 3), over
# each FACTS file, such as synth-facts.rb writes: RUNS runs per AWK, each
# timed with the monotonic clock from the spawn to the exit. Every run
# must exit 0 with nothing on standard error, and every AWK must write
# the same rows as the first. For each facts file it prints the fields,
# owners and rules it declares (not counting the declarations), each
# AWK's times in seconds, and the rows per block. Each run's output goes
# to OUTDIR. Exits 1 if a run fails or the AWKs disagree.
#
# Usage: ruby time-rules.rb ENGINE RULES RUNS OUTDIR AWK... -- FACTS...

QUERY = ["covers(saved, Line)?", "covers(compared, Line)?",
         "covers(reset, Line)?"].join("\n")

split = ARGV.index("--")
if split.nil? || split < 5 || split == ARGV.size - 1
  abort("usage: time-rules.rb ENGINE RULES RUNS OUTDIR AWK... -- FACTS...")
end
engine, rules = ARGV[0, 2].map { |p| File.expand_path(p) }
runs = Integer(ARGV[2])
outdir = File.expand_path(ARGV[3])
awks = ARGV[4...split]
facts_files = ARGV.drop(split + 1).map { |p| File.expand_path(p) }

env = { "PATH" => "/usr/bin:/bin", "LC_ALL" => "C",
        "AWKLOG_FORMAT" => "tsv", "AWKLOG_SORT" => "1",
        "AWKLOG_WERROR" => "1", "AWKLOG_QUERY" => QUERY }
failed = false
facts_files.each do |facts|
  text = File.read(facts)
  count = ->(p) { text.scan(/^#{p}\([^)]*\)\.$/).size }
  puts "#{File.basename(facts)}: #{count.call('field')} fields, " \
       "#{count.call('owner')} owners, #{count.call('rule')} rules"
  first = nil
  awks.each do |awk|
    name = File.basename(awk)
    out = File.join(outdir, "#{File.basename(facts, '.dl')}-#{name}.out")
    err = File.join(outdir, "#{File.basename(facts, '.dl')}-#{name}.err")
    times = Array.new(runs) do
      start = Process.clock_gettime(Process::CLOCK_MONOTONIC)
      pid = Process.spawn(env, awk, "-f", engine, facts, rules,
                          unsetenv_others: true, in: File::NULL, out: out,
                          err: err)
      Process.wait(pid)
      elapsed = Process.clock_gettime(Process::CLOCK_MONOTONIC) - start
      unless $?.exitstatus.zero? && File.empty?(err)
        puts "  #{name}: run FAILED with exit #{$?.exitstatus}"
        failed = true
      end
      elapsed
    end
    puts "  #{name}: #{times.map { |t| format('%.3f', t) }.join(' ')}"
    rows = File.binread(out)
    if first.nil?
      first = rows
      blocks = rows.split("\n", -1).chunk_while { |a, b| !a.empty? && !b.empty? }
                   .reject { |chunk| chunk == [""] }.map(&:size)
      puts "  rows per block: #{blocks.join(', ')}"
    elsif rows != first
      puts "  #{name}: rows DIFFERENT from #{File.basename(awks.first)}"
      failed = true
    end
  end
end
exit(failed ? 1 : 0)

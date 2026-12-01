#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests analyze.rb, all.rb and table.rb on tiny synthetic exports and
# reports, nothing taken from a real recording:
#
# - a well-formed export, with ids and refs, a blocked sample, a sample
#   of the machine's setup, one of the bench's generator, a memory copy
#   whose caller the frame walk lost and entities in a name: the
#   categories, the ns split and the address histogram; and a sentinel
#   read as an empty backtrace;
# - malformed exports, each refused with a one-line diagnostic and exit
#   status 1: a ref to no earlier id, a close tag that matches nothing,
#   an element left open, a stray "<", a character reference out of
#   range, bytes that are not UTF-8, and an export with no samples;
# - malformed rows: a weight that is not a count of nanoseconds, a row
#   without one thread state or with two backtraces, a nameless frame;
# - all.rb refusing a recording whose report has two workload lines or
#   one it cannot read, and reading a fast-path set with a space;
# - table.rb refusing a table line it cannot read.
#
# Every run is bounded (research/test-support.rb).
#
#   ruby research/arrayprof/test-analyze.rb
#
# Each check prints one line. Exit status: 0 when every check passes, 1
# when one fails.

require "tmpdir"
require_relative "../test-support"

ANALYZE = File.join(__dir__, "analyze.rb")
ALL = File.join(__dir__, "all.rb")
TABLE = File.join(__dir__, "table.rb")

# One row of the time-profile table: its weight in ms, its thread state
# and its backtrace, each given as XML.
def row(weight, state, backtrace)
  "<row>#{weight}#{state}#{backtrace}</row>\n"
end

# An export holding rows.
def export(rows)
  "<?xml version=\"1.0\"?>\n<trace-query-result>\n<node>\n" \
    "<!-- synthetic -->\n#{rows.join}</node>\n</trace-query-result>\n"
end

# A backtrace of frames, each [name, address], none in cm2-bench.
def frames(*list)
  "<backtrace>" +
    list.map { |n, a| "<frame name=\"#{n}\" addr=\"#{a}\"/>" }.join +
    "</backtrace>"
end

# store_flag in cm2-bench, loaded at 0x4000, under receive_section, as
# xctrace writes a tagged backtrace: its frames directly inside it.
STORE_FLAG = "<tagged-backtrace id=\"3\">" \
             "<frame id=\"5\" name=\"store_flag\" addr=\"0x4100\">" \
             "<source line=\"1040\">" \
             "<path id=\"6\">/src/packed_engine.c</path>" \
             "</source><binary id=\"7\" name=\"cm2-bench\" " \
             "load-addr=\"0x4000\"/></frame>" \
             "<frame id=\"8\" name=\"receive_section\" addr=\"0x4200\">" \
             "<binary ref=\"7\"/></frame></tagged-backtrace>"
RUNNING = "<thread-state ref=\"2\"/>"
MS = "<weight ref=\"1\"/>"

GOOD = export([
  row("<weight id=\"1\">1000000</weight>",
      "<thread-state id=\"2\">Running</thread-state>", STORE_FLAG),
  row(MS, RUNNING, "<tagged-backtrace ref=\"3\"/>"),
  row(MS, RUNNING, frames(["_platform_memmove", "0x1"],
                          ["packed_step_alone", "0x2"])),
  row(MS, RUNNING, frames(["odd&#x41;&lt;", "0x3"])),
  row(MS, "<thread-state>Blocked</thread-state>",
      "<tagged-backtrace ref=\"3\"/>"),
  row(MS, RUNNING, frames(["next_lls", "0x4"])),
  row(MS, RUNNING, frames(["fill_memory", "0x5"], ["open_bench", "0x6"]))
])

def write(dir, name, text)
  path = File.join(dir, name)
  File.binwrite(path, text)
  path
end

def check_good(checks, dir)
  path = write(dir, "good.xml", GOOD)
  run = run_bounded(ANALYZE, ["-n", "400", "-a", "store_flag", path])
  problems = run_problems(run, "analyze.rb", status: 0, error: nil,
                          output: nil)
  checks.check("a well-formed export is read", problems.empty?,
               problems.join("; "))
  out = run.stdout
  {
    "the setup's sample is dropped" => "setup samples dropped: 1 ms",
    "running samples, the generator apart" =>
      "samples: 5 ms total, 4 ms excluding the untimed generator",
    "a ref reaches its id's element" =>
      "50.0%       2  kernel: STORE carry/flag (store_flag)",
    "a lost caller names the copy" =>
      "25.0%       1  kernel: LOADA/LOADB plane copies (bcopy)",
    "entities are replaced, names printable" => "25.0%       1  other: oddA<",
    "the ns split" => "200.0  kernel: STORE carry/flag (store_flag)",
    "the address histogram is unslid" => "0x100000100      2"
  }.each do |what, text|
    checks.check(what, out.include?(text), out[0, 400].inspect)
  end

  path = write(dir, "sentinel.xml", export([
    row("<weight>1000000</weight>", "<thread-state>Running</thread-state>",
        "<sentinel/>"),
    row("<weight>1000000</weight>", "<thread-state>Running</thread-state>",
        frames(["store_flag", "0x1"]))
  ]))
  run = run_bounded(ANALYZE, [path])
  ok = run.status&.zero? && run.stdout.include?("50.0%       1  other: \n")
  checks.check("a sentinel stands for an empty backtrace", ok,
               "#{run.ending}: #{run.stderr[0, 200].inspect}")
end

MALFORMED = {
  "a ref to no earlier id" => [
    export([row(MS, RUNNING, frames(["a", "0x1"]))]), /names no earlier id/
  ],
  "a close tag that matches nothing" => [
    "<a></b></a>", %r{</b> closes no element}
  ],
  "an element left open" => ["<a><b></b>", /<a> left open/],
  "a stray \"<\"" => ["<a>1 < 2</a>", /stray/],
  "a character reference out of range" => [
    "<a>&#1114112;</a>", /out of range/
  ],
  "a surrogate character reference" => ["<a>&#xd800;</a>", /out of range/],
  "bytes that are not UTF-8" => ["<a>\xff</a>".b, /not UTF-8/],
  "no samples" => [export([]), /no samples/],
  "a weight in exponent form" => [
    export([row("<weight>1e6</weight>", "<thread-state>Running</thread-state>",
                frames(["a", "0x1"]))]), /not a count of nanoseconds/
  ],
  "a negative weight" => [
    export([row("<weight>-5</weight>", "<thread-state>Running</thread-state>",
                frames(["a", "0x1"]))]), /not a count of nanoseconds/
  ],
  "a weight of 19 digits" => [
    export([row("<weight>#{'9' * 19}</weight>",
                "<thread-state>Running</thread-state>",
                frames(["a", "0x1"]))]), /not a count of nanoseconds/
  ],
  "a row without a thread state" => [
    export([row("<weight>1000000</weight>", "", frames(["a", "0x1"]))]),
    /a row with 0 state elements/
  ],
  "a row with two backtraces" => [
    export([row("<weight>1000000</weight>",
                "<thread-state>Running</thread-state>",
                frames(["a", "0x1"]) + frames(["b", "0x2"]))]),
    /a row with 2 frames elements/
  ],
  "a frame without a name" => [
    export([row("<weight>1000000</weight>",
                "<thread-state>Running</thread-state>",
                "<backtrace><frame addr=\"0x1\"/></backtrace>")]),
    /a frame without a name/
  ]
}.freeze

def check_malformed(checks, dir)
  MALFORMED.each_with_index do |(what, (text, pattern)), i|
    path = write(dir, "bad#{i}.xml", text)
    run = run_bounded(ANALYZE, [path])
    problems = run_problems(run, "analyze.rb", status: 1, error: pattern,
                            output: nil)
    problems << "stdout #{run.stdout[0, 100].inspect}" unless
      run.stdout.empty?
    checks.check("refused: #{what}", problems.empty?, problems.join("; "))
  end
end

def check_all(checks, dir)
  sub = File.join(dir, "two")
  Dir.mkdir(sub)
  write(sub, "x.xml", GOOD)
  write(sub, "x.bench.txt", "# report\narray-lls 1024 1 default 1 1024 " \
                            "300.0 3.3\narray-lls 1024 1 default 1 1024 " \
                            "310.0 3.2\n")
  run = run_bounded(ALL, [sub])
  ok = run.status == 1 && run.stderr.include?("2 workload lines") &&
       !File.exist?(File.join(sub, "x.report.txt"))
  checks.check("all.rb refuses a report with two workload lines", ok,
               "#{run.ending}: #{run.stderr[0, 200].inspect}")

  sub = File.join(dir, "garbled")
  Dir.mkdir(sub)
  write(sub, "x.xml", GOOD)
  write(sub, "x.bench.txt", "array-lls 1024 one default\n")
  run = run_bounded(ALL, [sub])
  ok = run.status == 1 && run.stderr.include?("cannot be read") &&
       !File.exist?(File.join(sub, "x.report.txt"))
  checks.check("all.rb refuses a workload line it cannot read", ok,
               "#{run.ending}: #{run.stderr[0, 200].inspect}")

  sub = File.join(dir, "one")
  Dir.mkdir(sub)
  write(sub, "x.xml", GOOD)
  write(sub, "x.bench.txt", "# report\narray-lls 1024 1 without " \
                            "array-packed 1 1024 400.0 2.5\n")
  run = run_bounded(ALL, [sub])
  report = File.join(sub, "x.report.txt")
  ok = run.status.zero? && File.exist?(report) &&
       File.read(report).include?("200.0  kernel: STORE carry/flag")
  checks.check("all.rb reads a fast-path set with a space", ok,
               "#{run.ending}: #{run.stderr[0, 200].inspect}")
end

def check_table(checks, dir)
  sub = File.join(dir, "table")
  Dir.mkdir(sub)
  write(sub, "x.report.txt", "Categories in ns per bundle:\n" \
                             "     200.0  kernel: STORE carry/flag " \
                             "(store_flag)\n  12x  garbled\n\n")
  run = run_bounded(TABLE, [sub, "x"])
  problems = run_problems(run, "table.rb", status: 1,
                          error: /line 2 of the table cannot be read/,
                          output: nil)
  checks.check("table.rb refuses a line it cannot read", problems.empty?,
               problems.join("; "))
end

checks = Checks.new
Dir.mktmpdir("test-analyze") do |dir|
  check_good(checks, dir)
  check_malformed(checks, dir)
  check_all(checks, dir)
  check_table(checks, dir)
end
exit(checks.finish)

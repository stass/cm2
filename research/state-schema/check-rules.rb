#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Check the state schema's rules under awklog, run as state-gen runs it
# (docs/design-state-schema.md 6.1, step 3): AWK -f ENGINE FACTS RULES,
# with standard input from /dev/null and an environment of exactly PATH,
# LC_ALL=C, AWKLOG_FORMAT=tsv, AWKLOG_SORT=1, AWKLOG_WERROR=1 and
# AWKLOG_QUERY holding the generator's three queries. Under each AWK:
#
#   clean       FACTS up to the line that begins "% Planted mistakes"
#               must pass: exit 0, nothing on standard error, and on
#               standard output exactly the rows of CLEAN_ROWS, three
#               blocks in query order, each but the last ended by one
#               empty line;
#   planted     the whole of FACTS must fail: exit 1, no query output,
#               and on standard error exactly the violations PLANTED
#               gives, each once: every planted schema line reported at
#               its constraint's line, and nothing else;
#   misspelled  RULES with a body predicate misspelled (has_hook read as
#               has_hok in the last constraint) and with a head misspelled
#               (is_array defined as is_arry) must each fail the clean
#               run: exit 1, no query output, and an error naming the
#               undefined predicate.
#
# Before any run it checks that PLANTED gives each constraint of RULES
# (each line that begins ":-") at least one mistake and names no other
# line, so the expectations fit the rules they run against. It prints
# each run's result, the clean rows and the violations under the first
# AWK, and whether every AWK wrote the same bytes. It writes its scratch
# files, the facts' two parts, the misspelled rules and each run's
# output, into OUTDIR, and exits 1 if any expectation above fails.
#
# Usage: ruby check-rules.rb ENGINE RULES FACTS OUTDIR AWK...

QUERY = ["covers(saved, Line)?", "covers(compared, Line)?",
         "covers(reset, Line)?"].join("\n")
MARKER = "% Planted mistakes"

# The clean part's rows: the schema lines of the fields in the saved,
# compared and reset sets, in that order.
CLEAN_ROWS = [
  [13, 14, 15, 16, 23, 25, 27, 29, 43, 44, 45, 51, 52, 55, 66, 70, 71,
   90, 91, 92],
  [13, 14, 15, 16, 23, 25, 27, 29, 43, 44, 45, 51, 52, 55, 66, 68, 70,
   71, 90, 91, 92],
  [13, 14, 15, 16, 23, 27, 29, 43, 44, 45, 51, 52, 55, 66, 68, 70, 71,
   90, 91, 92]
].freeze

# Each planted mistake's schema line, with the line of the constraint in
# RULES that must report it.
PLANTED = {
  110 => 28, 121 => 32, 130 => 33, 290 => 35, 140 => 37, 150 => 38,
  160 => 40, 170 => 41, 180 => 43, 190 => 45, 200 => 49, 211 => 50,
  220 => 51, 230 => 54, 240 => 55, 250 => 56, 260 => 58, 270 => 60,
  300 => 61, 310 => 62, 280 => 66, 321 => 66, 330 => 67
}.freeze

# Each misspelling: the rules' line, its misspelled form and the error
# the run must give.
MISSPELLINGS = {
  "body" => [":- live(O, _, Line), not has_hook(O, live).",
             ":- live(O, _, Line), not has_hok(O, live).",
             "error: undefined predicate has_hok/2"],
  "head" => ["is_array(O, F) :- array(O, F, _).",
             "is_arry(O, F) :- array(O, F, _).",
             "error: undefined predicate is_array/2"]
}.freeze

# One awklog run: its exit status, standard output and standard error.
# Every path is absolute, so awk takes no operand for an assignment.
def run(awk, engine, facts, rules, stem)
  env = { "PATH" => "/usr/bin:/bin", "LC_ALL" => "C",
          "AWKLOG_FORMAT" => "tsv", "AWKLOG_SORT" => "1",
          "AWKLOG_WERROR" => "1", "AWKLOG_QUERY" => QUERY }
  out = "#{stem}.out"
  err = "#{stem}.err"
  pid = Process.spawn(env, awk, "-f", engine, facts, rules,
                      unsetenv_others: true, in: File::NULL, out: out,
                      err: err)
  Process.wait(pid)
  [$?.exitstatus, File.binread(out), File.binread(err)]
end

# The [constraint line, schema line] pair of each line of standard error,
# or nil if a line is not a constraint's violation.
def violations(err)
  err.lines.map do |line|
    m = line.chomp.match(/:(\d+):\d+: error: constraint violated: (.*)\z/)
    v = m && m[2].match(/(?:\A|, )Line=(\d+)(?:,|\z)/)
    return nil if v.nil?
    [m[1].to_i, v[1].to_i]
  end
end

if ARGV.size < 5
  abort("usage: check-rules.rb ENGINE RULES FACTS OUTDIR AWK...")
end
engine, rules, facts, outdir = ARGV[0, 4].map { |p| File.expand_path(p) }
awks = ARGV.drop(4)

rules_text = File.read(rules)
constraints = rules_text.lines.each_with_index
                        .select { |line, _| line.start_with?(":-") }
                        .map { |_, i| i + 1 }
unplanted = constraints - PLANTED.values
unknown = PLANTED.values.uniq - constraints
unless unplanted.empty? && unknown.empty?
  abort("check-rules: PLANTED does not fit #{rules}: constraints without " \
        "a mistake #{unplanted.inspect}, lines that are no constraint " \
        "#{unknown.inspect}")
end
expected_rows = CLEAN_ROWS.map { |block| block.map { |n| "#{n}\n" }.join }
                          .join("\n")
expected_violations = PLANTED.map { |schema, rule| [rule, schema] }.sort

text = File.read(facts)
cut = text.index(/^#{Regexp.escape(MARKER)}/) or
  abort("check-rules: #{facts} has no line that begins \"#{MARKER}\"")
clean = File.join(outdir, "clean.dl")
File.write(clean, text[0, cut])
misspelled = MISSPELLINGS.to_h do |kind, (from, to, _)|
  abort("check-rules: no \"#{from}\" in #{rules}") unless rules_text.include?(from)
  path = File.join(outdir, "misspelled-#{kind}.dl")
  File.write(path, rules_text.sub(from, to))
  [kind, path]
end

failed = false
results = {}
awks.each do |awk|
  name = File.basename(awk)
  status, out, err = run(awk, engine, clean, rules,
                         File.join(outdir, "clean-#{name}"))
  ok = status.zero? && err.empty? && out == expected_rows
  puts "clean #{name}: exit #{status}, #{err.bytesize} bytes on standard " \
       "error, #{out == expected_rows ? 'the expected' : 'OTHER'} rows" \
       "#{ok ? '' : ' FAILED'}"
  failed ||= !ok
  results[[name, :clean]] = out
  status, out, err = run(awk, engine, facts, rules,
                         File.join(outdir, "planted-#{name}"))
  found = violations(err)
  ok = status == 1 && out.empty? && !found.nil? &&
       found.sort == expected_violations
  if found.nil?
    detail = "a line on standard error that is no violation"
  else
    missing = expected_violations - found
    extra = found - expected_violations
    repeated = found.tally.select { |_, n| n > 1 }.keys
    detail = "#{found.size} violations, missing #{missing.inspect}, " \
             "unexpected #{extra.inspect}, repeated #{repeated.inspect}"
  end
  puts "planted #{name}: exit #{status}, #{out.bytesize} bytes of output, " \
       "#{detail}#{ok ? '' : ' FAILED'}"
  failed ||= !ok
  results[[name, :planted]] = err
  misspelled.each do |kind, path|
    status, out, err = run(awk, engine, clean, path,
                           File.join(outdir, "misspelled-#{kind}-#{name}"))
    ok = status == 1 && out.empty? && err.include?(MISSPELLINGS[kind][2])
    puts "misspelled #{kind} #{name}: exit #{status}, #{out.bytesize} bytes " \
         "of output#{ok ? '' : ' FAILED'}"
    puts "  #{err.lines.first&.chomp}"
    failed ||= !ok
  end
end

first = File.basename(awks.first)
puts "--- clean rows under #{first}"
print results[[first, :clean]]
puts "--- violations under #{first}"
print results[[first, :planted]]
awks.drop(1).each do |awk|
  name = File.basename(awk)
  same = %i[clean planted].all? { |k| results[[name, k]] == results[[first, k]] }
  puts "#{name}: #{same ? 'same' : 'DIFFERENT'} rows and violations as #{first}"
  failed ||= !same
end
exit(failed ? 1 : 0)

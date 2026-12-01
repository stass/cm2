# SPDX-License-Identifier: BSD-2-Clause
#
# The refusals of state-gen, run by tests/tools/state-gen.sh from the
# tree's root as
#
#     ruby tests/tools/state-gen-cases.rb STATE_GEN CASES SCRATCH
#
# CASES is tests/data/state-gen/refusals.cases, whose header gives its
# format: crafted schemas, each refused by the reader at a line with a
# message, or by the rules with one violated constraint naming a line.
# To those this adds the cases a text file cannot hold well: each limit
# of the reader exceeded by one, and bytes that are not printable ASCII.
# Each case runs in its own output root, which it must leave empty.
# Prints one line per failure and a count, and exits 1 on any failure.

require "fileutils"
require "open3"

# The reader's limits (tools/gen/state_schema.h).
MAX_BYTES = 1024 * 1024
MAX_LINE = 1000
MAX_LINES = 10_000
MAX_OWNERS = 64
MAX_FIELDS = 512
MAX_MEMBERS = 512
MAX_RESET_KINDS = 8
MAX_VALUES = 256
MAX_ENUMS = 64
MAX_HEADERS = 32
NAME_MAX = 47

PRIVATE_PRELUDE = [
  "output tests/gen/case_types_gen.h tests/gen/case_gen.h " \
  "tests/gen/case_gen.c tests/gen/case_private_gen.inc",
  "uses support/schema_context.h",
  "context schema_context_t",
].freeze

Case = Struct.new(:name, :lines, :expect_line, :expect_message,
                  :violates, :rule, keyword_init: true)

RULES = "tools/gen/state.dl"

# The cases of the file, the prelude prepended unless a case is bare.
def read_cases(path)
  prelude = nil
  cases = []
  current = nil
  bare = false
  finish = lambda do
    next if current.nil?

    current.lines.pop while current.lines.last == ""
    current.lines = prelude + current.lines unless bare
    cases << current
  end
  File.readlines(path, chomp: true).each do |line|
    if (match = line.match(/\A== (\S+)\z/))
      if match[1] == "prelude"
        current = Case.new(name: "prelude", lines: [])
        prelude = current.lines
        next
      end
      if current&.name != "prelude"
        finish.call
      end
      current = Case.new(name: match[1], lines: [])
      bare = false
    elsif current.nil?
      next
    elsif current.name == "prelude"
      next if line.start_with?("#")

      current.lines << line unless line.empty?
    elsif line == "# bare"
      bare = true
    elsif (match = line.match(/\A# expect: (\d+): (.+)\z/))
      current.expect_line = Integer(match[1])
      current.expect_message = match[2]
    elsif (match = line.match(/\A# violates: (\d+) by (\d+)\z/))
      current.violates = Integer(match[1])
      current.rule = Integer(match[2])
    elsif line.start_with?("# ---")
      next
    else
      current.lines << line
    end
  end
  finish.call
  [prelude, cases]
end

# The cases of the limits, each one past the reader's bound.
def limit_cases(prelude)
  cases = []
  add = lambda do |name, lines, line, message, text: nil|
    cases << Case.new(name: name, lines: text || lines,
                      expect_line: line, expect_message: message)
  end

  padding = "#" * 79
  text = prelude.join("\n") + "\n"
  text += "#{padding}\n" while text.bytesize + 80 <= MAX_BYTES + 1
  text += "#" * (MAX_BYTES + 1 - text.bytesize - 1) + "\n"
  add.call("limit-bytes", nil, 0, "longer than #{MAX_BYTES} bytes",
           text: text)

  add.call("limit-line", prelude + ["#" * (MAX_LINE + 1)], 4,
           "longer than #{MAX_LINE} bytes")
  add.call("limit-lines", prelude + [""] * (MAX_LINES + 1 - prelude.size),
           MAX_LINES + 1, "more than #{MAX_LINES} lines")
  add.call("byte-control", prelude + ["# a\x01"], 4,
           "a byte 0x01 that is not printable ASCII")
  add.call("byte-high", prelude + ["# a\x80".b], 4,
           "a byte 0x80 that is not printable ASCII")

  owners = (0..MAX_OWNERS).flat_map do |i|
    ["owner o#{i}", "field f u8 role=canonical"]
  end
  add.call("limit-owners", prelude + owners, 4 + 2 * MAX_OWNERS,
           "more than #{MAX_OWNERS} owners")

  fields = (0..MAX_FIELDS).map { |i| "field f#{i} u8 role=canonical" }
  add.call("limit-fields", prelude + ["owner a"] + fields,
           5 + MAX_FIELDS, "more than #{MAX_FIELDS} fields in a")

  members = (0..MAX_MEMBERS).map { |i| "member m#{i} type=uint8_t" }
  add.call("limit-members", PRIVATE_PRELUDE + ["owner a struct=private"] +
           members, 5 + MAX_MEMBERS, "more than #{MAX_MEMBERS} members in a")

  kinds = (0..MAX_RESET_KINDS).map { |i| "reset r#{i}" }
  add.call("limit-reset-kinds", prelude + ["owner a"] + kinds,
           5 + MAX_RESET_KINDS,
           "more than #{MAX_RESET_KINDS} reset kinds in a")

  rules = (0..MAX_RESET_KINDS).map { |i| "reset.r#{i}=0" }.join(" ")
  add.call("limit-reset-rules", prelude +
           ["owner a", "field x u8 role=canonical #{rules}"], 5,
           "more than #{MAX_RESET_KINDS} reset rules")

  values = (0..MAX_VALUES).map { |i| "value v#{i}" }
  add.call("limit-values", prelude + ["enum e prefix=E_"] + values,
           5 + MAX_VALUES, "more than #{MAX_VALUES} values in e")

  enums = (0..MAX_ENUMS).flat_map do |i|
    ["enum e#{i} prefix=E#{i}_", "value v"]
  end
  add.call("limit-enums", prelude + enums, 4 + 2 * MAX_ENUMS,
           "more than #{MAX_ENUMS} enumerations")

  headers = (0..MAX_HEADERS).map { |i| "include h#{i}.h" }
  add.call("limit-headers", prelude + headers, 4 + MAX_HEADERS,
           "more than #{MAX_HEADERS} include lines")

  long_name = "a" * (NAME_MAX + 1)
  add.call("limit-name", prelude + ["owner #{long_name}"], 4,
           "owner name #{long_name} is not lowercase letters, digits " \
           "and _, starting with a letter, at most #{NAME_MAX} bytes")

  long_path = "#{'a' * 126}.h"
  add.call("limit-path", prelude + ["include #{long_path}"], 4,
           "path #{long_path} is malformed")
  cases
end

# Run one case in its own root; the failure, or nil.
def run_case(state_gen, scratch, kase)
  root = File.join(scratch, kase.name)
  FileUtils.mkdir_p(File.join(root, "tests", "gen"))
  schema = File.join(scratch, "#{kase.name}.schema")
  text = kase.lines.is_a?(String) ? kase.lines : kase.lines.join("\n") + "\n"
  File.binwrite(schema, text)

  output, status = Open3.capture2e(state_gen, "-I", "tests", "-o", root,
                                   schema)
  return "exit status #{status.exitstatus}, expected 1: #{output}" \
    unless status.exitstatus == 1

  left = Dir.glob(File.join(root, "**", "*"), File::FNM_DOTMATCH)
            .reject { |path| File.basename(path).match?(/\A\.\.?\z/) }
            .reject { |path| File.directory?(path) && %w[tests gen].include?(File.basename(path)) }
  return "left behind: #{left.join(' ')}" unless left.empty?

  if kase.violates
    reports = output.lines.grep(/constraint violated/)
    return "#{reports.size} constraint reports: #{output}" \
      unless reports.size == 1
    return "the report does not name line #{kase.violates}: #{output}" \
      unless reports[0].match?(/Line=#{kase.violates}\b/)
    return "the report is not of #{RULES}:#{kase.rule}: #{output}" \
      unless reports[0].include?("#{RULES}:#{kase.rule}:")
  else
    expected = "#{schema}:#{kase.expect_line}: #{kase.expect_message}\n"
    return "said #{output.inspect}, not #{expected.inspect}" \
      unless output == expected
  end
  nil
end

if ARGV.size != 3
  warn "usage: ruby #{$PROGRAM_NAME} state-gen cases scratch"
  exit 1
end
state_gen, cases_path, scratch = ARGV
prelude, cases = read_cases(cases_path)
cases += limit_cases(prelude)

failures = 0

# Every constraint of the rules, a line beginning ":-", has its case.
constraints = File.readlines(RULES).each_with_index
                  .select { |text, _| text.start_with?(":-") }
                  .map { |_, index| index + 1 }
uncovered = constraints - cases.map(&:rule).compact
unless uncovered.empty?
  puts "FAIL state-gen: no case for the constraints on lines " \
       "#{uncovered.join(', ')} of #{RULES}"
  failures += 1
end

cases.each do |kase|
  if kase.expect_message.nil? && kase.violates.nil?
    puts "FAIL state-gen #{kase.name}: no expectation"
    failures += 1
    next
  end
  failure = run_case(state_gen, scratch, kase)
  next if failure.nil?

  puts "FAIL state-gen #{kase.name}: #{failure}"
  failures += 1
end
puts "state-gen refusals: #{failures} of #{cases.size} cases failed" \
  if failures.positive?
puts "state-gen refusals: #{cases.size} cases ok" if failures.zero?
exit(failures.zero? ? 0 : 1)

#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the launcher configuration (tools/frontend/lib/cm2fe/config.rb)
# and the reader of cm2-emu config's output (emu.rb):
#
# - the syntax layer on the shared corpus tests/data/config-syntax/,
#   which cm2-emu's C parser runs too, so the two readers cannot drift
#   apart; the corpus is skipped, with a message, while it is absent, and
#   the corpus runner itself is checked on a corpus written here that
#   covers every rule;
# - each frontend. key's rule, with values inside and outside it, and the
#   key layer's rules (missing, repeated and unknown keys, machine. keys
#   that are not names), each refusal naming the line;
# - the -s flags following the machine. lines in the file's order, and
#   the shipped configurations passing the reader;
# - the parser of cm2-emu config's output, on crafted output and on the
#   golden files tests/data/NAME.config-out that cm2-emu's own tests
#   write, when they exist.
#
#     ruby tests/frontend-tools/test-launcher-config.rb

require_relative "support"
require "cm2fe/config"
require "cm2fe/emu"
require "tmpdir"

Config = Cm2fe::Config
Emu = Cm2fe::Emu
CORPUS_DIR = File.expand_path("../data/config-syntax", __dir__)
DATA_DIR = File.expand_path("../data", __dir__)
SHIPPED_DIR = File.join(TOOLS_DIR, "conf")

# ---- The syntax corpus ----------------------------------------------------

# What the syntax layer makes of a case: its entries, one "entry LINE KEY
# VALUE" line each, or the one line "error LINE RULE".
def syntax_outcome(text)
  Config.read_entries(text).map do |entry|
    "entry #{entry.line} #{entry.key} #{entry.value}"
  end
rescue Config::Malformed => e
  ["error #{e.line} #{e.rule}"]
end

# Run every NAME.conf of dir against its NAME.expect. Returns the failed
# cases' descriptions and the rules the cases' errors name.
def run_corpus(dir)
  failures = []
  rules_covered = []
  Dir.glob(File.join(dir, "*.conf")).sort.each do |conf|
    expect_path = conf.sub(/\.conf\z/, ".expect")
    unless File.exist?(expect_path)
      failures << "#{File.basename(conf)}: no .expect file"
      next
    end
    expected = File.read(expect_path).split("\n")
    actual = syntax_outcome(File.binread(conf))
    expected.each do |line|
      rules_covered << line.split[2] if line.start_with?("error ")
    end
    next if actual == expected

    failures << "#{File.basename(conf)}: expected #{expected.inspect}, " \
                "got #{actual.inspect}"
  end
  [failures, rules_covered.uniq]
end

# A corpus written here, one case per rule and per accepted form.
OWN_CASES = {
  "entries" => ["# a comment line\nmodel cm-2\n\n" \
                "  clock-hz\t7000000  # a comment after a value\n",
                "entry 2 model cm-2\nentry 4 clock-hz 7000000\n"],
  "no-final-newline" => ["model cm-2", "entry 1 model cm-2\n"],
  "empty" => ["", ""],
  "file-size" => ["#{"# filler\n" * 7282}model cm-2\n", "error 0 file-size\n"],
  "line-length" => ["model cm-2\n#{'#' * 257}\n", "error 2 line-length\n"],
  "line-length-limit" => ["#{'#' * 256}\n", ""],
  "byte" => ["model cm-2\r\n", "error 1 byte\n"],
  "byte-in-comment" => ["# caf\xc3\xa9\n", "error 1 byte\n"],
  "no-value" => ["model cm-2\nclock-hz # none\n", "error 2 no-value\n"],
  "extra-token" => ["model cm-2 cm-200\n", "error 1 extra-token\n"]
}.freeze

Dir.mktmpdir("launcher-config-test") do |scratch|
  OWN_CASES.each do |name, (text, expect)|
    File.binwrite(File.join(scratch, "#{name}.conf"), text)
    File.write(File.join(scratch, "#{name}.expect"), expect)
  end
  failures, covered = run_corpus(scratch)
  check("the corpus runner passes the cases written here", failures.empty?,
        failures.join("\n"))
  check("the cases written here cover every syntax rule",
        (Config::SYNTAX_RULES - covered).empty?, Config::SYNTAX_RULES - covered)

  File.write(File.join(scratch, "entries.expect"), "entry 2 model cm-3\n")
  failures, = run_corpus(scratch)
  check("the corpus runner reports a case whose outcome differs",
        failures.any? { |failure| failure.start_with?("entries.conf") })
end

if Dir.exist?(CORPUS_DIR)
  failures, covered = run_corpus(CORPUS_DIR)
  check("every case of tests/data/config-syntax/ gives its outcome",
        failures.empty?, failures.join("\n"))
  check("tests/data/config-syntax/ has a case for every syntax rule",
        (Config::SYNTAX_RULES - covered).empty?, Config::SYNTAX_RULES - covered)
else
  puts "skip: tests/data/config-syntax/ is absent; it is the corpus " \
       "cm2-emu's C configuration tests share with this one, so it is not run"
end

# ---- The key layer ------------------------------------------------------

SHIPPED_TEXT = File.read(File.join(SHIPPED_DIR, "cm2-8k.conf"))

# The shipped file with one line replaced (by its key) or dropped (nil),
# or with extra lines appended.
def variant(replacements = {}, append = [])
  lines = SHIPPED_TEXT.split("\n").map do |line|
    key = line.split.first
    replacements.key?(key) ? replacements[key] : line
  end
  (lines.compact + append).join("\n") + "\n"
end

def refusal(text)
  Config.parse(text)
  nil
rescue Config::Refused => e
  e.message
end

def frontend_value_refused?(key, value)
  !refusal(variant(key => "#{key} #{value}")).nil?
end

# The shipped configurations, one for each machine the front end
# supports. Each is given by the settings in which it differs from the
# first machine, the one tests/data/cm2-8k.conf gives cm2-emu's own tests.
#
# The larger machines are full sections of 16,384 processors, one
# sequencer per section: cm2-16k.conf has one section, cm2-32k.conf two
# and the whole machine, cm2-64k.conf, four. Each keeps the first
# machine's one FEBI unit, memory and FPU: one front end can attach the
# whole machine, and where it has several sequencers, they form one
# gang. cm2-8k-wtl3132.conf is the first machine with a WTL3132 FPU in
# every node.
SHIPPED_MACHINES = {
  "cm2-8k.conf" => {},
  "cm2-8k-wtl3132.conf" => { "fpu" => "wtl3132" },
  "cm2-16k.conf" => { "processors" => "16384" },
  "cm2-32k.conf" => { "processors" => "32768", "sequencers" => "2" },
  "cm2-64k.conf" => { "processors" => "65536", "sequencers" => "4" }
}.freeze

# The KEY=VALUE flags of a file's machine. lines, in the file's order, as
# read apart from the launcher's parser.
def machine_lines_as_flags(text)
  text.lines.grep(/\Amachine\./).map do |line|
    key, value = line.split
    "#{key.delete_prefix('machine.')}=#{value}"
  end
end

# Every file but a hidden one, such as a desktop's .DS_Store.
shipped_names = Dir.children(SHIPPED_DIR).sort.reject do |name|
  name.start_with?(".")
end
check("the shipped configurations are #{SHIPPED_MACHINES.keys.join(', ')}",
      shipped_names == SHIPPED_MACHINES.keys.sort, shipped_names.inspect)

# The first machine's settings as KEY=VALUE flags, from the cm2
# configuration file of cm2-emu's tests, whose every line but a comment
# is a key and its value.
first_flags = File.read(File.join(DATA_DIR, "cm2-8k.conf")).lines
                  .grep(/\A[a-z]/).map { |line| line.split.join("=") }
SHIPPED_MACHINES.each do |name, differences|
  path = File.join(SHIPPED_DIR, name)
  next unless File.exist?(path)

  refused = raised(Config::Refused) { Config.read(path) }
  check("shipped #{name} passes the reader", refused.nil?, refused&.message)
  next if refused

  launcher = Config.read(path)
  check("shipped #{name} names the 600MP, 64 MiB, cmfe and 3600 s",
        [launcher.machine.name, launcher.memory_mib, launcher.hostname,
         launcher.time_report_s] == ["ss-600mp", 64, "cmfe", 3600])
  flags = launcher.machine_settings.map(&:flag)
  check("shipped #{name}: the -s flags follow the machine. lines in the " \
        "file's order",
        flags == machine_lines_as_flags(File.read(path)), flags)
  expected = first_flags.map do |flag|
    key = flag.split("=").first
    differences.key?(key) ? "#{key}=#{differences[key]}" : flag
  end
  described = differences.map { |key, value| "#{key} #{value}" }
  check("shipped #{name} is the first machine of tests/data/cm2-8k.conf " \
        "#{described.empty? ? 'unchanged' : "with #{described.join(', ')}"}",
        flags == expected, flags)
end

shuffled = variant({ "machine.fpu" => nil, "machine.model" => nil },
                   ["machine.fpu none", "machine.model cm-2"])
check("moving machine. lines moves their flags",
      Config.parse(shuffled).machine_settings.map(&:flag).last(2) ==
      ["fpu=none", "model=cm-2"])

passing_names = %w[a cmfe cm-2 tt nil0 hosts localhost2] << "a#{'b' * 62}"
passing_names.each do |name|
  check("host name #{name[0, 12]} (#{name.size} characters) passes",
        !frontend_value_refused?("frontend.hostname", name))
end
["a#{'b' * 63}", "2cm", "cm-", "-cm", "CMFE", "cm.fe", "cm_fe"].each do |name|
  message = refusal(variant("frontend.hostname" => "frontend.hostname #{name}"))
  check("host name #{name[0, 12]} (#{name.size} characters) is refused, " \
        "naming the rule",
        message&.include?("lowercase letters, digits and hyphens"), message)
end
# nil and t, which cm-update-config reads as Lisp's constants, and host,
# localhost and loghost, the other names of the guest's generated
# /etc/hosts.
%w[nil t host localhost loghost].each do |name|
  message = refusal(variant("frontend.hostname" => "frontend.hostname #{name}"))
  reserved = /\Aline \d+: frontend.hostname "#{name}" is a reserved name/
  check("host name #{name} is refused as a reserved name, naming the line",
        message&.match?(reserved), message)
end
message = refusal(variant("frontend.hostname" => "frontend.hostname"))
check("an empty host name is refused as a key without a value",
      message&.include?("no-value"), message)

time_reports = { 59 => true, 60 => false, 43_200 => false, 43_201 => true,
                 "060" => true, "+60" => true }
time_reports.each do |value, refused|
  check("time-report-s #{value} is #{refused ? 'refused' : 'accepted'}",
        frontend_value_refused?("frontend.time-report-s", value) == refused)
end

check("the machine table's one machine is accepted",
      !frontend_value_refused?("frontend.machine", "ss-600mp"))
message = refusal(variant("frontend.machine" => "frontend.machine ss-10"))
check("a machine the table lacks is refused, naming the line",
      message&.match?(/\Aline \d+: frontend.machine "ss-10" is not one of/),
      message)
[32, 128, 0].each do |size|
  message = refusal(variant("frontend.memory-mib" =>
                            "frontend.memory-mib #{size}"))
  expected = /\Aline \d+: frontend.memory-mib #{size} is not a size/
  check("memory-mib #{size}, which the table does not list, is refused, " \
        "naming the line",
        message&.match?(expected), message)
end
message = refusal(variant("frontend.memory-mib" => "frontend.memory-mib 064"))
check("memory-mib with a leading zero is refused",
      message&.include?("leading zeros"), message)

message = refusal(variant({}, ["frontend.bus-timer-ns 204800"]))
check("frontend.bus-timer-ns is an unknown key",
      message&.include?("unknown key frontend.bus-timer-ns"), message)
message = refusal(variant({}, ["model cm-2"]))
check("a key of neither kind is refused, naming the line",
      message&.match?(/\Aline \d+: unknown key model/), message)
message = refusal(variant({}, ["frontend.hostname other"]))
check("a repeated key is refused, naming both lines",
      message&.match?(
        /repeated key frontend.hostname, first given on line \d+/
      ),
      message)
message = refusal(variant({}, ["machine.fpu none"]))
check("a repeated machine. key is refused",
      message&.include?("repeated key machine.fpu"), message)
message = refusal(variant("frontend.time-report-s" => nil))
check("a missing frontend. key is refused",
      message == "missing key frontend.time-report-s", message)
["machine.Model", "machine.", "machine.febi_units", "machine.a.b"].each do |key|
  message = refusal(variant({}, ["#{key} 1"]))
  check("#{key} is not a machine key name",
        message&.include?("is not a name"), message)
end
message = refusal("frontend.machine ss-600mp\nfrontend.memory-mib 64\n" \
                  "frontend.hostname cmfe\nfrontend.time-report-s 3600\n")
check("a file without machine. keys is refused",
      message&.include?("no machine. key"), message)
message = refusal(variant({}, ["machine.model cm-2 extra"]))
check("a syntax error reaches the key layer's refusal with its rule",
      message&.match?(/\Aline \d+: .*\(extra-token\)\z/), message)

Dir.mktmpdir("launcher-config-test") do |scratch|
  path = File.join(scratch, "bad.conf")
  File.write(path, variant("frontend.memory-mib" => "frontend.memory-mib 63"))
  message = raised(Config::Refused) { Config.read(path) }&.message
  check("a refusal from a file leads with the file's path",
        message&.start_with?("#{path}: line "), message)
  big = File.join(scratch, "big.conf")
  File.write(big, "#" * (Config::FILE_MAX_BYTES + 1))
  message = raised(Config::Refused) { Config.read(big) }&.message
  check("a file over 64 KiB is refused before it is read",
        message&.include?("65536-byte limit"), message)
  message = raised(Config::Refused) { Config.read(scratch) }&.message
  check("a directory in the configuration's place is refused",
        message&.include?("not a regular file"), message)
end

# ---- cm2-emu config's output --------------------------------------------

CONFIG_OUTPUT = <<~TEXT
  cm2-config 2
  config-sha256 #{'5a' * 32}
  key model cm-2
  key febi-units 1
  felink-window 8388608 65536 0x2000000000000000
  quantum-ns 1000000
TEXT

info = Emu.parse_config(CONFIG_OUTPUT)
check("cm2-emu config's output gives the window, mask, quantum " \
      "and keys",
      [info.window_base, info.window_size, info.am_mask, info.quantum_ns,
       info.keys, info.config_sha256] ==
      [8_388_608, 65_536, 1 << 61, 1_000_000,
       [%w[model cm-2], %w[febi-units 1]], "5a" * 32])

def config_output_refusal(text)
  Emu.parse_config(text)
  nil
rescue Emu::Refused => e
  e.message
end

lines = CONFIG_OUTPUT.split("\n")
# The output with its felink-window line replaced by window.
with_window = ->(window) { [*lines.first(4), window, *lines.drop(5)] }
{
  "another version" => ["cm2-config 3", *lines.drop(1)],
  "an instruction-ns line" => [*lines, "instruction-ns 64"],
  "a line out of order" =>
    [lines[0], lines[1], lines[2], lines[4], lines[3], *lines.drop(5)],
  "an unknown line" => [*lines, "felink-credit 4"],
  "no key line" => [lines[0], lines[1], *lines.drop(4)],
  "a short hash" => [lines[0], "config-sha256 #{'5a' * 31}", *lines.drop(2)],
  "an uppercase mask" =>
    with_window.call("felink-window 8388608 65536 0X2000000000000000"),
  "a zero window size" =>
    with_window.call("felink-window 8388608 0 0x2000000000000000"),
  "a window past 2^32" =>
    with_window.call("felink-window 4294901760 131072 0x2000000000000000"),
  "a zero quantum" => [*lines.first(5), "quantum-ns 0"],
  "a key value holding #" =>
    [lines[0], lines[1], "key model cm#2", *lines.drop(3)],
  "two spaces" => [lines[0], lines[1], "key  model cm-2", *lines.drop(3)]
}.each do |name, output_lines|
  message = config_output_refusal("#{output_lines.join("\n")}\n")
  check("cm2-emu config output with #{name} is refused", !message.nil?, message)
end
# Version 1's first line before a body version 2 accepts: refused for the
# version alone.
message = config_output_refusal(
  "#{['cm2-config 1', *lines.drop(1)].join("\n")}\n"
)
check("cm2-emu config output of version 1 is refused for its version",
      message&.include?("first line is \"cm2-config 1\", not " \
                        "\"cm2-config 2\""), message)
check("cm2-emu config output without its final line feed is refused",
      !config_output_refusal(CONFIG_OUTPUT.chomp).nil?)
check("empty cm2-emu config output is refused", !config_output_refusal("").nil?)

goldens = Dir.glob(File.join(DATA_DIR, "*.config-out")).sort
if goldens.empty?
  puts "skip: no tests/data/*.config-out golden files; cm2-emu's C " \
       "configuration tests write them, so the parser is not run on them"
else
  goldens.each do |path|
    text = File.read(path)
    info = raised(Emu::Refused) { Emu.parse_config(text) }
    check("golden #{File.basename(path)} parses", !info.is_a?(Exception),
          info&.message)
    next if info.is_a?(Exception)

    parsed = Emu.parse_config(text)
    key_lines = text.lines.grep(/\Akey /).map { |line| line.split[1, 2] }
    check("golden #{File.basename(path)} gives the key lines it holds",
          parsed.keys == key_lines)
  end
end

finish("test-launcher-config")

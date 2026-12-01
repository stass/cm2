# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# jsonprobe.rb: how JSON.parse's max_nesting bounds the depth of what it
# parses, and what it makes of U+0000 in a string. Scratch measurement
# for docs/host-measurements.md section 10, for the QMP reader's limits
# in docs/design-snapshot.md 6.8; outside the build and make check.
#
#   ruby research/launcher/jsonprobe.rb
#
# Prints one line per finding.

require "json"

puts "json #{JSON::VERSION}"
[63, 64, 65, 66, 100].each do |depth|
  ["empty", "holding 1"].each do |inner|
    text = ("[" * depth) + (inner == "empty" ? "" : "1") + ("]" * depth)
    begin
      JSON.parse(text, max_nesting: 64)
      puts "arrays nested #{depth} deep, innermost #{inner}: parsed"
    rescue JSON::NestingError => e
      puts "arrays nested #{depth} deep, innermost #{inner}: " \
           "#{e.class}: #{e.message}"
    end
  end
end
value = JSON.parse('{"a":"\u0000"}')["a"]
puts "a string holding \\u0000: #{value.bytes.inspect}"

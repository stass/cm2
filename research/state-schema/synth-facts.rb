#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Write facts shaped like one state schema file, as state-gen's reader
# writes them (docs/design-state-schema.md 5.7), for timing the rules
# with time-rules.rb. The output is a function of FIELDS alone, with no
# random choice, so it regenerates byte for byte.
#
# First come the declarations "p(...) :- p(...)." of every predicate the
# reader feeds. Then FIELDS fields: FIELDS - 4 in generated owners of at
# most 20 fields each, and 4 in a private root. Each generated owner has
# the relations and reset hooks and the reset kinds power_up and host,
# and every canonical and transient field in it has one rule per kind.
# With f a field's position in its owner, counted from 0:
#
#   - f mod 10 = 5, from the second owner on: the field holds the owner
#     before it, nested at power-up and kept by host, and at f = 15 is an
#     array;
#   - otherwise f mod 7 = 3 is transient, with a restore value, and else
#     f mod 11 = 4 is a parameter, with no rules; the rest are canonical;
#   - f mod 13 = 11 or 12 is a bool, every other field unsigned; an
#     unsigned field at f mod 9 = 8 is an array; a canonical field at
#     f mod 4 = 0 has a check; a canonical bool at f mod 13 = 12 has an
#     unless naming the bool before it;
#   - the power-up rule is zero, the host rule keep at even f and a value
#     at odd f.
#
# The private root holds the last generated owner in a live array, a
# count, an array whose length the count holds, and a transient flag with
# its restore value.
#
# Usage: ruby synth-facts.rb FIELDS > facts.dl    (FIELDS at least 5)

DECLARATIONS = <<~DL
  owner(O, Form, Line) :- owner(O, Form, Line).
  hook(O, H, Line) :- hook(O, H, Line).
  reset_kind(O, K, Line) :- reset_kind(O, K, Line).
  field(O, F, K, R, Line) :- field(O, F, K, R, Line).
  array(O, F, Line) :- array(O, F, Line).
  nests(O, F, N, Line) :- nests(O, F, N, Line).
  rule(O, F, K, R, Line) :- rule(O, F, K, R, Line).
  restore(O, F, Line) :- restore(O, F, Line).
  checked(O, F, Line) :- checked(O, F, Line).
  live(O, F, Line) :- live(O, F, Line).
  unless(O, F, G, Line) :- unless(O, F, G, Line).
  length(O, F, G, Line) :- length(O, F, G, Line).
  member(O, M, Line) :- member(O, M, Line).
DL

fields = Integer(ARGV.fetch(0) { abort("usage: synth-facts.rb FIELDS") })
abort("synth-facts: FIELDS must be at least 5") if fields < 5

puts DECLARATIONS
line = 1
owner = 0
left = fields - 4
while left.positive?
  count = [left, 20].min
  o = "o#{owner}"
  puts "owner(#{o}, generated, #{line})."
  puts "hook(#{o}, relations, #{line})."
  puts "hook(#{o}, reset, #{line})."
  line += 1
  %w[power_up host].each do |kind|
    puts "reset_kind(#{o}, #{kind}, #{line})."
    line += 1
  end
  count.times do |f|
    name = "f#{f}"
    if (f % 10) == 5 && owner.positive?
      puts "field(#{o}, #{name}, owner, canonical, #{line})."
      puts "nests(#{o}, #{name}, o#{owner - 1}, #{line})."
      puts "array(#{o}, #{name}, #{line})." if f == 15
      puts "rule(#{o}, #{name}, power_up, nested, #{line})."
      puts "rule(#{o}, #{name}, host, keep, #{line})."
      line += 1
      next
    end
    role = if (f % 7) == 3 then "transient"
           elsif (f % 11) == 4 then "parameter"
           else "canonical"
           end
    kind = [11, 12].include?(f % 13) ? "bool" : "uint"
    puts "field(#{o}, #{name}, #{kind}, #{role}, #{line})."
    puts "array(#{o}, #{name}, #{line})." if (f % 9) == 8 && kind == "uint"
    puts "restore(#{o}, #{name}, #{line})." if role == "transient"
    puts "checked(#{o}, #{name}, #{line})." if role == "canonical" && (f % 4).zero?
    if (f % 13) == 12 && role == "canonical"
      puts "unless(#{o}, #{name}, f#{f - 1}, #{line})."
    end
    unless role == "parameter"
      puts "rule(#{o}, #{name}, power_up, zero, #{line})."
      puts "rule(#{o}, #{name}, host, #{f.even? ? 'keep' : 'value'}, #{line})."
    end
    line += 1
  end
  left -= count
  owner += 1
end

last = "o#{owner - 1}"
puts "owner(root, private, #{line})."
puts "hook(root, live, #{line})."
line += 1
puts "member(root, items, #{line})."
line += 1
puts "member(root, words, #{line})."
line += 1
puts "field(root, item, owner, canonical, #{line})."
puts "array(root, item, #{line})."
puts "live(root, item, #{line})."
puts "nests(root, item, #{last}, #{line})."
line += 1
puts "field(root, count, uint, canonical, #{line})."
line += 1
puts "field(root, word, uint, canonical, #{line})."
puts "array(root, word, #{line})."
puts "length(root, word, count, #{line})."
line += 1
puts "field(root, dirty, bool, transient, #{line})."
puts "restore(root, dirty, #{line})."

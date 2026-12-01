#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Write a synthetic control-store image of random microwords, for the
# listing and differential tests of the microword decoder
# (docs/design-microword.md section 11.4).
#
#     ruby tests/tools/synthetic-cs.rb SEED WORDS OUTPUT
#
# The image has the layout of paris-ucode.cs (docs/cm2-manual.md section
# 15.2): the primary and the alternate map, each a little-endian 32-bit
# count of 65,536 and as many little-endian 32-bit pool indices, then the
# pool, a count of halfwords and WORDS microwords of eight little-endian
# 16-bit halfwords each. The pool's bits and the maps come from a
# generator seeded with SEED, so a run is reproducible. Each map leaves
# about one address in sixteen unused (0xFFFFFFFF) and names a random pool
# word at every other address. Random words break the field table's rules
# often, so the image exercises the fault comments too.

ADDRESSES = 65_536
UNUSED = 0xffffffff
HALFWORDS_PER_WORD = 8
MAX_WORDS = 2 * ADDRESSES

def usage
  warn "usage: ruby #{$PROGRAM_NAME} SEED WORDS OUTPUT"
  exit 1
end

usage unless ARGV.size == 3 && ARGV[0].match?(/\A\d{1,10}\z/) &&
             ARGV[1].match?(/\A\d{1,6}\z/)
seed = ARGV[0].to_i
words = ARGV[1].to_i
usage unless words.between?(1, MAX_WORDS)

random = Random.new(seed)
image = +""
2.times do
  map = Array.new(ADDRESSES) do
    random.rand(16).zero? ? UNUSED : random.rand(words)
  end
  image << [ADDRESSES].pack("V") << map.pack("V*")
end
image << [words * HALFWORDS_PER_WORD].pack("V")
image << random.bytes(words * 2 * HALFWORDS_PER_WORD)
File.binwrite(ARGV[2], image)

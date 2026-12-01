#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Test lfasl.rb against crafted fasl files.
#
#   test-lfasl.rb
#
# The test writes each crafted file into a private temporary directory, runs
# lfasl.rb from this file's directory with the same Ruby, and checks the
# exit status, that a refused file ends in a one-line diagnostic, and that
# standard output holds only printable ASCII. The files are built here from
# the format notes in lfasl.rb's header; nothing is taken from the recovered
# material. Each run is bounded (see run_bounded in test-support.rb): a
# run that exceeds a bound is killed, and the check fails. Each check prints
# one line.
#
# Exit status: 0 when every check passes, 1 when one fails, 2 when the test
# cannot run.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6. The
# file must therefore parse under that Ruby: no endless method definitions.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "test-lfasl.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "tmpdir"
require_relative "test-support"

TOOL = File.join(__dir__, "lfasl.rb")
USAGE_STATUS = 2                # lfasl.rb's exit status for a usage error
REFUSED_STATUS = 2              # and for a file it refuses
# lfasl.rb's cap on the objects of a file, numbering prefixes and
# references included.
MAX_OBJECTS = 1 << 20

# Builders for the fasl format of lfasl.rb's header.
module Fasl
  HEADER = "FASL FILE:\nFASL version 4.001, crafted by test-lfasl.rb\n" \
           "BINARY DATA FOLLOWS:\n".b
  IN_PACKAGE, CALL, FUNCTION, CODE, FINISH = 0x4b, 0x47, 0x34, 0x35, 0x3a
  # What follows STOP: a byte, the trailer text and a byte.
  TRAILER = "\nEND OF FASL DATA\n".b
  NIL, PACKAGE, DEFINE, FUNCALL, EVAL = 0x03, 0x4c, 0x33, 0x36, 0x37
  # Symbol opcodes: current package, keyword, uninterned, inherited, and
  # the packages LISP, LUCID-COMMON-LISP and LUCID-RUNTIME-SUPPORT.
  SYMBOL, KEYWORD, UNINTERNED, INHERITED = 0x22, 0x23, 0x21, 0x50
  LISP_SYMBOL, LCL_SYMBOL, LRS_SYMBOL = 0x51, 0x52, 0x53
  QUALIFIED, SHADOWING = 0x4f, 0x54
  # The numbering prefixes: 0x01 numbers the next object, 0x02 does not,
  # and 0x45 leaves its numbering to its kind.
  MEMORIZE, DO_NOT_MEMORIZE, CONTENTS = "\x01".b, "\x02".b, "\x45".b
  # What the compiler writes before a constant that takes an index.
  SHARE = CONTENTS + MEMORIZE

  def self.byte(value)
    [value].pack("C")
  end

  # An in-package item naming the object given as bytes: a convenient way
  # to make the reader decode, remember and print one object.
  def self.in_package(object)
    byte(IN_PACKAGE) + object
  end

  # A structure: its type and slot values, all objects.
  def self.structure(type, *slots)
    "\x24".b + length(slots.size) + type + slots.join.b
  end

  # A simple vector of objects.
  def self.vector(*objects)
    "\x1f".b + length(objects.size) + objects.join.b
  end

  # A length: one byte below 0xfd, else 0xfd, 0xfe or 0xff and a
  # big-endian value of 2, 3 or 4 bytes.
  def self.length(n)
    if n < 0xfd then byte(n)
    elsif n <= 0xffff then "\xfd".b + [n].pack("n")
    elsif n <= 0xffffff then "\xfe".b + [n].pack("N")[1, 3]
    else "\xff".b + [n].pack("N")
    end
  end

  def self.string(text)
    "\x1e".b + length(text.bytesize) + text.b
  end

  # A string of 1-7 characters, its length given by the opcode.
  def self.short_string(text)
    byte(0x16 + text.bytesize) + text.b
  end

  # A character, by its code.
  def self.character(code)
    "\x15".b + byte(code)
  end

  # A byte specifier.
  def self.bytespec(size, position)
    "\x46".b + length(size) + length(position)
  end

  # A package named by the object name.
  def self.package(name)
    byte(PACKAGE) + name
  end

  # A symbol given as a package object, whether it was external there, and
  # its name.
  def self.qualified(package, name, external: true, opcode: QUALIFIED)
    byte(opcode) + package + byte(external ? 1 : 0) +
      length(name.bytesize) + name.b
  end

  # The big-endian bytes of a non-negative integer, none for zero.
  def self.magnitude(value)
    hex = value.zero? ? "" : value.to_s(16)
    [hex.size.odd? ? "0#{hex}" : hex].pack("H*")
  end

  # A positive bignum of the given magnitude bytes.
  def self.bignum(magnitude)
    "\x0d".b + length(magnitude.bytesize) + magnitude.b
  end

  # A float of opcode 0x0f-0x12: the exponent's magnitude in two bytes,
  # then the significand as a length and its bytes.
  def self.float(opcode, exponent, significand)
    bytes = magnitude(significand)
    byte(opcode) + [exponent].pack("n") + length(bytes.bytesize) + bytes
  end

  def self.symbol(name, opcode: SYMBOL)
    byte(opcode) + length(name.bytesize) + name.b
  end

  # A symbol of the LISP package.
  def self.lisp(name)
    symbol(name, opcode: LISP_SYMBOL)
  end

  def self.fixnum(value)
    byte(0x3c + value)
  end

  # A specialized vector: its length, its element type (an object) and its
  # data bytes.
  def self.byte_vector(count, type, data)
    "\x4e".b + length(count) + type + data.b
  end

  # The first index that the reference opcodes 0x80-0xfe cannot reach.
  FIRST_BIG_INDEX = 127 * 256

  # A reference: 0xfe - k and the index byte for index 256k + byte, or
  # big_reference above them.
  def self.reference(index)
    return big_reference(index) if index >= FIRST_BIG_INDEX

    byte(0xfe - (index / 256)) + byte(index % 256)
  end

  # A reference past the reference opcodes: 0xff and the offset i from
  # FIRST_BIG_INDEX in 2 bytes, or 0xfffe and i in 3 bytes, or 0xffff and
  # i in 4. size picks the form; by default the shortest that holds i.
  def self.big_reference(index, size: nil)
    i = index - FIRST_BIG_INDEX
    size ||= if i <= 0xfffd then 2
             elsif i <= 0xffffff then 3
             else 4
             end
    escape = { 2 => "", 3 => "\xff\xfe", 4 => "\xff\xff" }.fetch(size)
    "\xff".b + escape.b + [i].pack("N")[(4 - size)..]
  end

  # A list: 0x25-0x2d for 1-9 objects, else 0x2e and the length.
  def self.list(*objects)
    head = if objects.size.between?(1, 9) then byte(0x24 + objects.size)
           else "\x2e".b + length(objects.size)
           end
    head + objects.join.b
  end

  # A LIST* of the objects, the last its final cdr: 0x2f-0x31 for 1-3
  # objects before it, else 0x32 and the count of all the objects.
  def self.dotted(*objects)
    count = objects.size - 1
    head = if count.between?(1, 3) then byte(0x2e + count)
           else "\x32".b + length(objects.size)
           end
    head + objects.join.b
  end

  # The code object of a function: its instruction words.
  def self.code(words)
    code = words.pack("N*")
    byte(CODE) + length(code.bytesize / 2) + code
  end

  # A function object: its code object (by default the code of words), four
  # header items (by default NIL) and its constants.
  def self.function(words, constants, code: self.code(words),
                    header: [byte(NIL)] * 4)
    byte(FUNCTION) + length(1 + 4 + constants.size) + code + header.join.b +
      constants.join.b
  end

  def self.file(*items)
    HEADER + items.join.b + byte(FINISH) + TRAILER
  end

  # A top-level item that calls a function at load time.
  def self.call(words, constants, code: self.code(words))
    byte(CALL) + function(words, constants, code: code)
  end

  # A top-level item that defines the function named by the symbol name.
  def self.define(name, function)
    byte(DEFINE) + symbol(name) + function
  end

  # A top-level item that calls the function named by the symbol name with
  # the given argument objects.
  def self.funcall(name, *arguments)
    byte(FUNCALL) + symbol(name) + length(arguments.size) + arguments.join.b
  end
end

# SPARC instruction words for the calling sequence lfasl.rb models.
module Sparc
  G0, G2, G3, G4, G6, O0, O7, SP, I5 = 0, 2, 3, 4, 6, 8, 15, 14, 29
  LD, ST, STB, STD = 0x00, 0x04, 0x05, 0x07
  OR, JMPL, RETT, SAVE = 0x02, 0x38, 0x39, 0x3c
  RET, RESTORE = 0x81c7e008, 0x81e80000
  STACK_SLOT = -0x58

  def self.format3(op, op3, rd, rs1, simm)
    (op << 30) | (rd << 25) | (op3 << 19) | (rs1 << 14) | (1 << 13) |
      (simm & 0x1fff)
  end

  def self.memory(op3, rd, rs1, simm)
    format3(3, op3, rd, rs1, simm)
  end

  def self.arith(op3, rd, rs1, simm)
    format3(2, op3, rd, rs1, simm)
  end

  # Load constant k of the function's constant vector into rd.
  def self.constant(k, rd)
    memory(LD, rd, I5, 0x12 + (4 * k))
  end

  # Set rd to the fixnum value (tagged with two zero bits).
  def self.fixnum(value, rd)
    arith(OR, rd, G0, 4 * value)
  end

  # Call the function of the symbol in %g3 with count arguments; with
  # resolve false the function-cell loads are left out, so the target
  # cannot be resolved.
  def self.call(count, resolve: true)
    loads = resolve ? [memory(LD, G3, G3, 0x0d), memory(LD, G3, G3, -2)] : []
    [fixnum(count, G4), *loads, arith(JMPL, O7, G3, -2),
     arith(SAVE, SP, SP, -96)]
  end

  # Store %g2 into the stack slot of the sixth argument.
  def self.stack_argument
    memory(ST, G2, SP, STACK_SLOT)
  end

  RETURN = [RET, RESTORE].freeze
end

# The code of one field definition: DEFUC-FIELD-1 (constant 0) called with
# the name (constant 1), the first bit and width, default 0, the
# documentation (constant 2) and the value list (constant 3).
def field_call(first, width, resolve: true)
  s = Sparc
  [s.constant(1, s::O0), s.fixnum(first, s::O0 + 1), s.fixnum(width, s::O0 + 2),
   s.fixnum(0, s::O0 + 3), s.constant(2, s::O0 + 4), s.constant(3, s::G2),
   s.stack_argument, s.constant(0, s::G3), *s.call(6, resolve: resolve)]
end

# A field-defining form with the given code and value list.
def field_form(words, values)
  Fasl.call(words + Sparc::RETURN,
            [Fasl.symbol("DEFUC-FIELD-1"), Fasl.symbol("FOO"),
             Fasl.string("documentation"), values])
end

ESCAPE = "\e]0;title\a\e[2J".b
PLAIN_VALUES = Fasl.list(Fasl.list(Fasl.fixnum(0), Fasl.symbol("ZERO")),
                         Fasl.list(Fasl.fixnum(1), Fasl.symbol("ONE")))

# A package named by a 60,000-byte string.
def long_package_name
  Fasl.file(Fasl.in_package(Fasl.package(Fasl.string("A" * 60_000))))
end

# A package with a short name, then a package named by a list of 1,000
# references to it.
def list_package_name
  f = Fasl
  f.file(f.in_package(f.package(f.string("P" * 200))),
         f.in_package(f.package(f.list(*Array.new(1000) { f.reference(0) }))))
end

# A symbol with a 65,000-byte name, then a list of 1,000 references to it.
def long_symbol_name
  Fasl.file(Fasl.byte(Fasl::IN_PACKAGE), Fasl.symbol("B" * 65_000),
            Fasl.byte(Fasl::IN_PACKAGE),
            Fasl.list(*Array.new(1000) { Fasl.reference(0) }))
end

# A form that calls F with arguments 1-5 and the string "S" in the stack
# slot, with extra instructions between the slot store and the call.
def stack_argument_form(between)
  s = Sparc
  words = [s.constant(1, s::G2), s.stack_argument, *between,
           *(1..5).map { |v| s.fixnum(v, s::O0 + v - 1) },
           s.constant(0, s::G3), *s.call(6)]
  Fasl.file(Fasl.call(words + s::RETURN, [Fasl.symbol("F"), Fasl.string("S")]))
end

# One case: a label, the file's contents, the command, the expected exit
# status, and a pattern the one-line diagnostic must match (nil when the run
# must succeed), plus an optional pattern standard output must match.
# A case may give a timeout shorter than the runner's TIMEOUT, to check
# that the work of a run stays small. run_bounded scales it with
# time_bound like every bound, so that load cannot fail the case; at the
# default scale it then catches only a super-linear blowup, not a
# constant factor.
Case = Data.define(:label, :contents, :command, :status, :error, :output,
                   :timeout) do
  def initialize(label:, contents:, command:, status:, error:, output:,
                 timeout: TIMEOUT)
    super
  end

  def self.refused(label, contents, command, error, output: nil,
                   timeout: TIMEOUT)
    new(label, contents, command, REFUSED_STATUS, error, output, timeout)
  end

  def self.accepted(label, contents, command, output, timeout: TIMEOUT)
    new(label, contents, command, 0, nil, output, timeout)
  end
end

# A function whose code is one rett and a restore.
def trap_return_form
  Fasl.call([Sparc.arith(Sparc::RETT, 0, 31, 8), Sparc::RESTORE], [])
end

# A store of %g6 that overlaps the stack-argument slot.
def slot_store(op3, offset)
  Sparc.memory(op3, Sparc::G6, Sparc::SP, offset)
end

# Reference numbering: F is reference 0, the shared code block of its
# function reference 1, so G is reference 2. A second definition takes its
# code by reference 1.
def shared_code
  f = Fasl
  shared = f::SHARE + f.code(Sparc::RETURN)
  f.file(f.define("F", f.function([], [], code: shared)),
         f.in_package(f.symbol("G")), f.in_package(f.reference(2)),
         f.define("H", f.function([], [], code: f.reference(1))))
end

# A function whose code is given by a reference to symbol F.
def code_not_code
  f = Fasl
  f.file(f.in_package(f.symbol("F")),
         f.define("H", f.function([], [], code: f.reference(0))))
end

# A shared string is reference 0, so G is reference 1.
def shared_string
  f = Fasl
  f.file(f.in_package(f::SHARE + f.string("S")), f.in_package(f.symbol("G")),
         f.in_package(f.reference(0)), f.in_package(f.reference(1)))
end

# One integer of each encoding, in a list: 127, -8, 384, -1200, 65536,
# -65536, 2^31 and -2^32.
INTEGERS = ["\x05\x7f", "\x06\x08", "\x07\x01\x80", "\x08\x04\xb0",
            "\x09\x01\x00\x00", "\x0a\x01\x00\x00", "\x0d\x04\x80\x00\x00\x00",
            "\x0e\x05\x01\x00\x00\x00\x00"].map(&:b).freeze

INTEGERS_SHOWN = Regexp.new(Regexp.escape("in-package (127 -8 384 -1200 " \
                                          "65536 -65536 2147483648 " \
                                          "-4294967296)"))

# Each of two bignums takes a reference index, so G is reference 2.
def bignum_numbering
  f = Fasl
  f.file(f.in_package(INTEGERS[6]), f.in_package(INTEGERS[7]),
         f.in_package(f.symbol("G")), f.in_package(f.reference(2)),
         f.in_package(f.reference(0)))
end

# A structure takes its reference index (0) before its contents: its type
# T is reference 1 and its second slot refers back to the structure.
def circular_structure
  f = Fasl
  f.file(f.in_package(f.structure(f.symbol("T"), f.fixnum(1),
                                  f.reference(0))),
         f.in_package(f.symbol("G")), f.in_package(f.reference(2)))
end

# A vector takes no reference index; an uninterned symbol and a character
# follow it, and the symbol takes one.
def vector_symbol_character
  f = Fasl
  f.file(f.in_package(f.vector(f.fixnum(1), f.fixnum(2))),
         f.in_package(f.symbol("TMP", opcode: f::UNINTERNED)),
         f.in_package(f.reference(0)), f.in_package(f.character(0x25)),
         f.in_package(f.character(0x0a)))
end

# A symbol of the 0x52 package takes a reference index (0), so G is 1.
def lucid_symbol
  f = Fasl
  f.file(f.in_package(f.symbol("BAR", opcode: f::LCL_SYMBOL)),
         f.in_package(f.symbol("G")), f.in_package(f.reference(1)))
end

# An unshared list takes no reference index, so G is reference 0.
def unshared_list
  f = Fasl
  f.file(f.in_package(f.list(f.fixnum(1))), f.in_package(f.symbol("G")),
         f.in_package(f.reference(0)))
end

# The object given by prefix and object takes no reference index, so G is
# reference 0.
def unnumbered(prefix, object)
  f = Fasl
  f.file(f.in_package(prefix + object), f.in_package(f.symbol("G")),
         f.in_package(f.reference(0)))
end

# The object given by prefix and object takes reference index 0, and G
# index 1; references to both follow.
def numbered(prefix, object)
  f = Fasl
  f.file(f.in_package(prefix + object), f.in_package(f.symbol("G")),
         f.in_package(f.reference(0)), f.in_package(f.reference(1)))
end

# The pattern of output lines of these texts, each after its offset.
def lines_pattern(texts)
  texts.map { |text| "\\h+ #{Regexp.escape(text)}\\n" }.join
end

# Output that is exactly lines of these texts.
def output_of(*texts)
  Regexp.new("\\A#{lines_pattern(texts)}\\z")
end

# The output of numbered: the object as text, G, the object and G.
def numbered_shown(text)
  output_of("in-package #{text}", "in-package G", "in-package #{text}",
            "in-package G")
end

# The output of unnumbered: the object as text, then G twice.
def unnumbered_shown(text)
  output_of("in-package #{text}", "in-package G", "in-package G")
end

# One object of each remaining kind, in a list.
def other_kinds
  f = Fasl
  f.file(f.in_package(f.list(f.bytespec(3, 5), "\x04".b,
                             f.symbol("KEY", opcode: f::KEYWORD),
                             f.lisp("X"),
                             f.symbol("Y", opcode: f::LRS_SYMBOL),
                             f.qualified(f.string("PKG"), "NAME"),
                             f.package(f.string("P")))))
end

OTHER_KINDS_SHOWN =
  Regexp.new(Regexp.escape("in-package ((byte 3 5) T :KEY LISP:X " \
                           "LUCID-RUNTIME-SUPPORT:Y PKG:NAME #<package P>)"))

# A package takes index 0 before its name, a string numbered by 0x01 that
# takes index 1.
def package_before_name
  f = Fasl
  f.file(f.in_package(f.package(f::MEMORIZE + f.string("P"))),
         f.in_package(f.reference(1)), f.in_package(f.reference(0)))
end

# A thunk with 295 constants: 300 objects, a count of three bytes.
def long_function
  Fasl.file(Fasl.call(Sparc::RETURN, Array.new(295) { Fasl.fixnum(0) }))
end

# 32,300 symbols in one list, then a reference to the last, whose index
# needs reference opcode 0x80.
def lowest_reference_opcode
  f = Fasl
  symbols = Array.new(32_300) { |k| f.symbol("S#{k}") }
  f.file(f.in_package(f.list(*symbols)), f.in_package(f.reference(32_299)))
end

# 32,515 symbols in one list, then references past the reference opcodes
# to the last three, by an index of 2, 3 and 4 bytes.
def big_table_references
  f = Fasl
  symbols = Array.new(32_515) { |k| f.symbol("S#{k}") }
  f.file(f.in_package(f.list(*symbols)),
         *[2, 3, 4].map.with_index do |size, k|
           f.in_package(f.big_reference(32_512 + k, size: size))
         end)
end

# Lucid's output for 33,000 shared constants (the shape of an oracle
# file): each symbol after 0x45 0x01 in one list, then references to them
# all in a second list, those from 32,512 by 0xff and a 2-byte index; then
# references to the first and the last of those. Prefixes and references
# included, the file holds about 132,000 objects.
def shared_symbols_and_references
  f = Fasl
  symbols = Array.new(33_000) { |k| f::SHARE + f.symbol("N#{k}") }
  references = Array.new(33_000) { |k| f.reference(k) }
  f.file(f.in_package(f.list(*symbols)), f.in_package(f.list(*references)),
         f.in_package(f.reference(32_512)), f.in_package(f.reference(32_999)))
end

# 98,047 symbols, then references to the last two, as the writer gives
# them: index 32,512 + 0xfffd in 2 bytes and 32,512 + 0xfffe in 3. The
# writer's 4-byte form begins at 32,512 + 2^24, past MAX_OBJECTS, so no
# test reaches it; big_table_references gives a smaller index in 4 bytes.
def three_byte_big_reference
  f = Fasl
  symbols = Array.new(98_047) { |k| f.symbol("S#{k}") }
  f.file(f.in_package(f.list(*symbols)), f.in_package(f.reference(98_045)),
         f.in_package(f.reference(98_046)))
end

# Floats of each opcode: 1.5, -0.25, 2^70, -6.0, the double nearest 0.1,
# 2^60 (a significand of 61 bits that a double holds), the smallest
# subnormal double; then 2^53 + 1 and 2^-1075 (no double), 2^2000 (too
# large for one) and a negative zero; then the writer's two infinities;
# then the largest double and 2^1024, just past it.
def floats
  f = Fasl
  f.file(f.in_package(f.list(f.float(0x10, 1, 3), f.float(0x0f, 2, 1),
                             f.float(0x12, 70, 1), f.float(0x11, 1, 3),
                             f.float(0x10, 56, 0x1999999999999a),
                             f.float(0x12, 0, 2**60), f.float(0x10, 1074, 1))),
         f.in_package(f.list(f.float(0x12, 0, (2**53) + 1),
                             f.float(0x10, 1075, 1), f.float(0x12, 2000, 1),
                             f.float(0x0f, 0, 0))),
         f.in_package(f.list(f.float(0x12, 0xffff, 1),
                             f.float(0x11, 0xffff, 1))),
         f.in_package(f.list(f.float(0x12, 971, (2**53) - 1),
                             f.float(0x12, 1024, 1))))
end

FLOATS_SHOWN = output_of(
  "in-package (1.5 -0.25 1.1805916207174113e+21 -6.0 0.1 " \
  "1.152921504606847e+18 5.0e-324)",
  "in-package (#<float 9007199254740993*2^0> #<float 1*2^-1075> " \
  "#<float 1*2^2000> -0.0)",
  "in-package (#<float 1*2^65535> #<float -1*2^65535>)",
  "in-package (1.7976931348623157e+308 #<float 1*2^1024>)"
)

# A ratio and a complex number, each numbered before its parts, then G.
def ratio_and_complex
  f = Fasl
  f.file(f.in_package(f.list("\x13\x3d\x3f".b, "\x14\x3d\x3e".b)),
         f.in_package(f.symbol("G")), f.in_package(f.reference(2)),
         f.in_package(f.reference(1)))
end

# Each form of LIST*.
def dotted_lists
  f = Fasl
  one, two, three = f.fixnum(1), f.fixnum(2), f.fixnum(3)
  f.file(f.in_package(f.list(f.dotted(one, two), f.dotted(one, two, three),
                             f.dotted(one, two, three, "\x03".b),
                             f.dotted(one, two, three, f.fixnum(4),
                                      f.list(f.fixnum(5))),
                             f.dotted(one, f.dotted(two, three)))))
end

DOTTED_SHOWN = Regexp.new(Regexp.escape(
  "in-package ((1 . 2) (1 2 . 3) (1 2 3) (1 2 3 4 5) (1 2 . 3))"
))

# Forms evaluated and calls made at load time, at top level and as
# objects.
def load_time_forms
  f = Fasl
  f.file(f.byte(f::EVAL) + f.list(f.symbol("F"), f.fixnum(1)),
         f.in_package(f.list(f.byte(f::EVAL) + f.symbol("X"),
                             f.byte(f::FUNCALL) + f.symbol("F") + f.byte(1) +
                               f.fixnum(1))))
end

# A form evaluated at load time and numbered by 0x01, so index 0, before
# its symbol X, index 1; then references to both. The loader keeps a
# placeholder string of its own in slot 0, not the value.
def evaluated_slot
  f = Fasl
  f.file(f.in_package(f::MEMORIZE + f.byte(f::EVAL) + f.symbol("X")),
         f.in_package(f.reference(0)), f.in_package(f.reference(1)))
end

# A ratio whose numerator refers to the slot of a numbered 0x37.
def ratio_of_evaluated_slot
  f = Fasl
  f.file(f.in_package(f::MEMORIZE + f.byte(f::EVAL) + f.symbol("X")),
         f.in_package("\x13".b + f.reference(0) + f.fixnum(2)))
end

# The element types of the specialized vectors.
def element_type(bits, signed: false)
  Fasl.list(Fasl.lisp(signed ? "SIGNED-BYTE" : "UNSIGNED-BYTE"),
            bits < 9 ? Fasl.fixnum(bits) : "\x05".b + Fasl.byte(bits))
end

# A specialized vector of each element layout.
def byte_vectors
  f = Fasl
  f.file(f.in_package(f.byte_vector(3, element_type(8), "\x01\x02\xff")),
         f.in_package(f.byte_vector(2, f.lisp("SINGLE-FLOAT"),
                                    [1.0, 0.1].pack("g*"))),
         f.in_package(f.byte_vector(2, f.lisp("DOUBLE-FLOAT"),
                                    [0.1, -2.5].pack("G*"))),
         f.in_package(f.byte_vector(2, element_type(16, signed: true),
                                    "\xff\xff\x01\x2c")),
         f.in_package(f.byte_vector(3, element_type(4), "\x12\xf0")),
         f.in_package(f.byte_vector(9, element_type(1), "\xb0\x80")),
         f.in_package(f.byte_vector(3, element_type(2), "\xc4")),
         f.in_package(f.byte_vector(2, f.lisp("FIXNUM"),
                                    f.fixnum(1) + f.fixnum(2))),
         f.in_package(f.byte_vector(1, f.lisp("SINGLE-FLOAT"),
                                    "\x7f\xc0\x00\x00")),
         f.in_package(f.byte_vector(1, f.lisp("DOUBLE-FLOAT"),
                                    "\x7f\xf0" + ("\x00" * 6))))
end

BYTE_VECTORS_SHOWN = Regexp.new(
  [
    "#<vector (LISP:UNSIGNED-BYTE 8) 1 2 255>",
    "#<vector LISP:SINGLE-FLOAT 1.0 0.1>",
    "#<vector LISP:DOUBLE-FLOAT 0.1 -2.5>",
    "#<vector (LISP:SIGNED-BYTE 16) -1 300>",
    "#<vector (LISP:UNSIGNED-BYTE 4) 1 2 15>",
    "#<vector (LISP:UNSIGNED-BYTE 1) 1 0 1 1 0 0 0 0 1>",
    "#<vector (LISP:UNSIGNED-BYTE 2) 3 0 1>",
    "#<vector LISP:FIXNUM 1 2>",
    "#<vector LISP:SINGLE-FLOAT #<single-float 0x7fc00000>>",
    "#<vector LISP:DOUBLE-FLOAT #<double-float 0x7ff0000000000000>>"
  ].map { |text| "\\h+ in-package #{Regexp.escape(text)}\n" }.join
)

# The symbol SINGLE-FLOAT, reference 0, then a vector of that element type
# given by a reference, which takes no index, so G is reference 1.
def typed_vector_numbering
  f = Fasl
  f.file(f.in_package(f.lisp("SINGLE-FLOAT")),
         f.in_package(f.byte_vector(1, f.reference(0), [1.5].pack("g"))),
         f.in_package(f.symbol("G")), f.in_package(f.reference(1)))
end

# A specialized vector of the element type, with three data bytes.
def vector_of(type)
  Fasl.file(Fasl.in_package(Fasl.byte_vector(2, type, "\x00\x00\x00")))
end

# A vector of (UNSIGNED-BYTE 8) whose element type comes as a LIST*, as
# Lucid writes a list whose tail is shared: 0x2f, the symbol after 0x45,
# then the tail (8) numbered by 0x45 0x01. The symbol takes index 0 and
# the tail index 1, which a reference names after the vector.
def dotted_element_type
  f = Fasl
  type = f.dotted(f::CONTENTS + f.lisp("UNSIGNED-BYTE"),
                  f::SHARE + f.list(f.fixnum(8)))
  f.file(f.in_package(f.byte_vector(3, type, "\x01\x02\xff")),
         f.in_package(f.reference(1)))
end

# A field defined by a funcall whose position form (+ 1 2), value list
# ((0,1 LOW) (2 TWO) (NIL NONE)), first entry and its codes all come as
# LIST*, each with a shared tail. A code of NIL is one code, not a list.
def dotted_field
  f = Fasl
  s = f::SHARE
  first = f.dotted(f.symbol("+"), f.fixnum(1), s + f.list(f.fixnum(2)))
  codes = f.dotted(f.fixnum(0), s + f.list(f.fixnum(1)))
  entry = f.dotted(codes, s + f.list(f.symbol("LOW")))
  values = f.dotted(entry, s + f.list(f.list(f.fixnum(2), f.symbol("TWO")),
                                       f.list(f.byte(f::NIL),
                                              f.symbol("NONE"))))
  f.file(f.funcall("DEFUC-FIELD-1", f.symbol("FOO"), first, f.fixnum(2),
                   f.fixnum(0), f.string("documentation"), values))
end

# A field defined by a funcall with a value list of count entries: a
# list, or a LIST* of the first entry and a list of the rest (dotted:
# :tail), or a LIST* of all the entries and NIL (dotted: :items).
def field_of_values(count, dotted: nil)
  f = Fasl
  entries = Array.new(count) { f.list(f.fixnum(0), f.symbol("Z")) }
  values = case dotted
           when :tail then f.dotted(entries[0], f.list(*entries.drop(1)))
           when :items then f.dotted(*entries, f.byte(f::NIL))
           else f.list(*entries)
           end
  f.file(f.funcall("DEFUC-FIELD-1", f.symbol("FOO"), f.fixnum(3), f.fixnum(2),
                   f.fixnum(0), f.string("documentation"), values))
end

# A form evaluated at load time that names DEFUC-FIELD-1, as a LIST* with
# a shared tail.
def dotted_evaluated_field
  f = Fasl
  f.file(f.byte(f::EVAL) +
         f.dotted(f.symbol("DEFUC-FIELD-1"), f.symbol("FOO"),
                  f::SHARE + f.list(f.fixnum(3), f.fixnum(2))))
end

# A field defined by a funcall whose first bit is (+ 1 ... 1) of count
# elements.
def field_at_sum(count)
  f = Fasl
  first = f.list(f.symbol("+"), *Array.new(count - 1) { f.fixnum(1) })
  f.file(f.funcall("DEFUC-FIELD-1", f.symbol("FOO"), first, f.fixnum(2),
                   f.fixnum(0), f.string("documentation"), PLAIN_VALUES))
end

# A form evaluated at load time of count elements.
def evaluated_form_of(count)
  f = Fasl
  f.file(f.byte(f::EVAL) +
         f.list(f.symbol("F"), *Array.new(count - 1) { f.fixnum(0) }))
end

# A field definition made by a top-level funcall of DEFUC-FIELD-1.
def funcall_field
  f = Fasl
  f.file(f.funcall("DEFUC-FIELD-1", f.symbol("FOO"), f.fixnum(3), f.fixnum(2),
                   f.fixnum(0), f.string("documentation"), PLAIN_VALUES))
end

# A field definition evaluated at load time, which the reader cannot trace.
def evaluated_field
  f = Fasl
  f.file(f.byte(f::EVAL) + f.list(f.symbol("DEFUC-FIELD-1"), f.symbol("FOO"),
                                  f.fixnum(3), f.fixnum(2)))
end

# Output whose every line stays near SHOW_LIMIT (65,536 characters): the
# limit, plus one atom and the closing brackets.
LINES_WITHIN_BOUND = /\A(?:[^\n]{0,70000}\n)+\z/

# In-package items of shared lists: bottom (shared) is reference 0, and
# each of levels more lists, reference k, holds width references to the
# list k - 1. A last item names the top list.
def shared_levels(bottom, levels, width)
  f = Fasl
  above = (0...levels).map do |k|
    f.in_package(f::SHARE + f.list(*Array.new(width) { f.reference(k) }))
  end
  [f.in_package(f::SHARE + bottom), *above, f.in_package(f.reference(levels))]
end

# Three levels of shared lists, each of 200 references to the one below,
# the lowest of 200 strings: printed in full, the last would take about
# 5 x 10^8 characters.
def shared_amplification
  f = Fasl
  f.file(*shared_levels(f.list(*Array.new(200) { f.string("A" * 200) }), 2,
                        200))
end

# Two levels of 300 references above a shared empty list: printed in full,
# 270,000 characters of brackets.
def empty_list_amplification
  Fasl.file(*shared_levels(Fasl.list, 2, 300))
end

# Nine levels of 4 references above a shared list: printed in full, about
# 260,000 lists cut by the nesting limit, each shown as "...".
def nesting_cut_amplification
  Fasl.file(*shared_levels(Fasl.list(Fasl.fixnum(1)), 9, 4))
end

# Shared LIST* objects, each of 200 references to the one below, the lowest
# a LIST* of 200 strings: printed in full, about 10^8 characters.
def dotted_amplification
  f = Fasl
  bottom = f.dotted(*Array.new(200) { f.string("A" * 200) }, "\x03".b)
  above = (0...2).map do |k|
    f.in_package(f::SHARE +
                 f.dotted(*Array.new(200) { f.reference(k) }, f.reference(k)))
  end
  f.file(f.in_package(f::SHARE + bottom), *above, f.in_package(f.reference(2)))
end

# The top-level funcall of a field definition whose default is the object
# of reference index default; DEFUC-FIELD-1 is reference 0 and FOO 1.
def field_with_default(default)
  f = Fasl
  f.byte(f::FUNCALL) + f.reference(0) + f.byte(6) + f.reference(1) +
    f.fixnum(0) + f.fixnum(1) + f.reference(default) + (f.byte(f::NIL) * 2)
end

# 2,300 field definitions whose default is a shared bit vector of 4,000,000
# bits (reference 2), and 2,300 whose default is a shared vector of as
# many one-bit elements (reference 3): the default column shows 8
# characters of each, which stays quick only if printing decodes no more
# of a vector than it shows.
def vector_default_amplification
  f = Fasl
  bits = "\x20".b + f.length(4_000_000) + ("\xaa".b * 500_000)
  packed = f.byte_vector(4_000_000, element_type(1), "\x55".b * 500_000)
  f.file(f.in_package(f.symbol("DEFUC-FIELD-1")), f.in_package(f.symbol("FOO")),
         f.in_package(f::SHARE + bits), f.in_package(f::SHARE + packed),
         *Array.new(2300) { field_with_default(2) },
         *Array.new(2300) { field_with_default(3) })
end

# A field whose value list has one entry, whose codes are 20 references to
# a shared list that prints at more than SHOW_LIMIT characters: reference
# 1, made of 10 references to reference 0, 200 strings.
def field_value_amplification
  f = Fasl
  strings = f.list(*Array.new(200) { f.string("A" * 100) })
  codes = f.list(*Array.new(20) { f.reference(1) })
  values = f.list(f.list(codes, f.symbol("BIG")))
  f.file(*shared_levels(strings, 1, 10).first(2),
         f.funcall("DEFUC-FIELD-1", f.symbol("FOO"), f.fixnum(3), f.fixnum(2),
                   f.fixnum(0), f.string("documentation"), values))
end

# A call form whose code is a shared code block: the loader reads a
# thunk's code inline, so no code can be traced twice.
def shared_thunk_code
  f = Fasl
  f.file(f.call([], [], code: f::SHARE + f.code(Sparc::RETURN)))
end

# 1,100 symbols, then references by each of the reference opcodes, 0xfe to
# 0xfa, the last to symbol 1,099.
def high_references
  f = Fasl
  symbols = (0...1100).map { |k| f.in_package(f.symbol("S#{k}")) }
  references = [0, 299, 522, 769, 1099].map { |k| f.in_package(f.reference(k)) }
  f.file(*symbols, *references)
end

HIGH_REFERENCES_SHOWN = /in-package S0\n.* S299\n.* S522\n.* S769\n.* S1099\n\z/

# A shared string of 65,000 NULs, reference 0, and a shared list of 22,000
# references to it, reference 1, printed by a last item: each reference
# prints as "" but its text is cleaned from 65,000 bytes unless the
# printer cleans a shared object once.
def shared_blank_string
  f = Fasl
  f.file(f.in_package(f::SHARE + f.string("\x00" * 65_000)),
         f.in_package(f::SHARE + f.list(*Array.new(22_000) { f.reference(0) })),
         f.in_package(f.reference(1)))
end

# 4,000 field definitions, as many as the object cap allows, whose default
# is reference 2, a shared list of 33,000 fixnums, longer than one line's
# budget: the default column shows 8 characters of it. Printed against
# the full budget each time, the defaults take about a minute.
def field_default_amplification
  f = Fasl
  default = f.in_package(f::SHARE + f.list(*Array.new(33_000) { f.fixnum(0) }))
  f.file(f.in_package(f.symbol("DEFUC-FIELD-1")), f.in_package(f.symbol("FOO")),
         default, *Array.new(4000) { field_with_default(2) })
end

# A shared string of 65,000 characters printed by 1,100 items: with -d,
# 72 MB of output, past the 64 MB cap.
def output_past_the_cap
  f = Fasl
  f.file(f.in_package(f::SHARE + f.string("A" * 65_000)),
         *Array.new(1100) { f.in_package(f.reference(0)) })
end

# A definition of F whose function's first header item is F, by a
# reference: what the check command expects of every definition.
def self_naming_definition
  f = Fasl
  header = [f.reference(0)] + ([f.byte(f::NIL)] * 3)
  f.file(f.define("F", f.function(Sparc::RETURN, [], header: header)))
end

# A shared function is reference 0, so G is reference 1.
def shared_function
  f = Fasl
  f.file(f.in_package(f::SHARE + f.function(Sparc::RETURN, [])),
         f.in_package(f.symbol("G")), f.in_package(f.reference(1)),
         f.in_package(f.reference(0)))
end

# A qualified symbol whose package refers to the symbol itself.
def self_named_symbol
  f = Fasl
  f.file(f.in_package(f.qualified(f.reference(0), "X")))
end

# Loaded into lfasl.rb by RUBYOPT, it makes the first line the tool formats
# raise an error that is not a FaslError: an internal error.
FAULT = <<-'RUBY'.freeze
  module Kernel
    private

    def format(*)
      raise TypeError, "injected fault"
    end
  end
RUBY

# Cases of the stream's structure and its bounds.
def structure_cases
  h = Fasl::HEADER
  ip = Fasl.byte(Fasl::IN_PACKAGE)
  [
    Case.refused("empty file", "".b, "objects", /not a fasl file/),
    Case.refused("no binary-data line",
                 "FASL FILE:\nFASL version 4.001\nx\n".b, "objects",
                 /no BINARY DATA FOLLOWS line/),
    Case.refused("no version line",
                 "FASL FILE:\nBINARY DATA FOLLOWS:\n\x4b\x03\x3a".b +
                   Fasl::TRAILER, "objects", /no FASL version line/),
    Case.refused("first letter of the header in lower case",
                 "fASL FILE:\nFASL version 4.001\nBINARY DATA FOLLOWS:\n".b +
                   "\x4b\x03\x3a".b + Fasl::TRAILER, "objects",
                 /not a fasl file/),
    Case.accepted("header after NUL bytes, in mixed case, with CR LF",
                  "\x00\x00FasL file:\r\nfasl VERSION 4.001\r\n".b +
                    "binary data follows:\r\n\x4b\x03\x3a".b + Fasl::TRAILER,
                  "objects", output_of("in-package NIL")),
    Case.accepted("header line that only ends in BINARY DATA FOLLOWS:",
                  "FASL FILE:\nFASL version 4.001\nnot BINARY DATA ".b +
                    "FOLLOWS:\nBINARY DATA FOLLOWS:\n\x4b\x03\x3a".b +
                    Fasl::TRAILER, "objects", output_of("in-package NIL")),
    Case.accepted("header lines after SOURCES: and FEATURES: are data",
                  "FASL FILE:\nFASL version 4.001\nSOURCES:\n".b +
                    "BINARY DATA FOLLOWS:\nFEATURES:\n".b +
                    "BINARY DATA FOLLOWS:\nBINARY DATA FOLLOWS:\n".b +
                    "\x4b\x03\x3a".b + Fasl::TRAILER, "objects",
                  output_of("in-package NIL")),
    Case.refused("truncated stream", h, "objects", /truncated at 0x/),
    Case.refused("invalid opcode", h + "\x60".b, "objects",
                 /invalid opcode 0x60 at 0x/),
    Case.refused("invalid opcode 0x7f below the references",
                 Fasl.file(ip + "\x7f\x00".b), "objects",
                 /invalid opcode 0x7f at 0x/),
    Case.refused("opcode 0x00", Fasl.file(ip + "\x00".b), "objects",
                 /invalid opcode 0x00 at 0x/),
    Case.refused("unsupported opcode", Fasl.file(ip + "\x16\x41\x00".b),
                 "objects", /opcode 0x16 at 0x\h+ is not supported/),
    Case.refused("unsupported top-level opcode", h + "\x48".b, "objects",
                 /opcode 0x48 at 0x\h+ is not supported/),
    Case.refused("big-table reference past the objects",
                 Fasl.file(ip + "\xff\x00\x00".b), "objects",
                 /reference 32512 at 0x\h+ precedes its object/),
    Case.refused("big-table reference past the objects, 4-byte index",
                 Fasl.file(ip + Fasl.big_reference(0xffffffff + 32_512)),
                 "objects", /reference 4294999807 at 0x\h+ precedes its/),
    Case.refused("truncated 3-byte big-table index",
                 h + ip + "\xff\xff\xfe\x00".b, "objects",
                 /3 bytes at 0x\h+ run past the end/),
    Case.refused("end of data inside an object",
                 Fasl.file(ip + "\x25\x3a".b), "objects",
                 /end of data inside an object at 0x/),
    Case.refused("no trailer after STOP", h + ip + "\x03\x3a".b, "objects",
                 /no END OF FASL DATA trailer after STOP, at 0x/),
    Case.refused("trailer text wrong",
                 h + ip + "\x03\x3a\nEND OF FASL DATE\n".b, "objects",
                 /no END OF FASL DATA trailer after STOP, at 0x/),
    Case.refused("trailer without its last byte",
                 h + ip + "\x03\x3a\nEND OF FASL DATA".b, "objects",
                 /truncated at 0x/),
    Case.accepted("trailer bytes around the text not checked",
                  h + ip + "\x03\x3axEND OF FASL DATAy".b, "objects",
                  output_of("in-package NIL")),
    Case.accepted("NUL bytes after the trailer",
                  Fasl.file(ip + "\x03".b) + ("\x00".b * 3), "objects",
                  output_of("in-package NIL")),
    Case.refused("second fasl group",
                 Fasl.file(ip + "\x03".b) + "\x00".b + Fasl.file(ip + "\x04".b),
                 "objects", /a further fasl group at 0x\h+ is not supported/),
    Case.refused("data after the trailer",
                 Fasl.file(ip + "\x03".b) + "\x00x".b, "objects",
                 /data after the trailer at 0x/),
    Case.accepted("object at top level",
                  Fasl.file(Fasl.symbol("X"),
                            Fasl.in_package(Fasl.reference(0))),
                  "objects", output_of("value X", "in-package X")),
    Case.refused("deep nesting", h + ip + ("\x25".b * 100_000) + "\x03".b,
                 "objects", /nesting deeper than/),
    Case.refused("list longer than the file", h + ip + "\x2e\xfd\x10\x00".b,
                 "objects", /truncated/),
    Case.refused("list count of four bytes past the object bound",
                 h + ip + "\x2e\xff\xff\xff\xff\xff".b, "objects",
                 /more than 1048576 objects/, timeout: 5),
    Case.refused("list of as many objects as the bound, cut short",
                 h + ip + "\x2e\xff".b + [MAX_OBJECTS].pack("N"), "objects",
                 /more than 1048576 objects/, timeout: 5),
    Case.refused("reference before its object", h + ip + Fasl.reference(5),
                 "objects", /reference 5 at 0x\h+ precedes its object/),
    Case.refused("string past the end", h + ip + "\x1e\xfd\xff\xffA".b,
                 "objects", /run past the end/),
    Case.refused("string of a four-byte length past the end",
                 h + ip + "\x1e\xff\xff\xff\xff\xffA".b, "objects",
                 /run past the end/),
    Case.accepted("string of a three-byte length",
                  Fasl.file(ip + "\x1e\xfe\x01\x11\x70".b + ("A" * 70_000)),
                  "objects", /\A\h+ in-package "A{60}\.\.\."\n\z/),
    Case.accepted("string of a four-byte length",
                  Fasl.file(ip + "\x1e\xff\x00\x01\x11\x70".b + ("A" * 70_000)),
                  "objects", /\A\h+ in-package "A{60}\.\.\."\n\z/),
    Case.refused("objects past the bound",
                 Fasl.file(ip + Fasl.list(*Array.new(MAX_OBJECTS - 1,
                                                     "\x03".b)),
                           ip + "\x03".b),
                 "objects", /more than 1048576 objects/),
    Case.refused("run of 1,100,000 0x45 prefixes",
                 Fasl.file(ip + ("\x45".b * 1_100_000) + "\x03".b),
                 "objects", /more than 1048576 objects/, timeout: 10),
    Case.refused("run of 0x45 0x01 prefixes",
                 Fasl.file(ip + (Fasl::SHARE * 600_000) + "\x03".b),
                 "objects", /more than 1048576 objects/, timeout: 10),
    Case.accepted("2-byte big-table references in Lucid\x27s shape",
                  shared_symbols_and_references, "objects",
                  /\n\h+ in-package N32512\n\h+ in-package N32999\n\z/),
    Case.accepted("big-table references of 2 and 3 bytes as Lucid writes",
                  three_byte_big_reference, "objects",
                  /\n\h+ in-package S98045\n\h+ in-package S98046\n\z/),
    Case.refused("deep nesting of load-time forms",
                 h + ip + ("\x37".b * 100_000) + "\x03".b, "objects",
                 /nesting deeper than/)
  ]
end

# Cases of the numbering prefixes.
def numbering_cases
  f = Fasl
  [
    Case.accepted("0x45 before a symbol keeps its numbering",
                  numbered(f::CONTENTS, f.symbol("F")), "objects",
                  numbered_shown("F")),
    Case.accepted("two 0x45 before a symbol keep its numbering",
                  numbered(f::CONTENTS * 2, f.symbol("F")), "objects",
                  numbered_shown("F")),
    Case.accepted("0x01 before a symbol numbers it once",
                  numbered(f::MEMORIZE, f.symbol("F")), "objects",
                  numbered_shown("F")),
    Case.accepted("0x45 0x01 before a symbol numbers it once",
                  numbered(f::SHARE, f.symbol("F")), "objects",
                  numbered_shown("F")),
    Case.accepted("0x02 before a symbol leaves it unnumbered",
                  unnumbered(f::DO_NOT_MEMORIZE, f.symbol("F")), "objects",
                  unnumbered_shown("F")),
    Case.accepted("0x01 before NIL numbers it",
                  numbered(f::MEMORIZE, "\x03".b), "objects",
                  numbered_shown("NIL")),
    Case.accepted("0x01 before a fixnum numbers it",
                  numbered(f::MEMORIZE, "\x05\x7f".b), "objects",
                  numbered_shown("127")),
    Case.accepted("0x01 before a small fixnum leaves it unnumbered",
                  unnumbered(f::MEMORIZE, f.fixnum(3)), "objects",
                  unnumbered_shown("3")),
    Case.accepted("0x01 before a string numbers it",
                  numbered(f::MEMORIZE, f.string("S")), "objects",
                  numbered_shown('"S"')),
    Case.accepted("0x01 0x45 before a string leaves it unnumbered",
                  unnumbered(f::MEMORIZE + f::CONTENTS, f.string("S")),
                  "objects", unnumbered_shown('"S"')),
    Case.accepted("0x45 0x02 0x01 before a list numbers it",
                  numbered(f::CONTENTS + f::DO_NOT_MEMORIZE + f::MEMORIZE,
                           f.list(f.fixnum(1))), "objects",
                  numbered_shown("(1)")),
    Case.accepted("0x45 before a list leaves it unnumbered",
                  unnumbered(f::CONTENTS, f.list(f.fixnum(1))), "objects",
                  unnumbered_shown("(1)")),
    Case.accepted("0x45 0x01 before a reference leaves it as it is",
                  f.file(f.in_package(f.symbol("F")),
                         f.in_package(f::SHARE + f.reference(0)),
                         f.in_package(f.symbol("G")),
                         f.in_package(f.reference(1))),
                  "objects", /F\n\h+ in-package F\n\h+ in-package G\n.* G\n\z/),
    Case.accepted("0x01 numbers a list, not its elements",
                  f.file(f.in_package(f::MEMORIZE +
                                      f.list(f.list(f.fixnum(1)))),
                         f.in_package(f.symbol("G")),
                         f.in_package(f.reference(1))),
                  "objects",
                  output_of("in-package ((1))", "in-package G",
                            "in-package G")),
    Case.accepted("unshared list takes no reference index", unshared_list,
                  "objects", unnumbered_shown("(1)")),
    Case.accepted("package numbered before its name", package_before_name,
                  "objects",
                  output_of("in-package #<package P>", 'in-package "P"',
                            "in-package #<package P>")),
    Case.refused("package named by a symbol",
                 f.file(f.in_package(f.package(f.symbol("P")))), "objects",
                 /package name at 0x\h+ is a symbol, not a string/),
    Case.accepted("references from opcode 0x80", lowest_reference_opcode,
                  "objects", /\n\h+ in-package S32299\n\z/),
    Case.accepted("references into the big table", big_table_references,
                  "objects",
                  Regexp.new("\\n#{lines_pattern(%w[S32512 S32513 S32514]
                    .map { |name| "in-package #{name}" })}\\z"))
  ]
end

# Cases of each object kind.
def kind_cases
  f = Fasl
  ip = f.byte(f::IN_PACKAGE)
  [
    Case.accepted("objects of each remaining kind", other_kinds, "objects",
                  OTHER_KINDS_SHOWN),
    Case.accepted("qualified symbols, internal and external",
                  f.file(ip + f.list(f.qualified(f.string("PKG"), "A",
                                                 external: false),
                                     f.qualified(f.string("PKG"), "B"))),
                  "objects", /in-package \(PKG::A PKG:B\)\n\z/),
    Case.accepted("shadowing symbol",
                  f.file(ip + f.qualified(f.string("PKG"), "S",
                                          opcode: f::SHADOWING)),
                  "objects", /in-package PKG:S\n\z/),
    Case.accepted("inherited symbol takes a reference index",
                  numbered("".b, f.symbol("X", opcode: f::INHERITED)),
                  "objects", numbered_shown("X")),
    Case.accepted("foreign pointer takes no reference index",
                  unnumbered("".b, "\x55\x02_f".b), "objects",
                  unnumbered_shown("#<foreign-pointer _f>")),
    Case.accepted("0x01 numbers a foreign pointer",
                  numbered(f::MEMORIZE, "\x55\x02_f".b), "objects",
                  numbered_shown("#<foreign-pointer _f>")),
    Case.accepted("reference to a numbered funcall names the call",
                  f.file(f.in_package(f::MEMORIZE + f.byte(f::FUNCALL) +
                                      f.symbol("F") + f.byte(1) +
                                      f.fixnum(1)),
                         f.in_package(f.reference(0)),
                         f.in_package(f.reference(1))),
                  "objects", output_of("in-package #,(F 1)",
                                       "in-package #,(F 1)", "in-package F")),
    Case.accepted("strings of one to seven characters",
                  f.file(ip + f.list(f.short_string("A"),
                                     f.short_string("ABCDEFG"))),
                  "objects", /in-package \("A" "ABCDEFG"\)\n\z/),
    Case.accepted("floats of each opcode", floats, "objects", FLOATS_SHOWN),
    Case.accepted("float takes a reference index",
                  numbered("".b, f.float(0x10, 1, 3)), "objects",
                  numbered_shown("1.5")),
    Case.refused("float significand longer than the bound",
                 f.file(ip + "\x12\x00\x00\xfd\x01\x01".b + ("\x01" * 257)),
                 "objects", /float significand of 257 bytes/),
    Case.accepted("ratio and complex take reference indexes",
                  ratio_and_complex, "objects",
                  output_of("in-package (1/3 #C(1 2))", "in-package G",
                            "in-package G", "in-package #C(1 2)")),
    Case.refused("ratio of a string",
                 f.file(ip + "\x13".b + f.string("S") + f.fixnum(1)),
                 "objects", /ratio part at 0x\h+ is a string, not an integer/),
    Case.refused("ratio with a zero denominator",
                 f.file(ip + "\x13\x3d\x3c".b), "objects",
                 /zero denominator/),
    Case.refused("complex of a symbol",
                 f.file(ip + "\x14".b + f.symbol("S") + f.fixnum(1)),
                 "objects", /complex part at 0x\h+ is a symbol, not a number/),
    Case.accepted("each form of LIST*", dotted_lists, "objects", DOTTED_SHOWN),
    Case.accepted("LIST* takes no reference index",
                  unnumbered("".b, f.dotted(f.fixnum(1), f.fixnum(2))),
                  "objects", unnumbered_shown("(1 . 2)")),
    Case.refused("LIST* of no elements", f.file(ip + "\x32\x01\x03".b),
                 "objects", /LIST\* of no elements/),
    Case.accepted("forms evaluated and called at load time", load_time_forms,
                  "objects",
                  /\A\h+ eval \(F 1\)\n\h+ in-package \(#,X #,\(F 1\)\)\n\z/),
    Case.accepted("numbered form evaluated at load time keeps a placeholder",
                  evaluated_slot, "objects",
                  output_of("in-package #,X", "in-package #<placeholder 0>",
                            "in-package X")),
    Case.refused("placeholder of a numbered 0x37 as a number",
                 ratio_of_evaluated_slot, "objects",
                 /ratio part at 0x\h+ is the placeholder of a load-time form/),
    Case.accepted("form evaluated at load time is not traced",
                  load_time_forms, "calls",
                  /\A\h+ not traced: a form evaluated at load time\n\z/),
    Case.accepted("specialized vectors of each layout", byte_vectors,
                  "objects", BYTE_VECTORS_SHOWN),
    Case.accepted("element type given as a LIST* with a shared tail",
                  dotted_element_type, "objects",
                  output_of("in-package #<vector (LISP:UNSIGNED-BYTE 8) " \
                            "1 2 255>", "in-package (8)")),
    Case.accepted("specialized vector takes no reference index",
                  typed_vector_numbering, "objects",
                  /SINGLE-FLOAT 1\.5>\n\h+ in-package G\n\h+ in-package G\n\z/),
    Case.refused("specialized vector of three-bit elements",
                 vector_of(element_type(3)), "objects",
                 /element type at 0x\h+ has 3 bits per element/),
    Case.refused("specialized vector of four-bit signed elements",
                 vector_of(element_type(4, signed: true)), "objects",
                 /element type at 0x\h+ is .*SIGNED-BYTE 4/),
    Case.refused("specialized vector of characters",
                 vector_of(f.lisp("STRING-CHAR")), "objects",
                 /element type at 0x\h+ is LISP:STRING-CHAR/),
    Case.refused("specialized vector typed by a lookalike symbol",
                 vector_of(f.symbol("SINGLE-FLOAT")), "objects",
                 /element type at 0x\h+ is SINGLE-FLOAT/),
    Case.refused("specialized vector typed by a string",
                 vector_of(f.string("T")), "objects",
                 /element type at 0x\h+ is "T"/),
    Case.refused("specialized vector past the end",
                 f.file(ip + f.byte_vector(1000, f.lisp("DOUBLE-FLOAT"), "")),
                 "objects", /run past the end/),
    Case.accepted("bit vector", f.file(ip + "\x20\x0a\xb4\xc0".b), "objects",
                  /in-package #\*1011010011\n\z/),
    Case.refused("structure typed by a string",
                 f.file(ip + f.structure(f.string("T"), f.fixnum(1))),
                 "objects",
                 /structure type at 0x\h+ is a string, not a symbol/),
    Case.refused("funcall of a string",
                 f.file(f.byte(f::FUNCALL) + f.string("F") + "\x00".b),
                 "objects",
                 /funcall callee at 0x\h+ is a string, not a symbol/),
    Case.refused("definition of a symbol",
                 f.file(f.byte(f::DEFINE) + f.symbol("F") + f.symbol("G")),
                 "objects",
                 /defined function at 0x\h+ is a symbol, not a function/),
    Case.accepted("function of 300 objects", long_function, "objects",
                  /\A\h+ call, 8 code bytes: (?:0 ){294}0\n\z/),
    Case.accepted("string in full with -d",
                  Fasl.file(ip + Fasl.string("A" * 100)), "objects -d",
                  /in-package "A{100}"\n\z/),
    Case.accepted("string cut short without -d",
                  Fasl.file(ip + Fasl.string("A" * 100)), "objects",
                  /in-package "A{60}\.\.\."\n\z/),
    Case.refused("odd code length",
                 Fasl.file("\x47\x34\x06\x35\x03".b + ("\x00".b * 6) +
                           ("\x03".b * 5)),
                 "objects", /not whole instructions/),
    Case.refused("package named by a 60,000-byte string",
                 long_package_name, "objects", /name of 60000 bytes/),
    Case.refused("package named by a list of references",
                 list_package_name, "objects",
                 /package name at 0x\h+ is a list, not a string/),
    Case.refused("symbol with a 65,000-byte name", long_symbol_name,
                 "objects", /name of 65000 bytes/),
    Case.accepted("escapes in names and strings",
                  Fasl.file(ip + Fasl.symbol(ESCAPE), ip + Fasl.string(ESCAPE)),
                  "objects", /in-package/),
    Case.accepted("integers of each encoding",
                  Fasl.file(ip + Fasl.list(*INTEGERS)), "objects",
                  INTEGERS_SHOWN),
    Case.accepted("bignums take reference indexes", bignum_numbering,
                  "objects",
                  /G\n\h+ in-package G\n\h+ in-package 2147483648\n\z/),
    Case.refused("bignum longer than the bound",
                 Fasl.file(ip + Fasl.bignum("\x01" * 257)), "objects",
                 /bignum of 257 bytes/),
    Case.accepted("bignum at the bound",
                  Fasl.file(ip + Fasl.bignum("\x01" * 256)), "objects",
                  /\A\h+ in-package \d{600,}\n\z/),
    Case.accepted("structure referring to itself", circular_structure,
                  "objects",
                  /#S\(T 1 #<circular 0>\)\n.*\n\h+ in-package G\n\z/),
    Case.accepted("vector, uninterned symbol and characters",
                  vector_symbol_character, "objects",
                  /#\(1 2\)\n.* #:TMP\n.* #:TMP\n.* #\\%\n.* #<char 0x0a>\n\z/),
    Case.accepted("symbol of the LUCID-COMMON-LISP package", lucid_symbol,
                  "objects",
                  output_of("in-package LUCID-COMMON-LISP:BAR", "in-package G",
                            "in-package G")),
    Case.refused("symbol whose package is NIL",
                 f.file(ip + f.qualified("\x03".b, "X")), "objects",
                 /symbol package at 0x\h+ is NIL, not a package/),
    Case.refused("symbol whose package refers to itself", self_named_symbol,
                 "objects", /symbol package at 0x\h+ is an object still being/)
  ]
end

# Cases of functions, calls and fields.
def form_cases
  escape_values = Fasl.list(Fasl.list(Fasl.list(Fasl.symbol(ESCAPE)),
                                      Fasl.symbol("BAR")))
  [
    Case.accepted("escape in a field's value list",
                  Fasl.file(field_form(field_call(0, 4), escape_values)),
                  "fields", /FOO/),
    Case.accepted("one field definition",
                  Fasl.file(field_form(field_call(3, 2), PLAIN_VALUES)),
                  "fields", /^1 field from 1 form naming DEFUC-FIELD-1$/),
    Case.refused("field call through an unresolved target",
                 Fasl.file(field_form(field_call(0, 4, resolve: false),
                                      PLAIN_VALUES)),
                 "fields", /DEFUC-FIELD-1/, output: /\A\z/),
    Case.refused("two field calls in one form",
                 Fasl.file(field_form(field_call(0, 4) + field_call(4, 4),
                                      PLAIN_VALUES)),
                 "fields", /2 calls/, output: /\A\z/),
    Case.refused("field outside the microword",
                 Fasl.file(field_form(field_call(126, 4), PLAIN_VALUES)),
                 "fields", /bits 126\.\.129/, output: /\A\z/),
    Case.refused("field defined by a form evaluated at load time",
                 evaluated_field, "fields",
                 /names DEFUC-FIELD-1 but is not traced: a form evaluated/,
                 output: /\A\z/),
    Case.accepted("return from trap", Fasl.file(trap_return_form), "calls",
                  /not traced: a return from trap/),
    Case.accepted("stack argument", stack_argument_form([]), "calls",
                  /\(F 1 2 3 4 5 "S"\)/),
    Case.accepted("stack argument overwritten by std",
                  stack_argument_form([slot_store(Sparc::STD, -0x5c)]),
                  "calls", /\(F 1 2 3 4 5 \?\)/),
    Case.accepted("stack argument overwritten by stb",
                  stack_argument_form([slot_store(Sparc::STB, -0x55)]),
                  "calls", /\(F 1 2 3 4 5 \?\)/),
    Case.accepted("shared code takes a reference index", shared_code,
                  "objects", /in-package G\n\h+ in-package G\n\h+ define H,/),
    Case.refused("code given by a reference to a symbol", code_not_code,
                 "objects", /begins with a symbol, not code/),
    Case.refused("shared string where a function's code belongs",
                 Fasl.file(Fasl.define("F", Fasl.function(
                   [], [], code: Fasl::SHARE + Fasl.string("S")
                 ))),
                 "objects", /begins with a string, not code/),
    Case.refused("call form whose code is shared", shared_thunk_code,
                 "calls", /expected opcode 0x35 at 0x\h+, not 0x45/),
    Case.refused("call form whose code has a prefix",
                 Fasl::HEADER + "\x47\x34\x06".b + ("\x45\x00".b * 100_000),
                 "objects", /expected opcode 0x35 at 0x\h+, not 0x45/),
    Case.refused("call form without a function",
                 Fasl.file("\x47".b + Fasl.symbol("F")), "objects",
                 /expected opcode 0x34 at 0x\h+, not 0x22/),
    Case.accepted("shared string takes a reference index", shared_string,
                  "objects", /in-package "S"\n\h+ in-package G\n\z/),
    Case.accepted("funcall at top level",
                  Fasl.file(Fasl.funcall("F", Fasl.fixnum(1),
                                         Fasl.string("S"))),
                  "calls", /\A\h+ \(F 1 "S"\)\n\z/),
    Case.accepted("funcall listed as an object",
                  Fasl.file(Fasl.funcall("F", Fasl.fixnum(1),
                                         Fasl.string("S"))),
                  "objects", /\A\h+ funcall \(F 1 "S"\)\n\z/),
    Case.accepted("field whose lists come as LIST* with shared tails",
                  dotted_field, "fields",
                  Regexp.new('\s3\s+2\s+0 4:3\s+0\s+FOO\n\s+values: ' \
                             '0,1=LOW 2=TWO NIL=NONE\n')),
    Case.accepted("field value list of 64 entries", field_of_values(64),
                  "fields", /^1 field from 1 form naming DEFUC-FIELD-1$/),
    Case.refused("field value list of 65 entries", field_of_values(65),
                 "fields", /value list not a list of at most 64 entries/,
                 output: /\A\z/),
    Case.accepted("field value list of 64 entries in a LIST*",
                  field_of_values(64, dotted: :tail), "fields",
                  /^1 field from 1 form naming DEFUC-FIELD-1$/),
    Case.refused("field value list of 65 entries in a LIST*",
                 field_of_values(65, dotted: :tail), "fields",
                 /value list not a list of at most 64 entries/,
                 output: /\A\z/),
    Case.accepted("field value list of 64 entries in one LIST*",
                  field_of_values(64, dotted: :items), "fields",
                  /^1 field from 1 form naming DEFUC-FIELD-1$/),
    Case.refused("field value list of 65 entries in one LIST*",
                 field_of_values(65, dotted: :items), "fields",
                 /value list not a list of at most 64 entries/,
                 output: /\A\z/),
    Case.accepted("field position of 15 terms", field_at_sum(16), "fields",
                  /\s15\s+2\s+0 16:15\s/),
    Case.refused("field position of 16 terms", field_at_sum(17), "fields",
                 /unrecognized field position/, output: /\A\z/),
    Case.refused("field form evaluated at load time, given as a LIST*",
                 dotted_evaluated_field, "fields",
                 /names DEFUC-FIELD-1 but is not traced: a form evaluated/,
                 output: /\A\z/),
    Case.accepted("form of 64 elements evaluated at load time",
                  evaluated_form_of(64), "fields",
                  /\A[^\n]*\n0 fields from 0 forms naming DEFUC-FIELD-1\n\z/),
    Case.refused("form of 65 elements evaluated at load time",
                 evaluated_form_of(65), "fields",
                 /form evaluated at load time at 0x\h+ is not a list of at/,
                 output: /\A\z/),
    Case.accepted("field defined by a funcall", funcall_field, "fields",
                  /^1 field from 1 form naming DEFUC-FIELD-1$/),
    Case.refused("field named only as a funcall's argument",
                 Fasl.file(Fasl.funcall("F", Fasl.symbol("DEFUC-FIELD-1"))),
                 "fields", /makes 0 calls to it/, output: /\A\z/),
    Case.accepted("shared function takes a reference index",
                  shared_function, "objects",
                  /in-package G\n\h+ in-package #<function at 0x\h+>\n\z/),
    Case.new("check: a definition naming its symbol", self_naming_definition,
             "check", 0, nil, /: ok, 1 definition\n/),
    Case.new("check: a definition not naming its symbol",
             Fasl.file(Fasl.define("F", Fasl.function(Sparc::RETURN, []))),
             "check", 1, nil,
             /: 1 definition, 1 not naming its symbol, the first at 0x/),
    Case.new("check: a refused file", Fasl::HEADER + "\x60".b, "check", 2,
             nil, /: refused: invalid opcode 0x60 at 0x\h+\n/)
  ]
end

# Cases of the bounds on printing.
def printing_cases
  [
    Case.accepted("shared lists printed within a bound",
                  shared_amplification, "objects", LINES_WITHIN_BOUND),
    Case.accepted("shared empty lists printed within a bound",
                  empty_list_amplification, "objects", LINES_WITHIN_BOUND),
    Case.accepted("lists cut by nesting printed within a bound",
                  nesting_cut_amplification, "objects", LINES_WITHIN_BOUND),
    Case.accepted("shared LIST* objects printed within a bound",
                  dotted_amplification, "objects", LINES_WITHIN_BOUND),
    Case.accepted("field defaults shown from long vectors",
                  vector_default_amplification, "fields",
                  /^4600 fields from 4600 forms naming DEFUC-FIELD-1\n\z/,
                  timeout: 10),
    Case.accepted("field value list printed within a bound",
                  field_value_amplification, "fields", LINES_WITHIN_BOUND),
    Case.accepted("references of each reference opcode", high_references,
                  "objects", HIGH_REFERENCES_SHOWN),
    Case.accepted("shared blank string printed many times",
                  shared_blank_string, "objects", LINES_WITHIN_BOUND),
    Case.accepted("field defaults shown from a shared list",
                  field_default_amplification, "fields",
                  /^4000 fields from 4000 forms naming DEFUC-FIELD-1\n\z/,
                  timeout: 10)
  ]
end

def cases
  structure_cases + numbering_cases + kind_cases + form_cases +
    printing_cases
end

# The checks of the cases and of the usage errors.
class Suite < Checks
  # Run one case on its file in dir and check how it ended.
  def run_case(dir, test)
    path = File.join(dir, "#{test.label.tr('^a-z0-9', '-')}.sbin4")
    File.binwrite(path, test.contents)
    run = run_bounded(TOOL, [*test.command.split, path],
                      timeout: test.timeout)
    problems = run_problems(run, "lfasl.rb", status: test.status,
                            error: test.error, output: test.output)
    check(test.label, problems.empty?, problems.join("; "))
  end

  # Usage errors: no arguments, an unknown command, a missing file.
  def test_usage(dir)
    run = run_bounded(TOOL, [])
    check("usage: no arguments", run.status == USAGE_STATUS, run.ending)
    run = run_bounded(TOOL, ["dump", File.join(dir, "x")])
    check("usage: unknown command", run.status == USAGE_STATUS, run.ending)
    run = run_bounded(TOOL, ["objects", File.join(dir, "absent.sbin4")])
    problems = run_problems(run, "lfasl.rb", status: REFUSED_STATUS,
                            error: /absent/, output: nil)
    check("missing file", problems.empty?, problems.join("; "))
    run = run_bounded(TOOL, ["check"])
    check("usage: check without files", run.status == USAGE_STATUS,
          run.ending)
  end

  # Failures outside the file: a standard output that cannot be written,
  # and an internal error, injected through RUBYOPT from a directory of its
  # own; and the cap on the whole output, which the runner's bound on
  # output would hide, so standard output goes to a file.
  def test_environment(dir)
    path = File.join(dir, "environment.sbin4")
    File.binwrite(path, Fasl.file(Fasl.in_package(Fasl.symbol("G"))))
    run = run_redirected(["objects", path], [File::NULL, File::RDONLY], dir)
    check("standard output not writable",
          run.status == REFUSED_STATUS &&
            run.stderr.match?(ONE_LINE_CANNOT_WRITE),
          "#{run.ending}, stderr #{run.stderr[0, 200].inspect}")
    test_fault(path)
    test_output_cap(dir)
  end

  private

  def test_fault(path)
    Dir.mktmpdir("lfasl-fault") do |fault_dir|
      fault = File.join(fault_dir, "fault.rb")
      File.write(fault, FAULT)
      run = with_rubyopt("-r#{fault}") { run_bounded(TOOL, ["objects", path]) }
      problems = run_problems(run, "lfasl.rb", status: 3,
                              error: /unexpected TypeError: injected fault/,
                              output: /\A\z/)
      check("internal error", problems.empty?, problems.join("; "))
    end
  end

  def test_output_cap(dir)
    path = File.join(dir, "output-cap.sbin4")
    File.binwrite(path, output_past_the_cap)
    out = File.join(dir, "output-cap.out")
    run = run_redirected(["objects", "-d", path], out, dir)
    size = File.size(out)
    File.delete(out)
    check("output stops at the cap",
          run.status == REFUSED_STATUS &&
            run.stderr.match?(ONE_LINE_OUTPUT_CAP) &&
            size.between?(MAX_TOOL_OUTPUT - 70_000, MAX_TOOL_OUTPUT),
          "#{run.ending}, #{size} bytes, " \
          "stderr #{run.stderr[0, 200].inspect}")
  end

  # Run lfasl.rb with args, its standard output redirected to out (a
  # Process.spawn redirection) and its standard error to a file in dir.
  # Returns how it ended, as a Run with no standard output; it is killed
  # after time_bound(TIMEOUT) seconds.
  def run_redirected(args, out, dir)
    limit = time_bound(TIMEOUT)
    err_path = File.join(dir, "redirected.err")
    pid = Process.spawn(RbConfig.ruby, TOOL, *args, in: File::NULL, out: out,
                        err: err_path)
    deadline = monotonic_now + limit
    status = nil
    until status || monotonic_now > deadline
      sleep POLL
      status = Process.wait2(pid, Process::WNOHANG)&.last
    end
    stop_reason = if status then signal_reason(status)
                  else "killed: no exit in #{limit} s"
                  end
    Run.new(stop_reason ? nil : status.exitstatus, "".b,
            File.binread(err_path), stop_reason)
  ensure
    stop(pid) if pid && status.nil?
  end

  # Run the block with RUBYOPT set to value for the runs it starts.
  def with_rubyopt(value)
    saved = ENV.fetch("RUBYOPT", nil)
    ENV["RUBYOPT"] = value
    yield
  ensure
    saved ? ENV["RUBYOPT"] = saved : ENV.delete("RUBYOPT")
  end
end

ONE_LINE_CANNOT_WRITE = /\Alfasl\.rb: cannot write the output: [^\n]*\n\z/
MAX_TOOL_OUTPUT = 64 << 20      # lfasl.rb's cap on standard output
ONE_LINE_OUTPUT_CAP =
  /\Alfasl\.rb: .*: output larger than #{MAX_TOOL_OUTPUT} bytes\n\z/

def main
  suite = Suite.new
  Dir.mktmpdir("lfasl-test") do |dir|
    cases.each { |test| suite.run_case(dir, test) }
    suite.test_usage(dir)
    suite.test_environment(dir)
  end
  suite.finish
rescue SystemCallError, IOError => e
  $stderr.puts "test-lfasl.rb: cannot run: #{e.message}"
  2
end

exit main

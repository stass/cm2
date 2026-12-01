#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Read a Lucid Common Lisp 4.0.1 SPARC fasl file (".sbin4") as data.
#
# Usage:
#
#   lfasl.rb objects FILE [-d]    list the top-level items and their constants
#   lfasl.rb calls FILE           list the calls each top-level form makes
#   lfasl.rb fields FILE [-d]     list the microword fields the file defines
#   lfasl.rb check FILE...        check the reference numbering of each file
#
# -d prints documentation strings in full; without it they are cut short.
# Either way the output of objects, calls and fields carries text from the
# file, so output made from Thinking Machines files stays in the historical/
# repository. check prints only file names, counts and
# diagnostics.
#
# check tests the numbering of remembered objects (see Numbering) against
# the definitions. A function's first header item is its name (see [5]
# below), and in the files a definition reads the symbol it defines first
# and gives it again in the function by a reference (files), so a
# numbering error shows as a definition whose function names another
# object. check prints a line for each file, ok or the count of such
# definitions, and a summary.
#
# The file is untrusted. Nothing in it is executed or loaded into a Lisp: the
# reader decodes the object stream, and for "calls" and "fields" a small
# interpreter follows the register moves of each top-level form's SPARC code
# to recover the arguments of the calls it makes. Sizes, nesting depth,
# object counts, the lists taken apart, and name, number and element
# lengths are capped, every read is bounds-checked, and a malformed or
# unfamiliar file produces a one-line diagnostic on standard error. A file
# can refer to one shared object many times, so each output line has a
# budget of SHOW_LIMIT characters (see ObjectText) and the whole output
# ends at MAX_OUTPUT bytes. Every line written passes through one
# function, emit, which enforces that limit and replaces any byte outside
# printable ASCII, so nothing from the file reaches the terminal as a
# control sequence.
#
# Exit status: 0 on success; 1 when check finds a definition that does not
# name its symbol; 2 for a usage error, a file the reader refuses (with its
# diagnostic) or output that cannot be written; 3 for an internal error,
# which is a bug.
#
# Format. The source is Lucid's own fasl loader, read statically from the
# Lisp images TMC saved with Sun Common Lisp 4.0.1, none of which was run:
# the image starlisp-simulator of bands.sun4, CMSS 6.1 tape 2 file 1
# (member starlisp-simulator.Z, expanded), SHA-256
#   8dbcd2e7f0582efd26b97fbce1ea2d497fea7cc6670efd113574c6e526ba9a2d
# and the image lisp-paris of the same file, SHA-256
#   8415911825fe22ca70bfd655f7042249975edd7fdfa19939c403a9881c731941
# Both hold the loader's dispatch vector *FASLOPS*, a handler for each
# opcode up to 0x55; the handlers were read in the first. A handler is
# named below without its prefix FUN-FASLIN-, and another function of the
# loader by its full name. Every point is read from the loader's code
# unless it is marked: "files" marks a point inferred from the files, which
# parse completely and consistently under it, "an inference" one that
# nothing checks, and "the layout of a procedure in the images" one read
# from the data of the images.
#
# Lucid's source for the loader and the compiler's writer corroborates the
# formats: Lucid 4.0 source, rumpy/pa-fcs-4-0/non-kanji/src/fasl/, files
# faslin.lisp, faslout.lisp and common-fasl-decls.lisp, of the HP PA
# release of 18 June 1990, about two and a half weeks before the date of
# Sun Common Lisp 4.0.1, 6 July 1990; TMC saved the images in October and
# November 1991. The images remain the evidence, as their code vectors and
# relocation may differ from HP PA's. The source agrees with them on every
# point below that both cover; where it adds a point, the point says so.
#
#   - A text header comes first (FASLIN-VERIFY-HEADER): after any NUL
#     bytes, the line "FASL FILE:", lines up to one that begins "FASL
#     version ", then lines up to "BINARY DATA FOLLOWS:", where the line
#     after "SOURCES:" or "FEATURES:" is data. A line ends at a newline,
#     and a carriage return stands for the byte after it
#     (FASLIN-READ-STRING-LINE). Lines compare without regard to case,
#     except the first byte, F. The loader also checks the version and the
#     features, and the reader does not. Objects follow up to STOP, 0x3a,
#     each read and then dropped (FASLIN-GROUP): an object that acts at
#     load time, such as a definition, acts as it is read. After STOP come
#     a byte, the text "END OF FASL DATA" and a byte, of which the loader
#     checks only the text (FASLIN-VERIFY-TRAILER). FASLOAD then reads
#     further groups, each with a header, objects up to STOP, a trailer and
#     numbering from 0, until only NUL bytes remain, and loads nothing
#     from a file that has none. Every recovered file holds one group,
#     ending in newline, text and newline (files); the reader refuses a
#     second, and a file with no group.
#   - An opcode up to 0x55 selects a handler; 0x80-0xff begin a reference
#     (see References); 0x56-0x7f are invalid (FASLIN-OBJECT-MEMO).
#   - A length or count, n in the table, is one byte below 0xfd, or 0xfd,
#     0xfe or 0xff and then a big-endian number of 2, 3 or 4 bytes
#     (FASLIN-FASLNUM). A magnitude is n big-endian bytes
#     (FASLIN-N-BYTE-UNSIGNED).
#   - Objects, by opcode and handler, with their payload and numbering
#     (see Numbering):
#
#       Opcode     Handler                     Payload               Num.
#       0x03 0x04  NIL, T                      none                  0x01
#       0x3c-0x44  0 ... 8                     none: fixnums 0-8     never
#       0x05-0x0a  1-BYTE-POSITIVE-INTEGER,    1-3 magnitude bytes   0x01
#                  1-BYTE-NEGATIVE-INTEGER,    (FASLIN-MAKE-FIXNUM)
#                  ... 3-BYTE-NEGATIVE-INTEGER
#       0x0d 0x0e  BIG-POSITIVE-INTEGER,       n, magnitude          yes
#                  BIG-NEGATIVE-INTEGER
#       0x0f-0x12  NEGATIVE-FLOAT-E,           see Floats            yes
#                  POSITIVE-FLOAT-E,
#                  NEGATIVE-FLOAT+E,
#                  POSITIVE-FLOAT+E
#       0x13       RATIO                       2 integer objects     yes
#       0x14       COMPLEX                     2 number objects      yes
#       0x15       STRING-CHARACTER            code byte             0x01
#       0x46       BYTE-SPECIFIER              n size, n position    never
#       0x17-0x1d  1-CHAR-STRING ...           1-7 bytes             0x01
#                  7-CHAR-STRING
#       0x1e       STRING                      n, n bytes            0x01
#       0x22       SYMBOL                      n, name [1]           yes
#       0x50       INHERITED-SYMBOL            n, name [1]           yes
#       0x23       KEYWORD                     n, name               yes
#       0x21       UNINTERNED-SYMBOL           n, name               yes
#       0x51-0x53  LISP-SYMBOL,                n, name [2]           yes
#                  LUCID-COMMON-LISP-SYMBOL,
#                  RUNTIME-SUPPORT-SYMBOL
#       0x4f 0x54  HOMED-SYMBOL,               package object, flag  yes
#                  SHADOWING-SYMBOL            byte, n, name [3]
#       0x4c       PACKAGE                     a string object       yes
#       0x25-0x2d  1-LIST ... 9-LIST           1-9 objects           0x01
#       0x2e       LIST                        n, n objects          0x01
#       0x2f-0x31  1-LIST* ... 3-LIST*         1-3 objects, then     0x01
#                                              the final cdr
#       0x32       LIST*                       n, n - 1 objects,     0x01
#                                              then the final cdr
#       0x1f       SIMPLE-GENERAL-VECTOR       n, n objects          0x01
#       0x20       SIMPLE-BIT-VECTOR           n, n bits [4]         0x01
#       0x4e       SIMPLE-BYTE-VECTOR          n, element type       0x01
#                                              object, elements [4]
#       0x24       DEFSTRUCT-INSTANCE          n, type (a symbol     yes
#                                              object), n objects
#       0x34       PROCEDURE                   n, n objects [5]      0x01
#       0x35       CODE                        n halfwords, code     0x01
#       0x55       NAMED-FOREIGN-POINTER       n, name               0x01
#       0x33       DEFINE-PROCEDURE            name object, function never
#                                              object
#       0x47       TOPLEVEL-THUNK              a function [5]        never
#       0x36       FUNCALL                     callee (a symbol      0x01
#                                              object), n, n objects
#       0x37       EVAL-OBJECT                 a form, one object    0x01
#       0x4b       DO-IN-PACKAGE               one object            never
#       0x3a       STOP                        none                  never
#       0x80-0xfe  a reference                 index byte            never
#       0xff       a reference                 2-6 index bytes       never
#
#     [1] 0x22 interns its name in the current package, and 0x50 finds it
#         there as an inherited symbol; both print without a package.
#     [2] In the packages LISP, LUCID-COMMON-LISP (nickname LCL) and
#         LUCID-RUNTIME-SUPPORT (nickname LRS): the values the images give
#         the variables these handlers use. The writer gives every symbol
#         whose home is one of them by these opcodes, except T and NIL
#         (faslout.lisp, FASLOUT-DO-OUTPUT). The opcode does not record
#         whether the symbol is external there, so it prints with one
#         colon.
#     [3] The package object is a package, or a string or symbol naming
#         one (the reader refuses NIL and T). The flag byte is nonzero if
#         the symbol was external in that package when the file was
#         compiled, printed PKG:NAME, and zero if not, printed PKG::NAME
#         (FASLIN-EXISTING-SYMBOL; the compiler's
#         FASLOUT-QUALIFIED-HOMED-SYMBOL writes 1 or 0). The name is bytes,
#         not an object. 0x54 marks a symbol that was a shadowing symbol.
#     [4] The bits of 0x20, and 0x4e elements of 1, 2 or 4 bits, are
#         packed from the top bit of each byte down (FILL-BITS-VECTOR).
#         0x4e's element type decides the rest: for the LISP symbols
#         SINGLE-FLOAT and DOUBLE-FLOAT, IEEE values of 4 or 8 big-endian
#         bytes; for (UNSIGNED-BYTE b) or (SIGNED-BYTE b) with b over 4,
#         ceiling(b/8) big-endian bytes each, a signed one less 2^b when it
#         is at least 2^(b-1); for (UNSIGNED-BYTE b) with b of 1, 2 or 4,
#         packed bits; for any other symbol, n objects. The loader rejects
#         STRING-CHAR, BIT, CHARACTER and other lists. So does the reader,
#         which also refuses (SIGNED-BYTE b) with b up to 4, whose packed
#         bits the loader stores into an array whose layout is not known
#         here; b over MAX_ELEMENT_BITS; and a symbol of another package
#         named like one of these types, which the loader tells apart by
#         package and the reader cannot.
#     [5] A function's first object is its code block (files), then come
#         four header items, the first its name, and its constants (the
#         layout of a procedure in the images). A code block is 0x35, its
#         length in halfwords (even: whole instructions, files) and
#         big-endian SPARC code. A function given by 0x34 may take its
#         code by a reference, so functions can share a block. A top-level
#         thunk is 0x34 and n, then the code block as 0x35 and its payload,
#         then n - 1 objects, with no prefix or reference in place of 0x34
#         or 0x35 (TOPLEVEL-THUNK); it runs once at load time. So no thunk
#         shares its code, and the code the tracer reads is at most the
#         file.
#
#   - Lists. The compiler writes a list as LIST* whenever its tail is
#     shared, giving the tail as the final cdr (faslout.lisp, the cons case
#     of FASLOUT-DO-OUTPUT). So wherever the reader needs a list (a 0x4e
#     element type, a field's position or value list, a form evaluated at
#     load time) it takes a LIST* whose final cdr is a list as that list.
#   - Floats. 0x0f-0x12 give the signs of a float and of its exponent:
#     0x0f negative with a negative exponent, 0x10 positive with a
#     negative one, 0x11 negative with a positive one, 0x12 both positive.
#     Two bytes follow, the exponent's magnitude E, big-endian, then n and
#     a magnitude, the significand M. The value is M x 2^E with E signed,
#     which the loader rounds to a double-float (FASLIN-SOLITARY-FLOAT,
#     INTEGER-ENCODE-FLOAT). The reader decodes these numbers and rounds
#     nothing: a value that is exactly a double prints as the shortest
#     decimal that reads back as that double (Ruby's Float#to_s), and any
#     other as "#<float M*2^E>". A zero significand prints as 0.0, or -0.0
#     with a negative sign (an inference). The writer gives an infinity as
#     0x11 or 0x12 with E of 0xffff and M of 1 and refuses a NaN
#     (faslout.lisp, FASLOUT-DO-OUTPUT), so an infinity prints as
#     "#<float 1*2^65535>" or its negative. 0x4e floats print the same way,
#     single-floats by the shortest decimal that reads back as the
#     single-float, and the bits of an infinity or NaN in hexadecimal.
#   - Numbering. References name remembered objects, numbered from 0 in
#     the order they take an index (FASLIN-GROUP starts the count at -1,
#     and ALLOC-MEMOINDEX adds one before each use). Each kind of object
#     has a default, the table's last column: "yes" kinds take an index
#     unless 0x02 precedes them, "0x01" kinds only when 0x01 precedes
#     them, and "never" kinds never do. 0x01 (MEMORIZE-NEXT-OBJECT) and
#     0x02 (DO-NOT-MEMORIZE-NEXT-OBJECT) apply to the next object only,
#     not to its contents. 0x45 (PROCEDURE-CONTENTS-OBJECT) chooses where Lucid
#     allocates the next object and puts its numbering back to its
#     default, so 0x45 0x01 X numbers X, and 0x01 0x45 X numbers it only
#     by default (FASLIN-OBJECT-INTERNAL, MAYBE-MEMORIZE,
#     MAYBE-ALLOC-MEMOINDEX). An object takes its index before reading any
#     object of its contents, which may refer to it; such a reference
#     prints as "#<circular N>" and is never followed. (The kinds that the
#     loader numbers after their contents have no objects among them, so
#     they number the same.) For a ratio, complex number, package, 0x4f or
#     0x54 symbol, 0x36 or 0x37, and for the type of 0x4e or 0x24, the
#     loader fills the slot only after reading those objects, so a
#     reference from among them finds the slot empty (faslin.lisp); the
#     reader prints it as "#<circular N>" all the same, and refuses it
#     wherever an object of a given kind is required. The compiler writes
#     0x45 0x01 before a constant that it shares and references after it
#     (files). A numbered 0x37 is the exception to "a reference names
#     the object": once the form is evaluated, the loader stores a fixed
#     string of its own in the slot, not the value (EVAL-OBJECT;
#     faslin.lisp agrees). The reader does not reproduce that text: a
#     reference to the slot prints as "#<placeholder N>", and the reader
#     refuses it where an object of a given kind is required. No recovered
#     file refers to such a slot.
#   - References. Opcode 0xfe - k and an index byte i name object 256k + i,
#     for indexes up to 32,511. Opcode 0xff and a big-endian index i of 2
#     bytes name object 32,512 + i; i of 0xfffe stands for a 3-byte i that
#     follows, and 0xffff for a 4-byte one (FASLIN-OBJECT-MEMO, which keeps
#     those objects in *FASLIN-BIG-TABLE*). The writer uses the shortest
#     form (faslout.lisp, FASLOUT-MEMOREF); no file of the archive needs
#     0xff.
#   - Load-time forms. At top level the reader lists 0x4b, 0x47, 0x33,
#     0x36 and 0x37 as items. Inside another object, 0x36 prints as
#     "#,(F ARGS)" and 0x37 as "#,FORM", standing for the values that
#     the call and the evaluation give; 0x47, 0x33 and 0x4b print as
#     "#<call at ...>", "#<define NAME>" and "#<in-package NAME>",
#     where the loader's value is NIL, the value of the definition and T
#     (faslin.lisp).
#   - Fixnums are tagged with two zero bits, so an immediate operand v in
#     code stands for v / 4; argument counts travel in %g4 the same way.
#     Code loads constant k (from 0) as "ld [%i5 + 0x12 + 4k]", so %i5
#     holds the function's constant vector (files, and the layout of a
#     procedure in the images).
#   - A call loads the callee symbol's function cell ("ld [sym + 0xd]"),
#     the code address from it ("ld [cell - 2]"), and jumps through that
#     address minus 2 with "jmpl ..., %o7", with "save" in the delay slot.
#     Arguments go in %o0-%o4 and the sixth on the stack at [%sp - 0x58].
#     A form returns with "ret" and "restore" in the delay slot (files).
#
# The call tracer models only that straight-line subset. It refuses a form
# that contains a branch, a direct call, any other indirect jump, a return
# from trap (rett), or a window change outside the call and return
# sequences; every other instruction that writes an integer register makes
# that register unknown. It follows the values a form uses: the constant
# vector (initially in %i5), the stack pointer (in %sp, which a call
# preserves), constants, fixnums, a symbol's function cell and the code
# address in it. Only a word store at [%sp - 0x58] sets the sixth argument;
# any other store that may overlap that slot makes it unknown. A
# conditional trap (ticc) is treated as not taken: Lucid's code uses it for
# error checks, so a taken trap ends the form (an inference). A form that
# Lucid evaluates at load time (0x37 at top level) has no code to trace.
#
# Microword fields. rev-4-uwdefs-ram defines each field with one top-level
# form that calls DEFUC-FIELD-1 with the field's name, first bit, width,
# default value, documentation and value list. The first bit is either an
# immediate or a constant form (+ a b ...), evaluated here. "fields" prints
# them; research/microword-fields.txt records them with their citations.
# Every top-level form that names DEFUC-FIELD-1 must make exactly one call
# to it, with the callee resolved, and no call whose callee is unknown;
# otherwise the file is refused. So each such form yields one field, and
# "fields" ends with the count of both.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6. The
# file must therefore parse under that Ruby: no endless method definitions.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "lfasl.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

MAX_FILE = 16 << 20         # far above the largest fasl (435 KB)
MAX_DEPTH = 64              # nesting of objects (real: 15)
# Objects, numbering prefixes and references in a file: at most 35,096 in
# the archive, and 99,049 in Lucid's output for 33,000 shared constants.
MAX_OBJECTS = 1 << 20
MAX_SUM_TERMS = 16          # terms of a (+ ...) position form
MAX_ARGUMENTS = 16          # argument count the tracer accepts
MAX_LIST = 64               # elements of a list taken apart (real: 23)
DOC_SHOWN = 60              # characters of a documentation string without -d
DEFAULT_SHOWN = 8           # characters of a field's default value
MAX_NAME = 256              # bytes in a symbol or package name (real: 90)
MAX_BIGNUM = 256            # magnitude bytes of a number (real ones: <= 32)
MAX_ELEMENT_BITS = 32       # bits of an integer element of a 0x4e vector
SHOW_DEPTH = 8              # list nesting printed before "..."
SHOW_LIMIT = 1 << 16        # budget for the characters of one line
MAX_OUTPUT = 64 << 20       # bytes written to standard output (real: < 2 MB)
EXIT_MISNAMED = 1           # check: a definition not naming its symbol
EXIT_REFUSED = 2            # a usage error, or a file the reader refuses
EXIT_BUG = 3                # an internal error
# The text header (see the header comment): its first byte, which the
# loader compares with case, and the lines it compares without.
HEADER_START = "F".ord
HEADER_FIRST_LINE = "FASL FILE:"
HEADER_VERSION = /\AFASL version /i          # the start of a line
HEADER_DATA_LINES = %w[SOURCES: FEATURES:].freeze # each before a line of data
HEADER_END = "BINARY DATA FOLLOWS:"
CR, LF = 13, 10
TRAILER = "END OF FASL DATA".b
FIELD_DEFINER = "DEFUC-FIELD-1"
FIELD_ARGUMENTS = 6
WORD_BITS = 128             # a microword
MAX_FIELD_WIDTH = 32

# Object-stream opcodes (see the header comment).
OP_MEMORIZE, OP_DO_NOT_MEMORIZE, OP_CONTENTS = 0x01, 0x02, 0x45
OP_NIL, OP_T = 0x03, 0x04
OP_FIXNUM_FIRST, OP_FIXNUM_LAST = 0x05, 0x0a  # 1-3 bytes, + and -
OP_BIGNUM, OP_NEGATIVE_BIGNUM = 0x0d, 0x0e
# Floats, by the signs of the value and the exponent.
OP_FLOAT_NN, OP_FLOAT_PN, OP_FLOAT_NP, OP_FLOAT_PP = 0x0f, 0x10, 0x11, 0x12
OP_RATIO, OP_COMPLEX = 0x13, 0x14
OP_CHARACTER = 0x15
OP_STRING1, OP_STRING7, OP_STRING = 0x17, 0x1d, 0x1e
OP_VECTOR, OP_BIT_VECTOR = 0x1f, 0x20
OP_UNINTERNED, OP_SYMBOL, OP_KEYWORD = 0x21, 0x22, 0x23
OP_STRUCTURE = 0x24
OP_LIST1, OP_LIST9, OP_LISTN = 0x25, 0x2d, 0x2e
OP_DOTTED1, OP_DOTTED3, OP_DOTTEDN = 0x2f, 0x31, 0x32
OP_DEFINE, OP_FUNCTION, OP_CODE = 0x33, 0x34, 0x35
OP_FUNCALL, OP_EVAL = 0x36, 0x37
OP_STOP = 0x3a
OP_FIX0, OP_FIX_LAST = 0x3c, 0x44
OP_BYTESPEC, OP_CALL = 0x46, 0x47
OP_IN_PACKAGE, OP_PACKAGE = 0x4b, 0x4c
OP_BYTE_VECTOR, OP_QUALIFIED, OP_INHERITED = 0x4e, 0x4f, 0x50
OP_SYMBOL_LISP, OP_SYMBOL_LCL, OP_SYMBOL_LRS = 0x51, 0x52, 0x53
OP_SHADOWING, OP_FOREIGN = 0x54, 0x55
OP_REF_FIRST, OP_REF_LAST, OP_BIG_REF = 0x80, 0xfe, 0xff
# The first index that the opcodes OP_REF_FIRST-OP_REF_LAST cannot reach:
# 127 tables of 256 (see References).
FIRST_BIG_INDEX = 256 * (OP_REF_LAST - OP_REF_FIRST + 1)
# The bytes of an OP_BIG_REF index after each 2-byte escape.
BIG_INDEX_ESCAPES = { 0xfffe => 3, 0xffff => 4 }.freeze
# The extra bytes of a length after each prefix byte (FASLIN-FASLNUM).
LENGTH_PREFIXES = { 0xfd => 2, 0xfe => 3, 0xff => 4 }.freeze

# The numbering default of each object kind, as in the header's table:
# :yes, :on_request (only after 0x01) or :never. Opcodes up to 0x55 missing here
# are refused (see refuse_opcode), so this is the one list of the kinds
# the reader decodes.
NUMBERING = {
  yes: [OP_BIGNUM, OP_NEGATIVE_BIGNUM, *OP_FLOAT_NN..OP_FLOAT_PP, OP_RATIO,
        OP_COMPLEX, OP_UNINTERNED, OP_SYMBOL, OP_KEYWORD, OP_INHERITED,
        OP_SYMBOL_LISP, OP_SYMBOL_LCL, OP_SYMBOL_LRS, OP_QUALIFIED,
        OP_SHADOWING, OP_PACKAGE, OP_STRUCTURE],
  on_request: [OP_NIL, OP_T, *OP_FIXNUM_FIRST..OP_FIXNUM_LAST, OP_CHARACTER,
               *OP_STRING1..OP_STRING, OP_VECTOR, OP_BIT_VECTOR,
               OP_BYTE_VECTOR, *OP_LIST1..OP_DOTTEDN, OP_FUNCTION, OP_CODE,
               OP_FUNCALL, OP_EVAL, OP_FOREIGN],
  never: [*OP_FIX0..OP_FIX_LAST, OP_BYTESPEC, OP_DEFINE, OP_CALL,
          OP_IN_PACKAGE, OP_STOP]
}.each_with_object({}) do |(default, opcodes), table|
  opcodes.each do |opcode|
    if table.key?(opcode) # a bug in this table
      $stderr.puts format("lfasl.rb: opcode 0x%02x listed twice", opcode)
      exit EXIT_BUG
    end
    table[opcode] = default
  end
end.freeze

# Opcodes the loader reads but the reader does not: 0x16 CHARACTER (with
# bits and font), 0x48 DEFINE-FUNCTION, 0x49 DEFINE-MACRO, 0x4a
# CBLOCK-ENTRY and 0x4d HASH-TABLE. No recovered file uses them. Any other
# opcode missing from NUMBERING is one the loader rejects.
UNSUPPORTED = [0x16, 0x48, 0x49, 0x4a, 0x4d].freeze

# Element types of 0x4e that the loader recognizes by symbol (see [4]).
ELEMENT_TYPE_NAMES = %w[SINGLE-FLOAT DOUBLE-FLOAT STRING-CHAR BIT CHARACTER
                        SIGNED-BYTE UNSIGNED-BYTE].freeze
LISP_PACKAGE = "LISP"

# Lucid's calling sequence (see the header comment).
CONST_BASE = 0x12           # constant k is at [%i5 + CONST_BASE + 4k]
HEADER_ITEMS = 4            # function header items before the constants
STACK_ARG_OFFSET = -0x58    # where the sixth argument is stored
REGISTER_ARGUMENTS = 5      # arguments passed in %o0-%o4
SYMBOL_FUNCTION = 0x0d      # offset of a symbol's function cell
CELL_CODE = -2              # offset of the code address in a function cell
CODE_ENTRY = -2             # jmpl offset from that code address

# SPARC registers.
REG_G0, REG_G1, REG_G4 = 0, 1, 4
REG_O0, REG_SP, REG_O7 = 8, 14, 15          # %sp is %o6
REG_I5, REG_I7 = 29, 31
# Registers a callee may change: %g2-%g7 and %o0-%o7, except %sp, which
# the callee's save and restore preserve.
CALL_CLOBBERED = [*2..7, *8..13, 15].freeze

# SPARC instruction formats and opcodes.
FMT_BRANCH, FMT_CALL, FMT_ARITH, FMT_MEMORY = 0, 1, 2, 3
OP2_SETHI = 4
OP2_BRANCHES = [2, 6, 7].freeze            # Bicc, FBfcc, CBccc
OP3_OR = 0x02
OP3_JMPL, OP3_RETT, OP3_SAVE, OP3_RESTORE = 0x38, 0x39, 0x3c, 0x3d
# Arithmetic-format instructions that write no integer register: wr,
# FPop, CPop, ticc (treated as not taken, see the header), flush.
OP3_NO_RESULT = [*0x30..0x37, 0x3a, 0x3b].freeze
OP3_LD, OP3_ST = 0x00, 0x04
OP3_DOUBLE_LOADS = [0x03, 0x13].freeze       # ldd, ldda
OP3_INTEGER_LOADS = [*0x00..0x03, *0x08..0x0b, *0x10..0x13,
                     *0x18..0x1b].freeze
# Loads that also store: ldstub, swap, and their alternate-space forms.
OP3_LOAD_STORES = [0x0d, 0x0f, 0x1d, 0x1f].freeze
OP3_OTHER_LOADS = [*0x20..0x23, *0x30..0x33].freeze   # FP, coprocessor
# Stores in the form's own address space, by the bytes they write: integer
# (st, stb, sth, std), floating-point and coprocessor stores.
STORE_SIZES = { 0x04 => 4, 0x05 => 1, 0x06 => 2, 0x07 => 8,
                0x24 => 4, 0x25 => 4, 0x26 => 8, 0x27 => 8,
                0x34 => 4, 0x35 => 4, 0x36 => 8, 0x37 => 8 }.freeze
# Alternate-space stores, whose target the tracer cannot place.
OP3_ALTERNATE_STORES = [*0x14..0x17].freeze
RETURN_OFFSET = 8

class FaslError < StandardError
end

# A top-level form whose code the tracer does not model.
class TraceError < FaslError
end

# A symbol: its package as printed before the colon (nil for one printed
# without a package, "" for a keyword, "#" for an uninterned symbol), its
# name, and whether it was internal in its package (printed with two
# colons; see [3] in the header).
LispSymbol = Data.define(:package, :name, :internal) do
  def initialize(package:, name:, internal: false)
    super
  end

  def to_s
    return name if package.nil?

    "#{package}#{internal ? '::' : ':'}#{name}"
  end
end
Package = Data.define(:name)
ByteSpec = Data.define(:size, :position)
Character = Data.define(:code)
SimpleVector = Data.define(:items)
# A structure: its type, then its slot values.
Structure = Data.define(:items)
# A float of opcodes 0x0f-0x12: its sign, significand and signed exponent.
LispFloat = Data.define(:negative, :significand, :exponent)
# An IEEE float of a 0x4e vector: its width in bits (32 or 64) and bits.
IeeeFloat = Data.define(:width, :bits)
Ratio = Data.define(:numerator, :denominator)
LispComplex = Data.define(:real, :imaginary)
# A list made by LIST*: one or more objects, then the final cdr.
DottedList = Data.define(:items, :tail)
# A specialized vector (0x4e): its element type and its elements, an Array
# of objects or PackedElements.
ByteVector = Data.define(:type, :elements)
# A bit vector (0x20): its length and the bytes that hold its bits.
BitVector = Data.define(:size, :data)
ForeignPointer = Data.define(:name)
# A block of SPARC code: its instruction words, big-endian in the file.
Code = Data.define(:words) do
  def bytesize
    4 * words.size
  end
end
# A function object: its offset, its Code, header items and constants.
Function = Data.define(:offset, :code, :header, :constants)
# The objects that act at load time: 0x4b, 0x33, 0x47, 0x36 and 0x37.
InPackage = Data.define(:name)
Definition = Data.define(:name, :function)
Thunk = Data.define(:function)
LoadTimeCall = Data.define(:callee, :arguments)
LoadTimeEval = Data.define(:form)
# A reference to a remembered object whose contents are still being read.
Circular = Data.define(:index)
# What the slot of a numbered 0x37 holds in place of its value (see
# Numbering in the header).
Placeholder = Data.define(:index)
# One top-level item: its kind (:in_package, :call, :define, :funcall,
# :eval or :value) and offset; its object, which is the in-package object,
# the defined name, the evaluated form or the value; the function of a
# call or define; the callee and arguments of a funcall.
TopLevel = Data.define(:kind, :offset, :object, :function, :callee,
                       :arguments) do
  def initialize(kind:, offset:, object: nil, function: nil, callee: nil,
                 arguments: [])
    super
  end
end
# A value the interpreter could not determine.
Unknown = Data.define(:why)
# Values the tracer follows besides constants and fixnums: the constant
# vector a form's code indexes, the stack pointer, a symbol's function cell
# and the code address in it.
ConstantVector = Data.define
StackPointer = Data.define
FunctionCell = Data.define(:symbol)
CodeAddress = Data.define(:symbol)
# One call made by a top-level form: the callee (a symbol, or Unknown) and
# its arguments, an Array (Integer for an immediate fixnum, a decoded object
# for a constant) or Unknown when the argument count is not known.
Call = Data.define(:callee, :arguments)
Field = Data.define(:name, :first_bit, :width, :default, :values, :doc,
                    :offset)

# The elements of a 0x4e vector held as bytes (see [4] in the header),
# decoded one at a time as they are printed, so that printing part of a
# long vector costs only that part. The layout is :float (bits 32 or 64),
# :packed (bits 1, 2 or 4, from the top of each byte), :unsigned or
# :signed (bits over 4, in whole big-endian bytes). The reader has checked
# that data holds size elements.
class PackedElements
  include Enumerable

  attr_reader :size

  def initialize(data, size, layout, bits)
    @data = data
    @size = size
    @layout = layout
    @bits = bits
  end

  # The bytes size elements of this layout take.
  def self.bytesize(size, layout, bits)
    case layout
    when :float then size * bits / 8
    when :packed then ((size * bits) + 7) / 8
    else size * ((bits + 7) / 8)
    end
  end

  def each
    @size.times { |index| yield element(index) }
  end

  private

  def element(index)
    case @layout
    when :float then IeeeFloat.new(@bits, whole(index, @bits / 8))
    when :packed
      first = index * @bits
      (@data.getbyte(first / 8) >> (8 - @bits - (first % 8))) &
        ((1 << @bits) - 1)
    when :unsigned then whole(index, (@bits + 7) / 8)
    else
      value = whole(index, (@bits + 7) / 8)
      value >= 1 << (@bits - 1) ? value - (1 << @bits) : value
    end
  end

  # Element index as a big-endian number of size bytes.
  def whole(index, size)
    @data.byteslice(index * size, size).unpack1("H*").to_i(16)
  end
end

# How a decoded object of the wrong kind is described in a diagnostic.
def kind_of(object)
  case object
  when nil then "NIL"
  when true then "T"
  when Integer then "an integer"
  when LispFloat, IeeeFloat then "a float"
  when Ratio then "a ratio"
  when LispComplex then "a complex number"
  when String then "a string"
  when LispSymbol then "a symbol"
  when Package then "a package"
  when Character then "a character"
  when ByteSpec then "a byte specifier"
  when Array, DottedList then "a list"
  when SimpleVector, ByteVector, BitVector then "a vector"
  when Structure then "a structure"
  when ForeignPointer then "a foreign pointer"
  when Function then "a function"
  when Code then "a code block"
  when InPackage, Definition, Thunk, LoadTimeCall, LoadTimeEval
    "a load-time form"
  when Circular then "an object still being read"
  when Placeholder then "the placeholder of a load-time form"
  else "an object of another kind"
  end
end

# Whether object is a symbol to the loader: NIL and T are symbols.
def symbol?(object)
  object.nil? || object == true || object.is_a?(LispSymbol)
end

# Whether object is a number to the loader.
def number?(object)
  [Integer, LispFloat, Ratio, LispComplex].any? { |kind| object.is_a?(kind) }
end

# The elements of object if it is a proper list of at most max elements,
# else nil. A proper list is NIL, an Array, or a LIST* whose final cdr,
# through any further LIST*, is NIL or an Array: the compiler writes a
# list as LIST* whenever its tail is shared (faslout.lisp, the cons case
# of FASLOUT-DO-OUTPUT), so any list may come either way. The walk stops
# past max elements, so however long a shared tail is, a call costs at
# most max. Every test of a list's shape goes through this function.
def list_elements(object, max = MAX_LIST)
  elements = []
  while object.is_a?(DottedList)
    return nil if elements.size + object.items.size > max

    elements.concat(object.items)
    object = object.tail
  end
  return elements if object.nil?
  return nil unless object.is_a?(Array) && elements.size + object.size <= max

  elements.concat(object)
end

# Reads the object stream of one fasl file.
class FaslReader
  # The value of a remembered object's slot while its contents are read.
  PENDING = Object.new.freeze
  # What reading STOP returns.
  STOP = Object.new.freeze

  attr_reader :items

  def initialize(bytes)
    @bytes = bytes
    @pos = 0
    read_header
    @remembered = []
    @objects = 0
    @items = []
  end

  # Read the top-level objects up to STOP, then the trailer.
  def read_all
    loop do
      offset = @pos
      object = read_object(0)
      break if object.equal?(STOP)

      @items << top_level(object, offset)
    end
    read_trailer
    self
  end

  private

  # What follows STOP: a byte, TRAILER and a byte, of which the loader
  # checks only TRAILER, then NUL bytes up to the end of the file (see the
  # header). A further group or any other byte is refused.
  def read_trailer
    offset = @pos
    unless @bytes.byteslice(offset + 1, TRAILER.bytesize) == TRAILER
      raise FaslError, format("no END OF FASL DATA trailer after STOP, at 0x%x",
                              offset)
    end

    @pos += 1 + TRAILER.bytesize
    read_byte
    rest = @bytes.index(/[^\x00]/n, @pos)
    return if rest.nil?

    if @bytes.getbyte(rest) == HEADER_START
      raise FaslError, format("a further fasl group at 0x%x is not supported",
                              rest)
    end
    raise FaslError, format("data after the trailer at 0x%x", rest)
  end

  # Read the text header as the loader does, leaving @pos at the first
  # object: NUL bytes, the line FASL FILE:, lines up to one that begins
  # FASL version, then lines up to BINARY DATA FOLLOWS:, where the line
  # after SOURCES: or FEATURES: is data (see the header comment).
  def read_header
    @pos += 1 while @bytes.getbyte(@pos)&.zero?
    missing = "not a fasl file (no FASL FILE header)"
    unless @bytes.getbyte(@pos) == HEADER_START &&
           header_line(missing).casecmp?(HEADER_FIRST_LINE)
      raise FaslError, missing
    end

    missing = "no FASL version line"
    loop { break if header_line(missing).match?(HEADER_VERSION) }
    missing = "no BINARY DATA FOLLOWS line"
    loop do
      line = header_line(missing)
      return if line.casecmp?(HEADER_END)

      header_line(missing) if HEADER_DATA_LINES.any? { |l| line.casecmp?(l) }
    end
  end

  # One header line as the loader reads it (FASLIN-READ-STRING-LINE): the
  # bytes up to a newline, where a carriage return stands for the byte
  # after it. At the end of the data the header lacks what it was read
  # for, the diagnostic missing.
  def header_line(missing)
    line = +"".b
    loop do
      byte = @bytes.getbyte(@pos)
      byte = @bytes.getbyte(@pos += 1) if byte == CR
      raise FaslError, missing if byte.nil?

      @pos += 1
      return line if byte == LF

      line << byte
    end
  end

  # The top-level item of an object read at offset.
  def top_level(object, offset)
    case object
    when InPackage
      TopLevel.new(kind: :in_package, offset: offset, object: object.name)
    when Thunk
      TopLevel.new(kind: :call, offset: offset, function: object.function)
    when Definition
      TopLevel.new(kind: :define, offset: offset, object: object.name,
                   function: object.function)
    when LoadTimeCall
      TopLevel.new(kind: :funcall, offset: offset, callee: object.callee,
                   arguments: object.arguments)
    when LoadTimeEval
      TopLevel.new(kind: :eval, offset: offset, object: object.form)
    else TopLevel.new(kind: :value, offset: offset, object: object)
    end
  end

  def read_byte
    byte = @bytes.getbyte(@pos)
    raise FaslError, format("truncated at 0x%x", @pos) if byte.nil?

    @pos += 1
    byte
  end

  def read_bytes(count)
    if @pos + count > @bytes.bytesize
      raise FaslError, format("%d bytes at 0x%x run past the end", count, @pos)
    end

    chunk = @bytes.byteslice(@pos, count)
    @pos += count
    chunk
  end

  # An unsigned big-endian number of count bytes; 0 when count is 0.
  def read_unsigned(count)
    read_bytes(count).unpack1("H*").to_i(16)
  end

  # A length or count (see the header).
  def read_length
    first = read_byte
    size = LENGTH_PREFIXES[first]
    size.nil? ? first : read_unsigned(size)
  end

  # Read the opcode byte expected at this point, which no prefix may
  # precede.
  def expect(opcode)
    offset = @pos
    byte = read_byte
    return if byte == opcode

    raise FaslError, format("expected opcode 0x%02x at 0x%x, not 0x%02x",
                            opcode, offset, byte)
  end

  # The remembered object at index, or a Circular marker while its contents
  # are still being read: the reader builds no cycle, so no traversal of
  # what it returns can loop.
  def reference(index, offset)
    object = @remembered.fetch(index) do
      raise FaslError, format("reference %d at 0x%x precedes its object",
                              index, offset)
    end
    object.equal?(PENDING) ? Circular.new(index) : object
  end

  def count_object
    @objects += 1
    raise FaslError, "more than #{MAX_OBJECTS} objects" if
      @objects > MAX_OBJECTS
  end

  # Read count objects. A count larger than the objects MAX_OBJECTS leaves
  # is refused before anything is read, so no count from the file sizes an
  # array.
  def read_list(count, depth)
    raise FaslError, "more than #{MAX_OBJECTS} objects" if
      count > MAX_OBJECTS - @objects

    Array.new(count) { read_object(depth + 1) }
  end

  # One object, after the numbering prefixes before it, which set the state
  # its numbering follows (see Numbering in the header). Each prefix counts
  # as an object, so a run of them ends at MAX_OBJECTS.
  def read_object(depth)
    raise FaslError, format("nesting deeper than %d at 0x%x", MAX_DEPTH,
                            @pos) if depth > MAX_DEPTH

    state = :default
    loop do
      count_object
      offset = @pos
      opcode = read_byte
      case opcode
      when OP_MEMORIZE then state = :on
      when OP_DO_NOT_MEMORIZE then state = :off
      when OP_CONTENTS then state = :default
      when OP_REF_FIRST..OP_BIG_REF then return read_reference(opcode, offset)
      else return read_numbered(opcode, offset, depth, state)
      end
    end
  end

  # The object of opcode, numbered as its kind and the state decide. This
  # is the only code that adds to the remembered objects, so no object can
  # take two indexes. A numbered object takes its index before its
  # contents and is PENDING while they are read (see reference); a
  # numbered 0x37 then keeps a Placeholder, not its value (see Numbering).
  def read_numbered(opcode, offset, depth, state)
    default = NUMBERING.fetch(opcode) { refuse_opcode(opcode, offset) }
    numbered = case state
               when :on then default != :never
               when :off then false
               else default == :yes
               end
    return decode(opcode, offset, depth) unless numbered

    index = @remembered.size
    @remembered << PENDING
    object = decode(opcode, offset, depth)
    @remembered[index] = opcode == OP_EVAL ? Placeholder.new(index) : object
    object
  end

  # The object that a reference, opcode OP_REF_FIRST to OP_BIG_REF, names
  # (see References). A reference takes no index, whatever prefixes
  # precede it.
  def read_reference(opcode, offset)
    index = if opcode == OP_BIG_REF then FIRST_BIG_INDEX + read_big_index
            else read_byte + (256 * (OP_REF_LAST - opcode))
            end
    reference(index, offset)
  end

  # The index of an OP_BIG_REF reference, counted from FIRST_BIG_INDEX: two
  # bytes, unless they are an escape for a longer index (see References).
  def read_big_index
    index = read_unsigned(2)
    size = BIG_INDEX_ESCAPES[index]
    size.nil? ? index : read_unsigned(size)
  end

  def refuse_opcode(opcode, offset)
    if UNSUPPORTED.include?(opcode)
      raise FaslError, format("opcode 0x%02x at 0x%x is not supported",
                              opcode, offset)
    end
    raise FaslError, format("invalid opcode 0x%02x at 0x%x", opcode, offset)
  end

  # The object of a known opcode, read after the opcode byte at offset.
  def decode(opcode, offset, depth)
    case opcode
    when OP_NIL then nil
    when OP_T then true
    when OP_FIX0..OP_FIX_LAST then opcode - OP_FIX0
    when OP_FIXNUM_FIRST..OP_FIXNUM_LAST then read_fixnum(opcode)
    when OP_BIGNUM then read_magnitude("bignum", offset)
    when OP_NEGATIVE_BIGNUM then -read_magnitude("bignum", offset)
    when OP_FLOAT_NN..OP_FLOAT_PP then read_float(opcode, offset)
    when OP_RATIO then read_ratio(depth, offset)
    when OP_COMPLEX then read_complex(depth, offset)
    when OP_CHARACTER then Character.new(read_byte)
    when OP_BYTESPEC then ByteSpec.new(read_length, read_length)
    when OP_STRING1..OP_STRING7 then read_bytes(opcode - OP_STRING1 + 1)
    when OP_STRING then read_bytes(read_length)
    when OP_SYMBOL, OP_INHERITED then read_symbol(nil, offset)
    when OP_KEYWORD then read_symbol("", offset)
    when OP_UNINTERNED then read_symbol("#", offset)
    when OP_SYMBOL_LISP then read_symbol(LISP_PACKAGE, offset)
    when OP_SYMBOL_LCL then read_symbol("LUCID-COMMON-LISP", offset)
    when OP_SYMBOL_LRS then read_symbol("LUCID-RUNTIME-SUPPORT", offset)
    when OP_QUALIFIED, OP_SHADOWING then read_qualified_symbol(depth, offset)
    when OP_PACKAGE then Package.new(read_package_name(depth, offset))
    when OP_LIST1..OP_LIST9 then read_list(opcode - OP_LIST1 + 1, depth)
    when OP_LISTN then read_list(read_length, depth)
    when OP_DOTTED1..OP_DOTTED3
      read_dotted(opcode - OP_DOTTED1 + 1, depth, offset)
    when OP_DOTTEDN then read_dotted(read_length - 1, depth, offset)
    when OP_VECTOR then SimpleVector.new(read_list(read_length, depth))
    when OP_BIT_VECTOR then read_bit_vector
    when OP_BYTE_VECTOR then read_byte_vector(depth, offset)
    when OP_STRUCTURE then read_structure(depth, offset)
    when OP_FUNCTION then read_function(depth, offset)
    when OP_CODE then read_code(offset)
    when OP_FOREIGN then ForeignPointer.new(read_name("foreign name", offset))
    when OP_DEFINE then read_definition(depth, offset)
    when OP_CALL then Thunk.new(read_thunk(depth))
    when OP_FUNCALL then read_funcall(depth, offset)
    when OP_EVAL then LoadTimeEval.new(read_object(depth + 1))
    when OP_IN_PACKAGE then InPackage.new(read_object(depth + 1))
    when OP_STOP then read_stop(depth, offset)
    else raise format("NUMBERING lists opcode 0x%02x, which has no reader",
                      opcode)
    end
  end

  # STOP, which ends the stream at top level only.
  def read_stop(depth, offset)
    raise FaslError, format("end of data inside an object at 0x%x", offset) if
      depth.positive?

    STOP
  end

  # A name of at most MAX_NAME bytes: n and its bytes.
  def read_name(what, offset)
    length = read_length
    if length > MAX_NAME
      raise FaslError, format("%s of %d bytes at 0x%x is longer than %d", what,
                              length, offset, MAX_NAME)
    end

    read_bytes(length)
  end

  # A symbol of one of the symbol opcodes with a package of its own.
  def read_symbol(package, offset)
    LispSymbol.new(package, read_name("symbol name", offset))
  end

  # The text of a name given by an object: a string, the name of a symbol
  # or of a package, of at most MAX_NAME bytes, so a name never grows from
  # the objects it refers to.
  def name_of(object, what, offset)
    text = case object
           when String then object
           when LispSymbol, Package then object.name
           else
             raise FaslError, format("%s at 0x%x is %s, not a package or " \
                                     "its name", what, offset,
                                     kind_of(object))
           end
    if text.bytesize > MAX_NAME
      raise FaslError, format("%s of %d bytes at 0x%x is longer than %d",
                              what, text.bytesize, offset, MAX_NAME)
    end
    text
  end

  # A symbol given by a package object, the external flag and its name
  # (see [3] in the header).
  def read_qualified_symbol(depth, offset)
    package = name_of(read_object(depth + 1), "symbol package", offset)
    internal = read_byte.zero?
    LispSymbol.new(package, read_name("symbol name", offset), internal)
  end

  # A package's name, which must be a string.
  def read_package_name(depth, offset)
    name = read_object(depth + 1)
    unless name.is_a?(String)
      raise FaslError, format("package name at 0x%x is %s, not a string",
                              offset, kind_of(name))
    end
    name_of(name, "package name", offset)
  end

  # A fixnum given by its magnitude: 1, 2 or 3 bytes for the opcode pairs
  # from OP_FIXNUM_FIRST, the odd opcode of each pair positive.
  def read_fixnum(opcode)
    size = ((opcode - OP_FIXNUM_FIRST) / 2) + 1
    magnitude = read_unsigned(size)
    opcode.odd? ? magnitude : -magnitude
  end

  # A magnitude of at most MAX_BIGNUM bytes, so that printing a number
  # stays cheap however often it is referred to.
  def read_magnitude(what, offset)
    size = read_length
    if size > MAX_BIGNUM
      raise FaslError, format("%s of %d bytes at 0x%x is longer than %d",
                              what, size, offset, MAX_BIGNUM)
    end

    read_unsigned(size)
  end

  # A float (see Floats in the header).
  def read_float(opcode, offset)
    exponent = read_unsigned(2)
    significand = read_magnitude("float significand", offset)
    exponent = -exponent if [OP_FLOAT_NN, OP_FLOAT_PN].include?(opcode)
    LispFloat.new([OP_FLOAT_NN, OP_FLOAT_NP].include?(opcode), significand,
                  exponent)
  end

  # Two objects that must pass the test; what names them in a diagnostic,
  # kind what they must be.
  def read_pair(depth, offset, what, kind)
    Array.new(2) do
      part = read_object(depth + 1)
      unless yield part
        raise FaslError, format("%s part at 0x%x is %s, not %s", what, offset,
                                kind_of(part), kind)
      end
      part
    end
  end

  # A ratio, as given: the reader does not reduce it.
  def read_ratio(depth, offset)
    numerator, denominator =
      read_pair(depth, offset, "ratio", "an integer") { |p| p.is_a?(Integer) }
    raise FaslError, format("ratio at 0x%x has a zero denominator", offset) if
      denominator.zero?

    Ratio.new(numerator, denominator)
  end

  def read_complex(depth, offset)
    LispComplex.new(*read_pair(depth, offset, "complex", "a number") do |part|
      number?(part)
    end)
  end

  # A LIST* of count objects and a final cdr (FASLIN-N-LIST*). A count
  # below 1 makes no list to end with the cdr, so the reader refuses it.
  def read_dotted(count, depth, offset)
    raise FaslError, format("LIST* of no elements at 0x%x", offset) if
      count < 1

    items = read_list(count, depth)
    DottedList.new(items, read_object(depth + 1))
  end

  def read_bit_vector
    size = read_length
    BitVector.new(size, read_bytes((size + 7) / 8))
  end

  # A structure: its slot count n, its type, which must be a symbol, and n
  # slot values.
  def read_structure(depth, offset)
    count = read_length
    type = read_object(depth + 1)
    unless symbol?(type)
      raise FaslError, format("structure type at 0x%x is %s, not a symbol",
                              offset, kind_of(type))
    end
    Structure.new([type, *read_list(count, depth)])
  end

  # A specialized vector (see [4] in the header).
  def read_byte_vector(depth, offset)
    count = read_length
    type = read_object(depth + 1)
    layout, bits = element_layout(type, offset)
    elements =
      if layout == :objects then read_list(count, depth)
      else
        data = read_bytes(PackedElements.bytesize(count, layout, bits))
        PackedElements.new(data, count, layout, bits)
      end
    ByteVector.new(type, elements)
  end

  # How the elements of a 0x4e vector of the element type are given: a
  # layout of PackedElements and its bits, or :objects.
  def element_layout(type, offset)
    if type.is_a?(LispSymbol) && ELEMENT_TYPE_NAMES.include?(type.name)
      return named_type_layout(type, offset)
    end
    return [:objects, nil] if symbol?(type)

    integer_layout(type, offset)
  end

  # The layout of a type that the loader recognizes by its symbol: only the
  # LISP floats are decoded (see [4]).
  def named_type_layout(type, offset)
    if type.package == LISP_PACKAGE
      return [:float, 32] if type.name == "SINGLE-FLOAT"
      return [:float, 64] if type.name == "DOUBLE-FLOAT"
    end
    refuse_element_type(type, offset)
  end

  # The layout of (UNSIGNED-BYTE b) or (SIGNED-BYTE b).
  def integer_layout(type, offset)
    elements = list_elements(type)
    head, bits = elements if elements&.size == 2
    unless head.is_a?(LispSymbol) && head.package == LISP_PACKAGE &&
           %w[SIGNED-BYTE UNSIGNED-BYTE].include?(head.name) &&
           bits.is_a?(Integer) && bits.between?(1, MAX_ELEMENT_BITS)
      refuse_element_type(type, offset)
    end
    signed = head.name == "SIGNED-BYTE"
    return [signed ? :signed : :unsigned, bits] if bits > 4
    return [:packed, bits] if !signed && [1, 2, 4].include?(bits)
    if bits == 3
      raise FaslError, format("element type at 0x%x has 3 bits per element",
                              offset)
    end

    refuse_element_type(type, offset)
  end

  def refuse_element_type(type, offset)
    raise FaslError, format("element type at 0x%x is %s, which the reader " \
                            "does not decode", offset, show(type, false, 80))
  end

  # A function object: its object count, then that many objects, the first
  # its code (see [5] in the header).
  def read_function(depth, offset)
    count = read_length
    raise FaslError, format("function at 0x%x has %d objects", offset,
                            count) if count <= HEADER_ITEMS

    code, *objects = read_list(count, depth)
    unless code.is_a?(Code)
      raise FaslError, format("function at 0x%x begins with %s, not code",
                              offset, kind_of(code))
    end
    Function.new(offset, code, objects.first(HEADER_ITEMS),
                 objects.drop(HEADER_ITEMS))
  end

  # The function of a top-level thunk, its code given inline (see [5]).
  def read_thunk(depth)
    offset = @pos
    expect(OP_FUNCTION)
    count = read_length
    raise FaslError, format("function at 0x%x has %d objects", offset,
                            count) if count <= HEADER_ITEMS

    code_offset = @pos
    expect(OP_CODE)
    code = read_code(code_offset)
    objects = read_list(count - 1, depth)
    Function.new(offset, code, objects.first(HEADER_ITEMS),
                 objects.drop(HEADER_ITEMS))
  end

  # A code block: its length in halfwords, which must make whole
  # instructions, and the instruction words.
  def read_code(offset)
    halfwords = read_length
    if halfwords.odd?
      raise FaslError, format("code of %d halfwords at 0x%x is not whole " \
                              "instructions", halfwords, offset)
    end

    Code.new(read_bytes(2 * halfwords).unpack("N*"))
  end

  def read_definition(depth, offset)
    name = read_object(depth + 1)
    function = read_object(depth + 1)
    unless function.is_a?(Function)
      raise FaslError, format("defined function at 0x%x is %s, not a " \
                              "function", offset, kind_of(function))
    end
    Definition.new(name, function)
  end

  def read_funcall(depth, offset)
    callee = read_object(depth + 1)
    unless symbol?(callee)
      raise FaslError, format("funcall callee at 0x%x is %s, not a symbol",
                              offset, kind_of(callee))
    end
    LoadTimeCall.new(callee, read_list(read_length, depth))
  end
end

# One SPARC instruction word, split into its fields.
Instruction = Data.define(:word) do
  # The instruction format (SPARC calls this field op).
  def op
    word >> 30
  end

  def rd
    (word >> 25) & 31
  end

  def op2
    (word >> 22) & 7
  end

  def op3
    (word >> 19) & 0x3f
  end

  def rs1
    (word >> 14) & 31
  end

  def immediate?
    ((word >> 13) & 1) == 1
  end

  def rs2
    word & 31
  end

  def simm13
    value = word & 0x1fff
    value >= 0x1000 ? value - 0x2000 : value
  end
end

# Follows the register moves of a top-level form's code and records each
# call, as the header comment describes. Raises TraceError for code outside
# the modeled subset.
class CallTracer
  # Transfers of control the tracer refuses, by the kind transfer returns.
  REFUSED = {
    direct_call: "a direct call", branch: "a branch",
    unimplemented: "an unimplemented instruction",
    indirect_jump: "an indirect jump", trap_return: "a return from trap"
  }.freeze

  def initialize(function)
    @function = function
    @registers = Array.new(32) { |r| Unknown.new("initial %r#{r}") }
    @registers[REG_G0] = 0
    @registers[REG_G1] = nil          # Lucid keeps NIL in %g1 (inference)
    @registers[REG_SP] = StackPointer.new
    @registers[REG_I5] = ConstantVector.new
    @stack_argument = Unknown.new("no stack argument")
  end

  def calls
    words = @function.code.words
    result = []
    index = 0
    while index < words.size
      instruction = Instruction.new(words[index])
      kind = transfer(instruction)
      case kind
      when :none then execute(instruction, index)
      when :call
        callee = callee_of(instruction)
        delay_slot(words, index, :call)
        result << make_call(callee)
        index += 1
      when :return
        delay_slot(words, index, :return)
        return result
      else refuse(index, REFUSED.fetch(kind))
      end
      index += 1
    end
    result
  end

  private

  def refuse(index, what)
    raise TraceError, format("%s at +0x%x", what, 4 * index)
  end

  # What an instruction does to control flow: :none, one of the two
  # modeled transfers (:call, :return), or a key of REFUSED.
  def transfer(instruction)
    case instruction.op
    when FMT_CALL then :direct_call
    when FMT_BRANCH
      if instruction.op2 == OP2_SETHI then :none
      elsif OP2_BRANCHES.include?(instruction.op2) then :branch
      else :unimplemented
      end
    when FMT_ARITH then arithmetic_transfer(instruction)
    else :none
    end
  end

  def arithmetic_transfer(instruction)
    case instruction.op3
    when OP3_JMPL
      if instruction.rd == REG_O7 then :call
      elsif return?(instruction) then :return
      else :indirect_jump
      end
    when OP3_RETT then :trap_return
    else :none
    end
  end

  # "ret" or "retl": jmpl %i7 + 8 or %o7 + 8, writing %g0.
  def return?(instruction)
    instruction.rd == REG_G0 && instruction.immediate? &&
      instruction.simm13 == RETURN_OFFSET &&
      [REG_I7, REG_O7].include?(instruction.rs1)
  end

  # The instruction after a call or return runs before the transfer takes
  # effect. "save" there belongs to the call sequence and "restore" to the
  # return; neither changes the form's own registers.
  def delay_slot(words, index, kind)
    word = words[index + 1] or refuse(index, "a transfer without a delay slot")
    instruction = Instruction.new(word)
    refuse(index + 1, "a transfer in a delay slot") unless
      transfer(instruction) == :none
    return if instruction.op == FMT_ARITH &&
              instruction.op3 == (kind == :call ? OP3_SAVE : OP3_RESTORE)

    execute(instruction, index + 1)
  end

  def execute(instruction, index)
    case instruction.op
    when FMT_BRANCH
      unknown(instruction.rd, "sethi") if instruction.op2 == OP2_SETHI
    when FMT_ARITH then execute_arithmetic(instruction, index)
    when FMT_MEMORY then execute_memory(instruction, index)
    end
  end

  def execute_arithmetic(instruction, index)
    case instruction.op3
    when OP3_OR then trace_or(instruction)
    when OP3_SAVE, OP3_RESTORE then refuse(index, "a window change")
    when *OP3_NO_RESULT then nil
    else unknown(instruction.rd, format("op3 0x%02x", instruction.op3))
    end
  end

  def execute_memory(instruction, index)
    op3 = instruction.op3
    if OP3_INTEGER_LOADS.include?(op3)
      trace_load(instruction)
      unknown(instruction.rd | 1, "ldd") if OP3_DOUBLE_LOADS.include?(op3)
    elsif OP3_LOAD_STORES.include?(op3)
      trace_store(instruction)
      unknown(instruction.rd, "ldstub or swap")
    elsif STORE_SIZES.key?(op3) || OP3_ALTERNATE_STORES.include?(op3)
      trace_store(instruction)
    elsif !OP3_OTHER_LOADS.include?(op3)
      refuse(index, format("memory op3 0x%02x", op3))
    end
  end

  def unknown(register, why)
    @registers[register] = Unknown.new(why) unless register == REG_G0
  end

  def constant(displacement)
    index, remainder = (displacement - CONST_BASE).divmod(4)
    if remainder != 0 || index.negative? ||
       index >= @function.constants.size
      return Unknown.new(format("constant at offset 0x%x", displacement))
    end

    @function.constants[index]
  end

  # "or" with %g0 is the move and load-immediate idiom.
  def trace_or(instruction)
    return if instruction.rd == REG_G0

    rs1 = instruction.rs1
    rs2 = instruction.rs2
    @registers[instruction.rd] =
      if instruction.immediate? && rs1 == REG_G0
        fixnum_or_raw(instruction.simm13)
      elsif !instruction.immediate? && rs2 == REG_G0 then @registers[rs1]
      elsif !instruction.immediate? && rs1 == REG_G0 then @registers[rs2]
      else Unknown.new("computed value")
      end
  end

  def fixnum_or_raw(value)
    (value % 4).zero? ? value / 4 : Unknown.new("untagged #{value}")
  end

  # Loads of a constant from the constant vector, of a symbol's function
  # cell, and of the code address in a function cell are followed; any other
  # load is unknown.
  def trace_load(instruction)
    return if instruction.rd == REG_G0

    base = @registers[instruction.rs1]
    offset = instruction.immediate? ? instruction.simm13 : nil
    @registers[instruction.rd] =
      if offset && instruction.op3 == OP3_LD && base.is_a?(ConstantVector)
        constant(offset)
      elsif offset == SYMBOL_FUNCTION && base.is_a?(LispSymbol)
        FunctionCell.new(base)
      elsif offset == CELL_CODE && base.is_a?(FunctionCell)
        CodeAddress.new(base.symbol)
      else Unknown.new("memory")
      end
  end

  # A word store of an integer register exactly at the stack slot sets the
  # sixth argument; any other store that may write a byte of the slot makes
  # it unknown.
  def trace_store(instruction)
    if instruction.op3 == OP3_ST &&
       stack_offset(instruction) == STACK_ARG_OFFSET
      @stack_argument = @registers[instruction.rd]
    elsif may_write_slot?(instruction)
      @stack_argument = Unknown.new("stack slot overwritten")
    end
  end

  # The offset from the stack pointer a memory instruction addresses, or nil
  # when its address is not a known offset from the stack pointer.
  def stack_offset(instruction)
    return nil unless instruction.immediate? &&
                      @registers[instruction.rs1].is_a?(StackPointer)

    instruction.simm13
  end

  # Only a store of known size at a known offset from the stack pointer can
  # be shown to miss the slot.
  def may_write_slot?(instruction)
    size = STORE_SIZES[instruction.op3]
    offset = stack_offset(instruction)
    return true if size.nil? || offset.nil?

    offset < STACK_ARG_OFFSET + 4 && STACK_ARG_OFFSET < offset + size
  end

  def callee_of(instruction)
    target = @registers[instruction.rs1]
    if instruction.immediate? && instruction.simm13 == CODE_ENTRY &&
       target.is_a?(CodeAddress)
      return target.symbol
    end

    Unknown.new(format("call through %%r%d", instruction.rs1))
  end

  # The call's arguments, then the registers a callee may change.
  def make_call(callee)
    count = @registers[REG_G4]
    arguments =
      if count.is_a?(Integer) && count.between?(0, MAX_ARGUMENTS)
        in_registers = [count, REGISTER_ARGUMENTS].min
        list = (REG_O0...REG_O0 + in_registers).map { |r| @registers[r] }
        list << @stack_argument if count > REGISTER_ARGUMENTS
        list << Unknown.new("argument beyond the sixth") while list.size < count
        list
      else
        Unknown.new("argument count")
      end
    CALL_CLOBBERED.each { |r| @registers[r] = Unknown.new("after a call") }
    @stack_argument = Unknown.new("no stack argument")
    Call.new(callee, arguments)
  end
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

def read_fasl(path)
  bytes = File.open(path, "rb") { |f| f.read(MAX_FILE + 1) } || "".b
  raise FaslError, "larger than #{MAX_FILE} bytes" if
    bytes.bytesize > MAX_FILE

  FaslReader.new(bytes).read_all
rescue SystemCallError => e
  raise FaslError, strerror(e)
end

# The bytes emit has written to standard output.
module Output
  @written = 0

  # Count size more bytes, refusing the file once they pass MAX_OUTPUT.
  def self.count(size)
    @written += size
    raise FaslError, "output larger than #{MAX_OUTPUT} bytes" if
      @written > MAX_OUTPUT
  end
end

# Standard output or standard error could not be written.
class OutputError < StandardError
end

# The reason a write failed, from its system error or IOError.
def write_failure(error)
  error.is_a?(SystemCallError) ? strerror(error) : error.message
end

# Write one line. Every line the tool writes goes through here: any byte
# outside printable ASCII becomes "?", so nothing from the file reaches the
# terminal as a control sequence even if a caller forgets show, and
# standard output ends at MAX_OUTPUT bytes. A failed write raises
# OutputError.
def emit(io, line)
  text = line.b.gsub(/[^\x20-\x7e]/n, "?")
  Output.count(text.bytesize + 1) if io.equal?($stdout)
  io.write(text, "\n")
rescue SystemCallError, IOError => e
  raise OutputError, write_failure(e)
end

# Write out what standard output holds buffered, so that a failure is
# reported as OutputError rather than lost at exit.
def flush_output
  $stdout.flush
rescue SystemCallError, IOError => e
  raise OutputError, write_failure(e)
end

# Text from the file as printable ASCII with runs of other bytes collapsed
# to one space, cut to limit characters when a limit is given.
def printable(text, limit)
  clean = text.b.gsub(/[^\x20-\x7e]/n, " ").squeeze(" ").strip
  limit && clean.size > limit ? "#{clean[0, limit]}..." : clean
end

# The double-float that is m x 2^e exactly, or nil when there is none: m
# must fit the 53 bits of a double's significand once its trailing zero
# bits move into e, and the value must lie between the smallest
# subnormal, 2^-1074, and 2^1024. Math.ldexp is then exact.
def exact_double(m, e)
  return 0.0 if m.zero?

  zeros = (m & -m).bit_length - 1
  m >>= zeros
  e += zeros
  return nil if m.bit_length > 53 || e < -1074 || e + m.bit_length > 1024

  Math.ldexp(m.to_f, e)
end

# A float of opcodes 0x0f-0x12 (see Floats in the header).
def lisp_float_text(float)
  value = exact_double(float.significand, float.exponent)
  return (float.negative ? -value : value).to_s if value

  format("#<float %s%d*2^%d>", float.negative ? "-" : "", float.significand,
         float.exponent)
end

# A float of a 0x4e vector: the shortest decimal that reads back as the
# same IEEE value of its width, or its bits for an infinity or NaN.
def ieee_float_text(float)
  if float.width == 32
    value = [float.bits].pack("N").unpack1("g")
    return format("#<single-float 0x%08x>", float.bits) unless value.finite?

    shortest_single(value, float.bits)
  else
    value = [float.bits].pack("Q>").unpack1("G")
    return format("#<double-float 0x%016x>", float.bits) unless value.finite?

    value.to_s
  end
end

# The shortest decimal, of 1 to 9 digits, that reads back as the
# single-float of these bits, in the form Ruby prints a Float. Nine
# digits always suffice for a single-float.
def shortest_single(value, bits)
  (1..9).each do |digits|
    decimal = Float(format("%.#{digits}g", value))
    return decimal.to_s if [decimal].pack("g").unpack1("N") == bits
  end
  raise format("no decimal reads back as single-float 0x%08x", bits)
end

# The final cdr of a LIST* that is neither a list nor NIL, printed after
# a dot.
DotTail = Data.define(:tail)

# Formats decoded objects as text: everything the commands print from the
# file is made here, and strings in it by printable. One instance makes
# one line, from one or more calls; a file can refer to one shared list
# many times from another, so the line has a budget, SHOW_LIMIT unless
# the caller gives a smaller one. Every fragment of the line (bracket,
# separator, atom and the "..." that stands for what is left out) passes
# through put, which charges it its length and at least one. Every loop
# over objects stops at the first object it meets once the budget is
# spent, printing "..." for the rest, and a list nested more than
# SHOW_DEPTH levels prints as "...". The text of an atom made from the
# file's text costs that text's length to make, so it is made once per
# object and run and kept in FILE_TEXTS. So a line is at most the budget
# plus its last atom and the brackets left to close, and the work of
# making it is proportional to its budget, since every object visited is
# charged and no list is copied to print it; making the texts of atoms
# costs at most the file's size over the whole run.
class ObjectText
  # The printed text of strings, symbols, packages, foreign pointers, bit
  # vectors and floats, by the docs flag and then by the identity of the
  # object, which is the same object for every reference to it.
  FILE_TEXTS = { true => {}.compare_by_identity,
                 false => {}.compare_by_identity }.freeze

  def initialize(docs, budget = SHOW_LIMIT)
    @docs = docs
    @left = budget
    @out = nil
  end

  # The text of object.
  def text(object)
    collect { write(object, 0) }
  end

  # The text of objects, separated by spaces.
  def sequence(objects)
    collect { write_each(objects, " ") { |object| write(object, 0) } }
  end

  # The text of a field's value list, given as its entries. Each entry is
  # (code name [documentation]) and prints as code=name; the code may be a
  # list of codes (LIT-VERT's subfield summaries), printed joined by
  # commas, while a code of NIL prints as itself. An entry of another
  # shape prints as itself.
  def value_list(values)
    collect do
      write_each(values, " ") do |entry|
        parts = list_elements(entry)
        if parts && parts.size >= 2
          code, name = parts
          codes = code.nil? ? [code] : list_elements(code) || [code]
          write_each(codes, ",") { |c| write(c, 0) }
          put("=")
          write(name, 0)
        else
          write(entry, 0)
        end
      end
    end
  end

  private

  # What the block puts, as a string.
  def collect
    @out = +""
    yield
    @out
  end

  def put(fragment)
    @left -= [fragment.size, 1].max
    @out << fragment
  end

  def write(object, depth)
    if depth > SHOW_DEPTH || @left <= 0
      put("...")
      return
    end

    case object
    when Array then enclose("(", object, ")", depth)
    when DottedList then enclose("(", dotted_elements(object), ")", depth)
    when SimpleVector then enclose("#(", object.items, ")", depth)
    when Structure then enclose("#S(", object.items, ")", depth)
    when LispComplex
      enclose("#C(", [object.real, object.imaginary], ")", depth)
    when ByteVector
      enclose("#<vector ", with_first(object.type, object.elements), ">",
              depth)
    when LoadTimeCall
      enclose("#,(", with_first(object.callee, object.arguments), ")", depth)
    when LoadTimeEval then prefixed("#,", object.form, depth)
    when DotTail then prefixed(". ", object.tail, depth)
    when InPackage then label("#<in-package ", object.name, depth)
    when Definition then label("#<define ", object.name, depth)
    when FunctionCell then label("#<function-cell ", object.symbol, depth)
    when CodeAddress then label("#<code-address ", object.symbol, depth)
    else put(atom(object))
    end
  end

  # The objects between open and close, one level below depth.
  def enclose(open, objects, close, depth)
    put(open)
    write_each(objects, " ") { |object| write(object, depth + 1) }
    put(close)
  end

  # An object after a label, in angle brackets.
  def label(text, object, depth)
    put(text)
    write(object, depth)
    put(">")
  end

  # An object after a prefix.
  def prefixed(text, object, depth)
    put(text)
    write(object, depth)
  end

  # The object first, then each of rest, copying none of them.
  def with_first(first, rest)
    Enumerator.new do |out|
      out << first
      rest.each { |object| out << object }
    end
  end

  # The elements of a LIST* as Lisp prints them, in one pair of brackets:
  # its objects, then those of its final cdr while that is a LIST*, then
  # those of a final list, nothing for NIL, and a DotTail for any other
  # final cdr. The chain is finite, as the reader builds no cycle.
  def dotted_elements(list)
    Enumerator.new do |out|
      tail = list
      while tail.is_a?(DottedList)
        tail.items.each { |object| out << object }
        tail = tail.tail
      end
      if tail.is_a?(Array) then tail.each { |object| out << object }
      elsif !tail.nil? then out << DotTail.new(tail)
      end
    end
  end

  # Yield each object, the objects separated by separator, until the
  # budget is spent; then one "..." stands for the rest.
  def write_each(objects, separator)
    objects.each_with_index do |object, index|
      put(separator) if index.positive?
      if @left <= 0
        put("...")
        break
      end
      yield object
    end
  end

  def atom(object)
    case object
    when String, LispSymbol, Package, ForeignPointer, BitVector, LispFloat
      FILE_TEXTS.fetch(@docs)[object] ||= file_text(object)
    when nil then "NIL"
    when true then "T"
    when Function then format("#<function at 0x%x>", object.offset)
    when Thunk then format("#<call at 0x%x>", object.function.offset)
    when Code then format("#<code of %d bytes>", object.bytesize)
    when ByteSpec then "(byte #{object.size} #{object.position})"
    when Character then character_text(object.code)
    when Circular then format("#<circular %d>", object.index)
    when Placeholder then format("#<placeholder %d>", object.index)
    when Integer then object.to_s
    when Ratio then "#{object.numerator}/#{object.denominator}"
    when IeeeFloat then ieee_float_text(object)
    when ConstantVector then "#<constant-vector>"
    when StackPointer then "#<stack-pointer>"
    when Unknown then "?"
    else "#<#{object.class}>"
    end
  end

  # The text of an atom whose making costs up to the size of its text in
  # the file, made once per object (see FILE_TEXTS).
  def file_text(object)
    case object
    when String then "\"#{printable(object, @docs ? nil : DOC_SHOWN)}\""
    when Package then "#<package #{printable(object.name, nil)}>"
    when ForeignPointer
      "#<foreign-pointer #{printable(object.name, nil)}>"
    when BitVector then bit_vector_text(object)
    when LispFloat then lisp_float_text(object)
    else printable(object.to_s, nil)
    end
  end

  # A bit vector as #* and its bits, the first SHOW_LIMIT of them.
  def bit_vector_text(vector)
    shown = [vector.size, SHOW_LIMIT].min
    bits = vector.data.byteslice(0, (shown + 7) / 8).unpack1("B*")[0, shown]
    "#*#{bits}#{shown < vector.size ? '...' : ''}"
  end

  def character_text(code)
    return "#\\#{code.chr}" if code.between?(0x21, 0x7e)

    format("#<char 0x%02x>", code)
  end
end

# The text of one object, for a line that prints no other object from the
# file: a diagnostic, or the default column of a field, which gives a
# small budget.
def show(object, docs, budget = SHOW_LIMIT)
  ObjectText.new(docs, budget).text(object)
end

def cmd_objects(items, docs)
  items.each do |item|
    line = ObjectText.new(docs)
    case item.kind
    when :in_package
      emit($stdout, format("%06x in-package %s", item.offset,
                           line.text(item.object)))
    when :call, :define
      label = item.kind == :define ? "define #{line.text(item.object)}" : "call"
      emit($stdout, format("%06x %s, %d code bytes: %s", item.offset, label,
                           item.function.code.bytesize,
                           line.sequence(item.function.constants)))
    when :funcall
      parts = [line.text(item.callee)]
      parts << line.sequence(item.arguments) unless item.arguments.empty?
      emit($stdout, format("%06x funcall (%s)", item.offset, parts.join(" ")))
    when :eval, :value
      emit($stdout, format("%06x %s %s", item.offset, item.kind,
                           line.text(item.object)))
    end
  end
end

# The calls a top-level form makes: for a call form, those its code makes
# as the tracer follows them (TraceError if it cannot); for a funcall, its
# one call; for a form evaluated at load time, a TraceError, since the
# reader cannot tell what evaluating it calls; for any other item, none.
def calls_of(item)
  case item.kind
  when :call then CallTracer.new(item.function).calls
  when :funcall then [Call.new(item.callee, item.arguments)]
  when :eval then raise TraceError, "a form evaluated at load time"
  else []
  end
end

def cmd_calls(items, docs)
  items.each do |item|
    begin
      calls = calls_of(item)
    rescue TraceError => e
      emit($stdout, format("%06x not traced: %s", item.offset, e.message))
      next
    end
    calls.each do |call|
      line = ObjectText.new(docs)
      callee = line.text(call.callee)
      arguments = call.arguments
      text = arguments.is_a?(Array) ? line.sequence(arguments) : "?..."
      emit($stdout, format("%06x (%s %s)", item.offset, callee, text))
    end
  end
end

# Evaluate a field's first bit: an immediate, or a constant (+ a b ...).
def first_bit_of(value)
  return value if value.is_a?(Integer)

  terms = list_elements(value, MAX_SUM_TERMS)
  if terms && terms.size >= 2 && terms.first.is_a?(LispSymbol) &&
     terms.first.name == "+" && terms.drop(1).all?(Integer)
    return terms.drop(1).sum
  end
  raise FaslError, "unrecognized field position #{show(value, false)}"
end

# A Field from one DEFUC-FIELD-1 call, or a diagnostic if any argument is
# not of the expected kind: a symbol name, a first bit and width that fit
# a 128-bit word, a string or NIL documentation, a list or NIL value list.
def field_from_call(call, offset)
  arguments = call.arguments
  unless arguments.is_a?(Array) && arguments.size == FIELD_ARGUMENTS
    raise FaslError, format("%s call at 0x%x does not have %d known " \
                            "arguments", FIELD_DEFINER, offset,
                            FIELD_ARGUMENTS)
  end

  name, first, width, default, doc, values = arguments
  first = first_bit_of(first)
  entries = list_elements(values)
  problem =
    if !name.is_a?(LispSymbol) then "a name that is not a symbol"
    elsif !width.is_a?(Integer) || !width.between?(1, MAX_FIELD_WIDTH)
      "width #{show(width, false)}"
    elsif !first.between?(0, WORD_BITS - 1) || first + width > WORD_BITS
      "bits #{first}..#{first + width - 1}"
    elsif !(doc.nil? || doc.is_a?(String)) then "documentation not a string"
    elsif entries.nil?
      "value list not a list of at most #{MAX_LIST} entries"
    end
  raise FaslError, format("%s call at 0x%x has %s", FIELD_DEFINER, offset,
                          problem) if problem

  Field.new(name.to_s, first, width, default, entries, doc || "", offset)
end

def field_definer?(object)
  object.is_a?(LispSymbol) && object.name == FIELD_DEFINER
end

# The objects a top-level form names: the constants of a call form's
# function, the callee and arguments of a funcall, or the elements of a
# list evaluated at load time.
def named_objects(item)
  case item.kind
  when :call then item.function.constants
  when :funcall then [item.callee, *item.arguments]
  when :eval then form_elements(item)
  else []
  end
end

# The elements of a form evaluated at load time, or the form alone if it
# is an atom. A form that is not a proper list of at most MAX_LIST
# elements is refused: the reader cannot tell whether it names
# DEFUC-FIELD-1, and "fields" skips no form silently.
def form_elements(item)
  form = item.object
  return [form] unless form.is_a?(Array) || form.is_a?(DottedList)

  elements = list_elements(form)
  return elements if elements

  raise FaslError, format("form evaluated at load time at 0x%x is not a " \
                          "list of at most %d elements", item.offset,
                          MAX_LIST)
end

# The top-level forms that name DEFUC-FIELD-1.
def field_forms(items)
  items.select { |item| named_objects(item).any? { |o| field_definer?(o) } }
end

# The one field a form that names DEFUC-FIELD-1 defines. The form must be
# traced, call DEFUC-FIELD-1 exactly once and make no call whose callee is
# unknown; otherwise the file is refused, so no definition is skipped.
def field_of_form(item)
  calls = begin
    calls_of(item)
  rescue TraceError => e
    raise FaslError, format("form at 0x%x names %s but is not traced: %s",
                            item.offset, FIELD_DEFINER, e.message)
  end
  definers = calls.select { |c| field_definer?(c.callee) }
  unknown = calls.count { |c| c.callee.is_a?(Unknown) }
  unless definers.size == 1 && unknown.zero?
    raise FaslError, format("form at 0x%x names %s but makes %d calls to " \
                            "it and %d to an unknown callee", item.offset,
                            FIELD_DEFINER, definers.size, unknown)
  end
  field_from_call(definers.first, item.offset)
end

def plural(count, noun)
  "#{count} #{noun}#{count == 1 ? '' : 's'}"
end

def cmd_fields(items, docs)
  forms = field_forms(items)
  fields = forms.map { |item| field_of_form(item) }
  emit($stdout, "OFFSET  FIRST WIDTH WORD BITS   DEFAULT  NAME / VALUES")
  fields.each do |f|
    word, low = f.first_bit.divmod(32)
    bits = f.width == 1 ? low.to_s : "#{low + f.width - 1}:#{low}"
    default = show(f.default, false, DEFAULT_SHOWN)[0, DEFAULT_SHOWN]
    emit($stdout, format("%06x  %5d %5d %4d %-6s %-8s %s", f.offset,
                         f.first_bit, f.width, word, bits, default,
                         printable(f.name, nil)))
    emit($stdout, "        values: " \
                  "#{ObjectText.new(false).value_list(f.values)}") unless
      f.values.empty?
    emit($stdout, "        doc: #{printable(f.doc, nil)}") if
      docs && !f.doc.empty?
  end
  emit($stdout, "#{plural(fields.size, 'field')} from " \
                "#{plural(forms.size, 'form')} naming #{FIELD_DEFINER}")
end

# The check of one file's numbering (see the header): the line printed
# for it, whether the reader refused it, the definitions read and those
# not naming their symbol.
FileCheck = Data.define(:line, :refused, :definitions, :misnamed)

def check_file(path)
  defines = read_fasl(path).items.select { |item| item.kind == :define }
  wrong = defines.reject do |item|
    item.object.equal?(item.function.header[0])
  end
  count = plural(defines.size, "definition")
  line = if wrong.empty? then "#{path}: ok, #{count}"
         else format("%s: %s, %d not naming its symbol, the first at 0x%x",
                     path, count, wrong.size, wrong.first.offset)
         end
  FileCheck.new(line, false, defines.size, wrong.size)
rescue FaslError => e
  FileCheck.new("#{path}: refused: #{e.message}", true, 0, 0)
end

# Check each file's numbering: a line for each, then a summary. Returns
# the exit status: 1 if a definition does not name its symbol, else 2 if
# the reader refused a file, else 0.
def cmd_check(paths)
  checks = paths.map do |path|
    check_file(path).tap { |check| emit($stdout, check.line) }
  end
  refused = checks.count(&:refused)
  definitions = checks.sum(&:definitions)
  misnamed = checks.sum(&:misnamed)
  emit($stdout, "#{plural(paths.size, 'file')}, #{refused} refused; " \
                "#{plural(definitions, 'definition')} in the files read, " \
                "#{misnamed} not naming its symbol")
  if misnamed.positive? then EXIT_MISNAMED
  elsif refused.positive? then EXIT_REFUSED
  else 0
  end
end

COMMANDS = {
  "calls" => method(:cmd_calls),
  "fields" => method(:cmd_fields),
  "objects" => method(:cmd_objects)
}.freeze

# The header comment of this file, without its comment marks: the comment
# lines after the shebang, the SPDX line and the bare "#" below them.
def usage
  lines = File.foreach(__FILE__).drop_while do |line|
    line.start_with?("#!", "# SPDX-") || line.chomp == "#"
  end
  lines.take_while { |line| line.start_with?("#") }
       .map { |line| line.sub(/\A# ?/, "").chomp }
end

# Run one of COMMANDS on the file at path. Returns the exit status.
def run_command(command, path, docs)
  COMMANDS[command].call(read_fasl(path).items, docs)
  0
rescue FaslError => e
  emit($stderr, "lfasl.rb: #{path}: #{e.message}")
  EXIT_REFUSED
end

# Run the command argv names. A file the reader refuses and output that
# cannot be written end with a diagnostic and EXIT_REFUSED; any other
# error is a bug, reported in one line with EXIT_BUG.
def main(argv)
  docs = argv.delete("-d") ? true : false
  command, *paths = argv
  status =
    if command == "check" && !paths.empty? then cmd_check(paths)
    elsif COMMANDS.key?(command) && paths.size == 1
      run_command(command, paths.first, docs)
    else
      usage.each { |line| emit($stderr, line) }
      EXIT_REFUSED
    end
  flush_output
  status
rescue FaslError => e # the output cap, in check
  emit($stderr, "lfasl.rb: #{e.message}")
  EXIT_REFUSED
rescue OutputError => e
  begin
    emit($stderr, "lfasl.rb: cannot write the output: #{e.message}")
  rescue OutputError
    nil # standard error cannot be written either
  end
  EXIT_REFUSED
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  emit($stderr, "lfasl.rb: unexpected #{e.class}: #{first_line}")
  EXIT_BUG
end

# A reader that closes the pipe early, such as head, ends this process as
# it would end cat, rather than raising an error reported as a bug.
Signal.trap("PIPE", "SYSTEM_DEFAULT")
exit main(ARGV)

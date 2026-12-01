#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Inspect a SunOS SPARC ZMAGIC a.out executable as data.
#
# Usage:
#
#   aout.rb header FILE           print the exec header and segment layout
#   aout.rb stabs FILE            count stabs debugging entries
#   aout.rb symbols FILE OUT      write the symbol list SetupSunAout.java reads
#   aout.rb pic FILE OUT          write the PIC fixups PatchSunPic.java applies
#   aout.rb got FILE              print the global offset table range
#
# The file is untrusted. Its size is capped, every read is bounds-checked,
# names and output are length-capped, and a malformed file produces a
# diagnostic. Nothing in the file is executed. Output files are created
# exclusively, so an existing file (such as the input) is never overwritten,
# and begin with the input's SHA-256 so the Ghidra scripts can check that
# they belong to the program being analyzed.
#
# Layout: in a SunOS ZMAGIC file the 32-byte header is part of the text
# segment. File offset 0 is loaded at address 0x2000, and the data segment
# follows the text segment both in the file and in memory. The symbol table
# follows the data segment (there are no relocations in an executable), and
# the string table, whose first word is its own size, follows the symbols.
#
# Position-independent code: functions compiled with -pic or -PIC compute
# their global offset table (GOT) pointer in a register (normally %l7) with
#
#   call .+8 ; sethi %hi(X), rd ; ... ; or rd, %lo(X), rd ; ... ; add rd, %o7, rd
#
# so the pointer is X plus the address of the call. GOT entries are then
# loaded as "ld [rd + offset]", with the offset either an immediate (-pic) or
# a register built by sethi/or (-PIC). Switch statements in PIC code compute
# the address of their jump table with the same instruction sequence. The
# linker records where the GOT is; see find_got.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "aout.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 1
end

require "digest"

MAX_FILE = 64 << 20         # far above the largest tool (about 1 MB)
MAX_OUTPUT = 64 << 20       # bounds what a crafted symbol table can produce

TEXT_BASE = 0x2000
HEADER_SIZE = 32
ZMAGIC = 0o413
M_SPARC = 3
NLIST_SIZE = 12
NAME_MAX = 1024

# Symbol types (n_type).
N_STAB_MASK = 0xe0
N_TYPE_MASK = 0x1e
N_TEXT, N_DATA, N_BSS = 0x04, 0x06, 0x08
N_FUN, N_SLINE = 0x24, 0x44
GOT_SYMBOL = "__GLOBAL_OFFSET_TABLE_"

# Dynamic-linking structures at the start of data (SunOS version 3, the
# layout of NetBSD's link_aout.h): byte offsets of _dynamic.d_un, and of
# sdt_got and sdt_plt in the 14-word section dispatch table.
DYNAMIC_VERSION_SUN = 3
DYNAMIC_SDT = 8
SDT_GOT, SDT_PLT, SDT_SIZE = 12, 16, 56

# SPARC instruction formats and opcodes used below (SPARC V8 manual).
OP_FORMAT2, OP_CALL, OP_ARITH, OP_MEMORY = 0, 1, 2, 3
OP2_BICC, OP2_SETHI, OP2_FBFCC, OP2_CBCCC = 2, 4, 6, 7
OP3_ADD, OP3_OR = 0x00, 0x02
# 0x30-0x33 are the wr instructions; 0x34-0x37 are floating-point and
# coprocessor operations.
OP3_WR_FIRST, OP3_CPOP_LAST = 0x30, 0x37
OP3_JMPL, OP3_RETT, OP3_TICC = 0x38, 0x39, 0x3a
OP3_SAVE, OP3_RESTORE = 0x3c, 0x3d
OP3_LDD = 0x03
CALL_DOT_PLUS_8 = 0x40000002
O7 = 15

# How far after a "call .+8", in instructions, the closing "add" may appear.
PROLOGUE_WINDOW = 32

class AoutError < StandardError
end

# name is nil when name_error says why: "index", "unterminated" or "long".
SymbolEntry = Data.define(:n_type, :value, :name, :name_error)
Insn = Data.define(:op, :rd, :op2, :op3, :rs1, :i, :simm13, :rs2, :imm22,
                   :annul)
# Offsets are into the file; value is what the sequence computes (the GOT
# pointer, or a jump table's address for a switch statement).
Prologue = Data.define(:call_offset, :or_offset, :add_offset, :register,
                       :value)
# Loaded addresses; end_address is exclusive and pointer lies in
# [start, end_address).
Got = Data.define(:start, :end_address, :pointer)

# Split a SPARC instruction word into its fields (simm13 sign-extended).
def decode(word)
  simm13 = word & 0x1fff
  simm13 -= 0x2000 if (simm13 & 0x1000) != 0
  Insn.new(op: word >> 30, rd: (word >> 25) & 31, op2: (word >> 22) & 7,
           op3: (word >> 19) & 0x3f, rs1: (word >> 14) & 31,
           i: (word >> 13) & 1, simm13: simm13, rs2: word & 31,
           imm22: word & 0x3fffff, annul: (word >> 29) & 1)
end

def branch?(insn)
  insn.op == OP_FORMAT2 && [OP2_BICC, OP2_FBFCC, OP2_CBCCC].include?(insn.op2)
end

# Calls, branches, jumps, traps and register-window changes.
def control_transfer?(insn)
  return true if insn.op == OP_CALL || branch?(insn)

  insn.op == OP_ARITH &&
    [OP3_JMPL, OP3_RETT, OP3_TICC, OP3_SAVE, OP3_RESTORE].include?(insn.op3)
end

# Integer registers an instruction writes (%g0 excluded).
def registers_written(insn)
  case insn.op
  when OP_CALL
    written = [O7]
  when OP_FORMAT2
    written = insn.op2 == OP2_SETHI ? [insn.rd] : []
  when OP_ARITH
    # wr, ticc and floating-point or coprocessor operations write no
    # integer register.
    no_rd = (OP3_WR_FIRST..OP3_CPOP_LAST).cover?(insn.op3) ||
            insn.op3 == OP3_TICC
    written = no_rd ? [] : [insn.rd]
  else
    # Integer memory operations are op3 0x00-0x1f; within each group of
    # sixteen, 4-7 are stores and the rest write rd (ldd writes a pair).
    integer = insn.op3 < 0x20
    store = (4..7).cover?(insn.op3 & 0x0f)
    written = integer && !store ? [insn.rd] : []
    written << (insn.rd + 1) if integer && (insn.op3 & 0x0f) == OP3_LDD
  end
  written - [0]
end

# A symbol name as the symbol list shows it: each byte outside 0x21-0x7e
# (printable ASCII other than space) becomes "?". SetupSunAout.java reads
# one symbol per line and splits it with split(" ", 3), so a name must
# hold no space or line break; this mapping makes that true for every
# name, and keeps terminal controls out of the list and Ghidra's labels.
def printable_name(raw)
  raw.b.gsub(/[^\x21-\x7e]/n, "?")
end

# A parsed ZMAGIC executable with bounds-checked accessors.
class Aout
  attr_reader :sha256, :text_size, :data_size, :bss_size, :symtab_size,
              :entry, :image_size

  def initialize(file_bytes)
    @file_bytes = file_bytes
    @sha256 = Digest::SHA256.hexdigest(file_bytes)
    raise AoutError, "file shorter than an a.out header" if
      file_bytes.bytesize < HEADER_SIZE

    machtype, magic = file_bytes.unpack("xCn")
    unless magic == ZMAGIC && machtype == M_SPARC
      raise AoutError, format("not a SPARC ZMAGIC executable " \
                              "(machtype %d, magic 0%o)", machtype, magic)
    end
    @text_size, @data_size, @bss_size, @symtab_size, @entry, trsize, drsize =
      file_bytes.unpack("N7", offset: 4)
    @image_size = @text_size + @data_size
    if @text_size < HEADER_SIZE || @image_size > file_bytes.bytesize
      raise AoutError, "text and data segments do not fit the file"
    end
    unless (@symtab_size % NLIST_SIZE).zero?
      raise AoutError, "symbol table size is not a multiple of #{NLIST_SIZE}"
    end

    @symtab_offset = @image_size + trsize + drsize
    @strtab_offset = @symtab_offset + @symtab_size
    if @strtab_offset > file_bytes.bytesize
      raise AoutError, "symbol table extends past end of file"
    end

    @strtab_size = 0
    return unless @strtab_offset + 4 <= file_bytes.bytesize

    @strtab_size = file_bytes.unpack1("N", offset: @strtab_offset)
    if @strtab_offset + @strtab_size > file_bytes.bytesize
      raise AoutError, "string table extends past end of file"
    end
  end

  # Word at an offset into the loaded image (text then data), or nil.
  def image_word(offset)
    return nil if offset.negative? || offset + 4 > @image_size

    @file_bytes.unpack1("N", offset: offset)
  end

  # Word at a loaded address, or nil outside text and data.
  def word_at(address)
    image_word(address - TEXT_BASE)
  end

  # [name, nil] for a string-table index, or [nil, reason].
  def name(strx)
    return [nil, "index"] if strx < 4 || strx >= @strtab_size

    start = @strtab_offset + strx
    table_end = @strtab_offset + @strtab_size
    stop = [start + NAME_MAX, table_end].min
    length = @file_bytes.byteslice(start, stop - start).index("\0")
    if length.nil?
      return [nil, stop == table_end ? "unterminated" : "long"]
    end

    [printable_name(@file_bytes.byteslice(start, length)), nil]
  end

  # Yield every symbol-table entry.
  def each_symbol
    return enum_for(:each_symbol) unless block_given?

    (@symtab_size / NLIST_SIZE).times do |i|
      strx, n_type, _other, _desc, value =
        @file_bytes.unpack("NCcs>N", offset: @symtab_offset + NLIST_SIZE * i)
      yield SymbolEntry.new(n_type, value, *name(strx))
    end
  end

  def symbol_value(wanted)
    each_symbol.find do |sym|
      sym.name == wanted && (sym.n_type & N_STAB_MASK).zero?
    end&.value
  end
end

def read_aout(path)
  file_bytes = File.open(path, "rb") { |f| f.read(MAX_FILE + 1) } || "".b
  raise AoutError, "larger than #{MAX_FILE} bytes" if
    file_bytes.bytesize > MAX_FILE

  Aout.new(file_bytes)
end

# "or reg, %lo(X), reg": an immediate of 0-0x3ff, so or-ing adds it.
def lo_or?(insn, reg)
  insn.op == OP_ARITH && insn.op3 == OP3_OR && insn.i == 1 &&
    insn.rd == reg && insn.rs1 == reg && (0..0x3ff).cover?(insn.simm13)
end

# "add reg, %o7, reg" with the operands in either order.
def closing_add?(insn, reg)
  insn.op == OP_ARITH && insn.op3 == OP3_ADD && insn.i.zero? &&
    insn.rd == reg && [insn.rs1, insn.rs2].sort == [reg, O7].sort
end

# Offset of the first instruction in [start, limit) that wanted accepts, or
# nil if an instruction before it writes reg or %o7 or transfers control. If
# allow_branch_delay_slot, the wanted instruction may sit in the delay slot
# of a non-annulled branch, which runs it on both paths.
def find_in_prologue(aout, start, limit, reg, wanted, allow_branch_delay_slot:)
  (start...limit).step(4) do |offset|
    word = aout.image_word(offset)
    return nil if word.nil?

    insn = decode(word)
    return offset if wanted.call(insn)

    if control_transfer?(insn)
      slot = aout.image_word(offset + 4)
      if allow_branch_delay_slot && branch?(insn) && insn.annul.zero? &&
         !slot.nil? && wanted.call(decode(slot))
        return offset + 4
      end
      return nil
    end
    written = registers_written(insn)
    return nil if written.include?(reg) || written.include?(O7)
  end
  nil
end

# The PIC sequence starting at a "call .+8", or nil.
#
# The call's delay slot holds "sethi %hi(X), reg". Then, in two phases, come
# "or reg, %lo(X), reg" and the closing "add reg, %o7, reg". Before each, no
# instruction may write reg or %o7 or transfer control, except that the add
# may sit in the delay slot of a non-annulled branch.
def match_pic_prologue(aout, call_offset)
  sethi_word = aout.image_word(call_offset + 4)
  return nil if sethi_word.nil?

  sethi = decode(sethi_word)
  return nil if sethi.op != OP_FORMAT2 || sethi.op2 != OP2_SETHI ||
                sethi.rd.zero?

  reg = sethi.rd
  limit = call_offset + 4 * PROLOGUE_WINDOW

  or_offset = find_in_prologue(aout, call_offset + 8, limit, reg,
                               ->(insn) { lo_or?(insn, reg) },
                               allow_branch_delay_slot: false)
  return nil if or_offset.nil?

  add_offset = find_in_prologue(aout, or_offset + 4, limit, reg,
                                ->(insn) { closing_add?(insn, reg) },
                                allow_branch_delay_slot: true)
  return nil if add_offset.nil?

  lo = decode(aout.image_word(or_offset)).simm13
  value = ((sethi.imm22 << 10) | lo) + TEXT_BASE + call_offset
  Prologue.new(call_offset, or_offset, add_offset, reg, value & 0xffffffff)
end

# All PIC sequences, and the number of "call .+8" sites left unmatched.
def find_prologues(aout)
  prologues = []
  unmatched = 0
  (0...(aout.text_size - 4)).step(4) do |offset|
    next unless aout.image_word(offset) == CALL_DOT_PLUS_8

    prologue = match_pic_prologue(aout, offset)
    if prologue.nil?
      unmatched += 1
    else
      prologues << prologue
    end
  end
  [prologues, unmatched]
end

# The Got as the linker recorded it.
#
# The linker records the GOT in the dynamic-linking structures at the start
# of the data segment, present even in these statically linked programs.
# They have the SunOS version-3 layout that NetBSD's link_aout.h reproduces:
# a struct _dynamic whose d_un points at a section dispatch table, which
# holds the GOT pointer (sdt_got, the address __GLOBAL_OFFSET_TABLE_ names)
# and the start of the procedure linkage table (sdt_plt). The PLT directly
# follows the GOT, so sdt_plt is the GOT's end. Entries at negative offsets
# lie between the end of the dispatch table and the pointer; that the GOT
# begins right after the table is an inference, which check_got_entries
# tests.
def read_dispatch_table(aout)
  data_base = TEXT_BASE + aout.text_size
  unless aout.word_at(data_base) == DYNAMIC_VERSION_SUN
    raise AoutError, "no version-#{DYNAMIC_VERSION_SUN} dynamic structure " \
                     "at the start of data"
  end
  sdt = aout.word_at(data_base + DYNAMIC_SDT)
  pointer = end_address = nil
  unless sdt.nil?
    pointer = aout.word_at(sdt + SDT_GOT)
    end_address = aout.word_at(sdt + SDT_PLT)
  end
  if pointer.nil? || end_address.nil?
    raise AoutError, "section dispatch table is outside the image"
  end

  got = Got.new(start: sdt + SDT_SIZE, end_address: end_address,
                pointer: pointer)
  unless ((got.start | got.end_address | got.pointer) & 3).zero?
    raise AoutError, "GOT #{describe_got(got)} is not word-aligned"
  end
  unless data_base <= got.start && got.start <= got.pointer &&
         got.pointer < got.end_address &&
         got.end_address <= data_base + aout.data_size
    raise AoutError,
          "GOT #{describe_got(got)} is not ordered within the data segment"
  end
  got
end

def describe_got(got)
  format("start 0x%x, pointer 0x%x, end 0x%x", got.start, got.pointer,
         got.end_address)
end

# Every entry except GOT[0] (the address of __DYNAMIC, 0 in a static link)
# must hold an address in the image, as entries the linker filled do.
def check_got_entries(aout, got)
  image_end = TEXT_BASE + aout.image_size + aout.bss_size
  (got.start...got.end_address).step(4) do |address|
    next if address == got.pointer

    word = aout.word_at(address)
    next if !word.nil? && TEXT_BASE <= word && word < image_end

    raise AoutError, "GOT entry at offset #{address - got.pointer} does " \
                     "not hold an image address"
  end
end

# The Got, checked against its contents, the __GLOBAL_OFFSET_TABLE_ symbol
# and the pointer most prologues compute.
def find_got(aout, prologues)
  got = read_dispatch_table(aout)
  check_got_entries(aout, got)
  symbol = aout.symbol_value(GOT_SYMBOL)
  if !symbol.nil? && symbol != got.pointer
    raise AoutError, format("%s is 0x%x but the dispatch table says 0x%x",
                            GOT_SYMBOL, symbol, got.pointer)
  end
  # The most common value; on a tie, the one computed first (tally lists
  # the values in the order it first saw them).
  counts = prologues.map(&:value).tally
  ranked = counts.each_with_index.map { |(value, n), order| [n, -order, value] }
  most_common = ranked.max&.last
  if !most_common.nil? && most_common != got.pointer
    raise AoutError, format("PIC prologues compute 0x%x, not the GOT " \
                            "pointer 0x%x", most_common, got.pointer)
  end
  got
end

# Lines of an output file that refuses to grow past MAX_OUTPUT bytes.
class CappedOutput
  def initialize(file)
    @file = file
    @written = 0
  end

  def line(text)
    @written += text.bytesize + 1
    raise AoutError, "output would exceed #{MAX_OUTPUT} bytes" if
      @written > MAX_OUTPUT

    @file.write(text, "\n")
  end
end

# The C library's message for a system error. The exception's own message
# adds Ruby's detail, such as " @ rb_sysopen - PATH".
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# Create PATH exclusively and yield a CappedOutput writing to it. If writing
# fails, the partial file is removed, so a Ghidra script never reads a
# truncated file with a valid hash line.
def write_output(path)
  begin
    file = File.open(path, File::WRONLY | File::CREAT | File::EXCL)
  rescue SystemCallError => e
    raise AoutError, "cannot create #{path}: #{strerror(e)}"
  end
  complete = false
  begin
    yield CappedOutput.new(file)
    file.close
    complete = true
  ensure
    unless complete
      file.close unless file.closed?
      File.unlink(path)
    end
  end
end

def cmd_header(aout, _args)
  data_base = TEXT_BASE + aout.text_size
  bss_base = data_base + aout.data_size
  puts format("text   0x%06x-0x%06x (%d bytes)",
              TEXT_BASE, data_base, aout.text_size)
  puts format("data   0x%06x-0x%06x (%d bytes)",
              data_base, bss_base, aout.data_size)
  puts format("bss    0x%06x-0x%06x (%d bytes)",
              bss_base, bss_base + aout.bss_size, aout.bss_size)
  puts format("entry  0x%06x", aout.entry)
  puts format("syms   %d entries", aout.symtab_size / NLIST_SIZE)
end

def cmd_stabs(aout, _args)
  funs = slines = total = 0
  aout.each_symbol do |sym|
    total += 1
    funs += 1 if sym.n_type == N_FUN
    slines += 1 if sym.n_type == N_SLINE
  end
  puts format("N_FUN %d  N_SLINE %d  symbols %d", funs, slines, total)
end

# Write "sha256 H", "text T data D bss B", then "hexaddr kind name" per
# symbol.
def cmd_symbols(aout, args)
  raise AoutError, "symbols needs an output file" unless args.size == 1

  bad_names = Hash.new(0)
  write_output(args[0]) do |out|
    out.line("sha256 #{aout.sha256}")
    out.line(format("text %d data %d bss %d",
                    aout.text_size, aout.data_size, aout.bss_size))
    aout.each_symbol do |sym|
      kind = sym.n_type & N_TYPE_MASK
      next unless (sym.n_type & N_STAB_MASK).zero?

      if sym.name_error
        bad_names[sym.name_error] += 1
        next
      end
      # Names ending in ".o" are the linker's object-file markers.
      next if ![N_TEXT, N_DATA, N_BSS].include?(kind) ||
              sym.name.end_with?(".o")
      next if sym.name.empty?

      out.line(format("%x %x %s", sym.value, kind, sym.name))
    end
  end
  bad_names.sort.each do |reason, count|
    $stderr.puts "aout.rb: skipped #{count} symbols with a name problem: " \
                 "#{reason}"
  end
end

# Write the fixups PatchSunPic.java applies, as hex loaded addresses:
# "sha256 H", "got START END POINTER" (END exclusive), then
# "prologue CALL OR ADD VALUE" for each PIC sequence.
def cmd_pic(aout, args)
  raise AoutError, "pic needs an output file" unless args.size == 1

  prologues, unmatched = find_prologues(aout)
  got = find_got(aout, prologues)
  write_output(args[0]) do |out|
    out.line("sha256 #{aout.sha256}")
    out.line(format("got %x %x %x", got.start, got.end_address, got.pointer))
    prologues.each do |p|
      out.line(format("prologue %x %x %x %x", TEXT_BASE + p.call_offset,
                      TEXT_BASE + p.or_offset, TEXT_BASE + p.add_offset,
                      p.value))
    end
  end
  got_prologues = prologues.count { |p| p.value == got.pointer }
  $stderr.puts "aout.rb: #{got_prologues} GOT prologues; " \
               "#{prologues.size - got_prologues} switch-table sequences of " \
               "the same form; #{unmatched} other \"call .+8\" sites left alone"
end

# Print the GOT range as "start end" (hex loaded addresses, end exclusive).
def cmd_got(aout, _args)
  got = find_got(aout, find_prologues(aout)[0])
  puts format("%x %x", got.start, got.end_address)
  $stderr.puts format("aout.rb: GOT pointer 0x%x, %d entries below it and " \
                      "%d from it", got.pointer,
                      (got.pointer - got.start) / 4,
                      (got.end_address - got.pointer) / 4)
end

COMMANDS = {
  "header" => method(:cmd_header),
  "stabs" => method(:cmd_stabs),
  "symbols" => method(:cmd_symbols),
  "pic" => method(:cmd_pic),
  "got" => method(:cmd_got)
}.freeze

# The header comment of this file, without its comment marks: the comment
# lines after the shebang, the SPDX line and the bare "#" below them.
def usage
  lines = File.foreach(__FILE__).drop_while do |line|
    line.start_with?("#!", "# SPDX-") || line.chomp == "#"
  end
  lines.take_while { |line| line.start_with?("#") }
       .map { |line| line.sub(/\A# ?/, "") }.join
end

def main(argv)
  if argv.size < 2 || !COMMANDS.key?(argv[0])
    $stderr.puts usage
    return 1
  end
  path = argv[1]
  begin
    aout = read_aout(path)
  rescue SystemCallError => e
    $stderr.puts "aout.rb: #{path}: #{strerror(e)}"
    return 1
  rescue AoutError => e
    $stderr.puts "aout.rb: #{path}: #{e.message}"
    return 1
  end
  begin
    COMMANDS[argv[0]].call(aout, argv[2..])
  rescue AoutError => e
    $stderr.puts "aout.rb: #{e.message}"
    return 1
  rescue SystemCallError => e
    $stderr.puts "aout.rb: writing output: #{strerror(e)}"
    return 1
  end
  0
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "aout.rb: unexpected #{e.class}: #{first_line}"
  1
end

exit main(ARGV)

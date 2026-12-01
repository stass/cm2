#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Decode CM-2 sequencer microwords with a field table, and check a field
# layout against a microcode image with five criteria that a wrong layout
# would fail (they are the criteria of plan gate G1).
#
# Usage:
#
#   ucdecode.rb check TABLE IMAGE.cs SYMBOLS.mis
#   ucdecode.rb controls TABLE IMAGE.cs SYMBOLS.mis
#   ucdecode.rb show TABLE IMAGE.cs LAYOUT ADDRESS[-ADDRESS]...
#
# TABLE is a field table in the format its own header describes, such as
# research/microword-fields.txt. IMAGE.cs is a microcode image
# (paris-ucode.cs) and SYMBOLS.mis its symbol file. LAYOUT is "primary" or
# "alternate", the image's two control-store address maps. ADDRESS is
# decimal or 0x-prefixed hexadecimal.
#
# check evaluates the criteria on each layout, over two scopes: the
# reachable words and every mapped word. A criterion passes only if it
# holds over both. The reachable words are those reached from the table's
# root addresses by the static successors of each sequencer instruction,
# then also from the symbol file's dispatch codes, then also from its
# routine entry addresses. Transfers whose destination exists only at run
# time (through the dispatch register or the counter register) are counted;
# return addresses are covered because a call's successors include the
# word after it. For each layout check prints the reachability counts, then:
#   1. LIT-VERT holds a code the table defines in every word. Printed: the
#      LIT-VERT values found, and as a control the number of 3-bit
#      positions where no reachable word holds 7 (where a wrong selector
#      position would pass too).
#   2. No word holds a field value the table does not define, sets a bit
#      a zero rule of the table reserves, or breaks a documented
#      constraint between fields. Spare fields found set are reported, not
#      failed.
#   3. Every branch target taken from NA-SF is a mapped address of at most
#      16 bits, and no word falls through into an unmapped address.
#      Printed with three measures: the share of mapped words reachable,
#      the share of branch words whose LIT-VERT is not NA (the one literal
#      format that gives bits 32-49 to the next address alone), and the
#      share of targets that leave their routine without landing on a
#      routine entry.
#   4. CLK-CNTL agrees with the table's cycle-length rule more often than
#      chance and more often than the CLK-CNTL code map read at any other
#      bit position, both over all words the rule gives a length for and
#      over those it gives other than its most common length. Strict
#      agreement is printed, not required. REF-CNTL is compared with the
#      refresh-inhibit rule.
#   5. From address 0, the nearest branch through the dispatch register can
#      be taken and the register holds input-FIFO bits 31:20 (loaded from
#      that D-bus source and passed unchanged through the ALU); each
#      dispatch-table entry (address = dispatch code) jumps to its routine's
#      first address, or traps where the routine is absent from the layout;
#      and the jumps differ only in NA-SF and the parity field. The paths
#      from the table's other dispatch entries are reported too.
# Last comes the microword parity, which confirms the halfword grouping of
# the pool, not any field position.
#
# controls applies criteria 1-3 to the image as it is and to seven wrong
# layouts, made by permuting the bits of every microword (rotations, bit
# reversal, reversed word order, swapped halfwords). For each layout it
# prints the three verdicts; criterion 3 also in a weaker form (branch
# targets of the reachable words only, without fall-through); whether at
# least one criterion rejects the layout; the three criterion-3 measures
# over the reachable words; and the criterion-3 failures over the mapped
# words. A check or measure that is far better for the true layout than for
# every wrong one separates them.
#
# show prints one line per address: the address, the pool index in
# brackets, the microword's 32-bit words 3, 2, 1 and 0 in hexadecimal, and
# every field present under the word's overlay selector, with its value and
# mnemonic. Zero values are left out, except for the fields the table marks
# show=always. After a word with a fault, show prints a comment line: ";",
# three spaces, and one clause per fault, separated by "; ". The clauses
# name each enum value no code defines, field by field; each zero rule
# that finds a set bit; each requires rule that does not hold, in table
# order; and last even parity. This is the format design-microword.md
# section 6.9 gives cm2's explanation of a word.
#
# The image has three parts, each a little-endian 32-bit count followed by
# that many little-endian items: the primary and the alternate address map
# (65,536 pool indices each, 0xFFFFFFFF for an unused address) and the pool
# of 16-bit halfwords, eight per microword, at most two microwords per
# address (as many as the maps can name). Halfword k of a microword holds
# its bits 16k+15..16k. The symbol file holds one "(NAME n1 ... n10)" entry
# per routine. n2 is the dispatch code (0 if none). n3-n6 are read as the
# routine's primary entry, entry after the input-FIFO pops, first and last
# address, and n7-n10 as the same four in the alternate layout, all 0 when
# the routine is absent from it. That reading is an inference; check tests
# one consequence of it, that the dispatch-table entry for each code jumps
# to the routine's first address. Text outside well-formed entries is
# counted and reported. The routines of one layout must not overlap; a
# symbol file whose ranges overlap is refused.
#
# The inputs of the cycle-length rule are read at their bit positions
# whatever the overlay selector says, and branch targets are taken from
# NA-SF whatever LIT-VERT says. The table gives these fields no overlay
# condition: that the hardware takes their bits in every literal format is
# an inference it cites. Branch words outside format NA are still counted
# separately under criterion 3, as a control.
#
# The table, image and symbol file are untrusted data: every size and number
# is bounded, and a malformed file produces a one-line diagnostic.
#
# Exit status: 0 when the command succeeds (for check, every criterion
# passes on both layouts; for controls, the true layout passes criteria 1-3
# and every wrong layout fails one); 1 when check or controls finds
# otherwise; 2 for a usage error or an input the tool refuses; 3 for an
# internal error, which is a bug.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6. The
# file must therefore parse under that Ruby: no endless method definitions.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "ucdecode.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

ADDRESSES = 65_536
UNUSED = 0xffffffff
HALFWORDS_PER_WORD = 8
WORD_BITS = 128
MAX_FILE = 64 << 20          # far above the 1.8 MB image; bounds memory
MAX_WORDS = 2 * ADDRESSES    # microwords the two maps can name
MAX_TABLE_LINES = 10_000
MAX_LINE = 1_000
MAX_FIELD_WIDTH = 32
MAX_SEARCH = 4_096           # words a criterion-5 path search may visit
SHOWN = 8                    # examples listed per finding
LAYOUTS = %w[primary alternate].freeze
EXIT_FAILED = 1              # check or controls found a failure
EXIT_REFUSED = 2             # a usage error, or an input the tool refuses
EXIT_BUG = 3                 # an internal error

# The fields the checks rely on; the table must define them all. The codes
# they rely on are resolved, and required, in Decoder#initialize.
SEQUENCER = "SEQ-I"
CONDITION = "BR-CNTL"
INVERT = "INVT-BR"
BRANCH_BUS = "BR-BUS-SRC-SEL"
NEXT_ADDRESS = "NA-SF"
SELECTOR = "LIT-VERT"
CYCLE = "CLK-CNTL"
REFRESH = "REF-CNTL"
CM_OP = "CM-OP-SF"
SPRINT_OP = "SPRINT-OP-SF"
D_SOURCE = "DBUS-SRC-SEL"
Y_DEST = "YBUS-DEST-SEL"
Y_SOURCE = "YBUS-SRC-SEL"
ALU_SOURCE = "DP-SOURCE"
ALU_FUNCTION = "DP-ALU"
ALU_DEST = "DP-DESTINATION"
CARRY_IN = "DP-CN"
CONTROL_A = "ENC-FLD-A"
# The cycle-length rule's inputs besides the two opcodes.
CYCLE_INPUTS = { "i0" => "INSTR-0", "i2" => "INSTR-2", "i10" => "INSTR-10",
                 "ai" => "ARG-INSTR" }.freeze
USED_FIELDS = [SEQUENCER, CONDITION, INVERT, BRANCH_BUS, NEXT_ADDRESS,
               SELECTOR, CYCLE, REFRESH, CM_OP, SPRINT_OP, D_SOURCE, Y_DEST,
               Y_SOURCE, ALU_SOURCE, ALU_FUNCTION, ALU_DEST, CARRY_IN,
               CONTROL_A, *CYCLE_INPUTS.values].freeze
KINDS = %w[enum number spare parity].freeze
MEMBER_PARTS = %w[cycle select recorder timing].freeze
# The attributes a code line may carry: flow=, cond=, ticks= and y= for
# this reader's checks, and the read-set attributes reads= and uses=.
CODE_ATTRIBUTES = %w[flow cond ticks y reads uses].freeze

NAME_RE = /\A[A-Z0-9][A-Z0-9-]{0,47}\z/
MEMBER_NAME_RE = /\A[a-z][a-z0-9_]{0,47}\z/
NUMBER_RE = /\A\d{1,10}\z/
ENTRY_RE = /\(([^\s()]{1,256})((?:\s+-?\d{1,10}){10})\)/n
# One reference in a citation: a source ID, optionally with a location in
# it after a colon, or a bare location continuing the previous reference.
CITE_ID_RE = /\A([A-Z0-9][A-Z0-9-]{0,47})(?::\S+)?\z/
CITE_LOCATION_RE = /\A(0x\h+|\d+)\z/

class InputError < StandardError
end

# How a word's sequencer instruction continues: whether the word after it
# (fall), the branch-address bus (bus) and the counter register (counter)
# can supply the next address, and whether it jumps to address 0 (zero).
Flow = Data.define(:fall, :bus, :counter, :zero) do
  def self.to(fall: false, bus: false, counter: false)
    new(fall: fall, bus: bus, counter: counter, zero: false)
  end
end

# The Am2910 flow classes the table's SEQ-I codes name (see its SEQ-I
# comment), each as the successors it allows given whether the branch
# condition can hold (taken) and can fail (not_taken).
FLOWS = {
  "zero" => lambda { |_t, _n|
    Flow.new(fall: false, bus: false, counter: false, zero: true)
  },
  "call" => ->(t, _n) { Flow.to(fall: true, bus: t) },
  "jump" => ->(_t, _n) { Flow.to(bus: true) },
  "branch" => ->(t, n) { Flow.to(fall: n, bus: t) },
  "push" => ->(_t, _n) { Flow.to(fall: true) },
  "load-count" => ->(_t, _n) { Flow.to(fall: true) },
  "next" => ->(_t, _n) { Flow.to(fall: true) },
  "repeat-stack" => ->(_t, _n) { Flow.to(fall: true) },
  "call-or-r" => ->(t, n) { Flow.to(fall: true, bus: t, counter: n) },
  "jump-or-r" => ->(t, n) { Flow.to(bus: t, counter: n) },
  "repeat-d" => ->(_t, _n) { Flow.to(fall: true, bus: true) },
  "return" => ->(_t, n) { Flow.to(fall: n) },
  "loop" => ->(t, _n) { Flow.to(fall: t) },
  "twb" => ->(t, n) { Flow.to(fall: t, bus: n) }
}.freeze

Code = Data.define(:value, :name, :attributes, :meaning)

# A bit field. when_field names the overlay selector under which the field
# is present (nil: always present) and when_values its selecting values;
# shown_when_zero is set when show lists the field's value even when it is
# 0 (the table's show=always).
Field = Data.define(:name, :first, :width, :when_field, :when_values,
                    :shown_when_zero, :kind, :codes) do
  def mask
    ((1 << width) - 1) << first
  end

  def extract(word)
    (word >> first) & ((1 << width) - 1)
  end

  def code_named(name)
    codes.each_value.find { |c| c.name == name }
  end
end

# Bits first..last must be 0 when when_field has one of when_values.
ZeroRule = Data.define(:first, :last, :when_field, :when_values)
# When if_field has one of if_values, then_field must have one of
# then_values.
Requirement = Data.define(:if_field, :if_values, :then_field, :then_values)
# A fault of a word: an undefined code, a set reserved bit or a broken
# constraint (category :undefined, :reserved or :violated). label is the
# key check groups addresses by, and clause the text show prints.
Fault = Data.define(:category, :label, :clause)
# One row of the cycle-length rule: CM and SPRINT opcode sets, input values
# that must all hold (field name => value), and the resulting CLK-CNTL code
# (nil: the rule gives no length).
CycleRow = Data.define(:cm, :sprint, :conditions, :result)
Table = Data.define(:fields, :roots, :dispatch_entries, :zeros,
                    :requirements, :refresh_cm, :refresh_sprint, :cycles)

Image = Data.define(:maps, :words)

# Where a routine sits in one layout, as the symbol file gives it.
RoutinePlace = Data.define(:entry, :after_pops, :first, :last) do
  # All four columns are 0 for a routine absent from the layout. A routine
  # may start at address 0 (the dispatch routine does), so a single 0 is
  # not absence.
  def present?
    [entry, after_pops, first, last].any?(&:positive?)
  end

  # The addresses where control enters the routine.
  def starts
    return [] unless present?

    [entry, after_pops, first].select { |a| a.between?(0, ADDRESSES - 1) }
                              .uniq
  end

  # first..last, or nil if the routine is absent or the range is empty.
  def range
    return nil unless present? && first.between?(0, last) && last < ADDRESSES

    first..last
  end
end

Entry = Data.define(:name, :dispatch, :primary, :alternate) do
  def place(layout_name)
    layout_name == "primary" ? primary : alternate
  end
end

# The symbol file's entries, and how many non-blank bytes lie outside
# well-formed entries.
Symbols = Data.define(:entries, :stray_bytes)

# ---------------------------------------------------------------------
# Input files

# The C library's message for a system error.
def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

def read_file(path)
  data = File.open(path, "rb") { |f| f.read(MAX_FILE + 1) } || "".b
  raise InputError, "#{path} is larger than #{MAX_FILE} bytes" if
    data.bytesize > MAX_FILE

  data
rescue SystemCallError => e
  raise InputError, "#{path}: #{strerror(e)}"
end

# Read a counted little-endian array of at most max items at offset;
# return [items, end].
def read_part(data, offset, item_size, directive, what, max)
  raise InputError, "truncated count for the #{what}" if
    offset + 4 > data.bytesize

  count = data.unpack1("V", offset: offset)
  raise InputError, "the #{what} has #{count} items, more than #{max}" if
    count > max

  part_end = offset + 4 + count * item_size
  raise InputError, "the #{what} runs past the end of the file" if
    part_end > data.bytesize

  [data.byteslice(offset + 4, count * item_size).unpack("#{directive}*"),
   part_end]
end

def parse_image(data)
  primary, offset = read_part(data, 0, 4, "V", "primary map", ADDRESSES)
  alternate, offset = read_part(data, offset, 4, "V", "alternate map",
                                ADDRESSES)
  halfwords, offset = read_part(data, offset, 2, "v", "microword pool",
                                MAX_WORDS * HALFWORDS_PER_WORD)
  if primary.size != ADDRESSES || alternate.size != ADDRESSES
    raise InputError, "address maps are not #{ADDRESSES} entries"
  end
  raise InputError, "#{data.bytesize - offset} bytes follow the pool" if
    offset != data.bytesize
  raise InputError, "the pool is not a whole number of microwords" unless
    (halfwords.size % HALFWORDS_PER_WORD).zero?

  words = halfwords.each_slice(HALFWORDS_PER_WORD).map do |parts|
    parts.each_with_index.sum { |h, k| h << (16 * k) }
  end
  Image.new({ "primary" => primary, "alternate" => alternate }, words)
end

# A routine name as the report shows it: bytes outside printable ASCII
# other than space become "?", so no terminal control reaches the output.
def printable_name(raw)
  raw.b.gsub(/[^\x21-\x7e]/n, "?")
end

def parse_symbols(data)
  text = data.b
  entries = text.scan(ENTRY_RE).map do |name, numbers|
    n = numbers.split.map(&:to_i)
    Entry.new(printable_name(name), n[1], RoutinePlace.new(*n[2, 4]),
              RoutinePlace.new(*n[6, 4]))
  end
  Symbols.new(entries, text.gsub(ENTRY_RE, "").gsub(/\s+/, "").bytesize)
end

# ---------------------------------------------------------------------
# The field table

# Reads the table one line at a time. A field's block (its kind, means,
# cite and code lines) ends at the next directive that is not part of a
# field block. Every field and every other directive must cite a declared
# source, so each behavior the table describes has one.
class TableReader
  def initialize(path)
    @path = path
    @fields = {}
    @block = nil
    @roots = Array.new(ADDRESSES, false)
    @dispatch_entries = Array.new(ADDRESSES, false)
    @zeros = []
    @requirements = []
    @params = {}
    @refresh = nil
    @cycle_rule = false
    @cycles = []
    @cycle_lines = []
    @selections = []
    @findings = {}
    @sources = {}
    @cites = []
    @member_fields = []
  end

  def read(text)
    if text.match?(/[^\t\n\x20-\x7e]/n)
      raise InputError, "#{@path}: not printable ASCII text"
    end
    raise InputError, "#{@path}: more than #{MAX_TABLE_LINES} lines" if
      text.count("\n") > MAX_TABLE_LINES

    text.each_line.with_index do |line, i|
      @line = i + 1
      raise error("longer than #{MAX_LINE} bytes") if
        line.chomp.bytesize > MAX_LINE

      directive(line.sub(/#.*/, "").strip)
    end
    finish
  end

  private

  def error(message)
    InputError.new("#{@path}:#{@line}: #{message}")
  end

  def directive(text)
    return if text.empty?

    keyword, rest = text.split(/\s+/, 2)
    rest ||= ""
    if %w[kind means cite code].include?(keyword)
      raise error("#{keyword} outside a field block") unless @block

      return block_line(keyword, rest)
    end
    close_block
    case keyword
    when "source" then source(rest)
    when "field" then open_block(rest)
    when "root" then mark_range(@roots, *operands(rest, 1))
    when "dispatch-entry" then mark_range(@dispatch_entries, *operands(rest, 1))
    when "zero" then @zeros << zero_rule(rest)
    when "requires" then @requirements << requirement(rest)
    when "param" then param(rest)
    when "refresh-inhibit" then refresh_rule(rest)
    when "cycle-rule" then cycle_rule(rest)
    when "cycle" then cycle_row(rest)
    when "member" then member(rest)
    else raise error("unknown directive #{keyword}")
    end
  end

  # "source ID TEXT": a citation the other lines may refer to. An ID of
  # decimal digits alone is refused: a cite would read it as a bare
  # location, so every cite item has one reading.
  def source(rest)
    id, text = rest.split(/\s+/, 2)
    raise error("source needs an ID and a description") unless id && text

    name(id)
    raise error("source #{id}: an ID of digits reads as a location") if
      id.match?(CITE_LOCATION_RE)
    raise error("source #{id} declared twice") if @sources[id]

    @sources[id] = @line
  end

  # The `count` operands in rest, which must end with a "cite=" item.
  def operands(rest, count)
    list = rest.split
    raise error("expected #{count} operands and a cite=") unless
      list.size == count + 1 && list.last.start_with?("cite=")

    note_cite(list.pop.delete_prefix("cite="))
    list
  end

  # Record a citation for finish to check against the declared sources.
  def note_cite(text)
    @cites << [@line, text]
  end

  def number(token, max)
    raise error("bad number #{token}") unless token.match?(NUMBER_RE)

    value = token.to_i
    raise error("#{value} is above #{max}") if value > max

    value
  end

  def name(token)
    raise error("bad name #{token}") unless token.match?(NAME_RE)

    token
  end

  # Mark "A" or "A-B" in a 65,536-entry address set.
  def mark_range(set, token)
    first, last = token.split("-", 2)
    first = number(first, ADDRESSES - 1)
    last = last ? number(last, ADDRESSES - 1) : first
    raise error("empty range #{token}") if last < first

    set.fill(true, first..last)
  end

  # "FIELD:v,v,...". The field may be defined later in the table, so
  # finish checks the name and the range of the values.
  def selection(token)
    field_name, values = token.split(":", 2)
    values = values&.split(",", -1)
    raise error("no values in #{token}") if values.nil? || values.empty?

    values = values.map { |v| number(v, (1 << MAX_FIELD_WIDTH) - 1) }
    @selections << [@line, name(field_name), values]
    [field_name, values]
  end

  def check_selections
    @selections.each do |line, field_name, values|
      @line = line
      field = @fields[field_name] or
        raise error("undefined field #{field_name}")
      raise error("a value is too wide for #{field_name}") if
        values.max >= 1 << field.width
    end
  end

  # "field NAME FIRST WIDTH [when=FIELD:v,...] [show=always]
  # [reads=registers] [writes=registers]"
  def open_block(rest)
    list = rest.split
    raise error("field needs NAME FIRST WIDTH [when=...] [show=always] " \
                "[reads=registers] [writes=registers]") unless
      (3..7).cover?(list.size)

    field_name = name(list[0])
    raise error("field #{field_name} defined twice") if @fields[field_name]

    first = number(list[1], WORD_BITS - 1)
    width = number(list[2], MAX_FIELD_WIDTH)
    raise error("zero width") if width.zero?
    raise error("field runs past bit #{WORD_BITS - 1}") if
      first + width > WORD_BITS

    options = field_options(list.drop(3))
    when_field, when_values = options["when"] && selection(options["when"])
    @block = { name: field_name, first: first, width: width,
               when_field: when_field, when_values: when_values,
               shown_when_zero: options["show"] == "always",
               kind: nil, cited: false, codes: {} }
  end

  # The KEY=VALUE options of a field line, each at most once: when=, the
  # overlay condition, show=always, and reads=registers and
  # writes=registers, the register attributes this reader checks and
  # otherwise ignores.
  def field_options(items)
    items.each_with_object({}) do |item, options|
      key, value = item.split("=", 2)
      raise error("unknown field option #{item}") unless
        %w[when show reads writes].include?(key) && value
      raise error("field option #{key} given twice") if options.key?(key)
      raise error("show=#{value}: the only value is always") if
        key == "show" && value != "always"
      raise error("reads=#{value}: the only value is registers") if
        key == "reads" && value != "registers"
      raise error("writes=#{value}: the only value is registers") if
        key == "writes" && value != "registers"

      options[key] = value
    end
  end

  def block_line(keyword, rest)
    case keyword
    when "kind"
      raise error("unknown kind #{rest}") unless KINDS.include?(rest)

      @block[:kind] = rest
    when "cite"
      raise error("cite needs a source") if rest.empty?

      rest.split.each { |text| note_cite(text) }
      @block[:cited] = true
    when "code" then add_code(rest)
    end
  end

  # "code V NAME [key=value...] MEANING"
  def add_code(rest)
    list = rest.split
    raise error("code needs a value and a name") if list.size < 2

    value = number(list.shift, (1 << @block[:width]) - 1)
    raise error("code #{value} defined twice") if @block[:codes][value]

    code_name = name(list.shift)
    attributes = {}
    while (m = list.first&.match(/\A([a-z]+)=(\S+)\z/))
      code_attribute(code_name, attributes, *m.captures)
      list.shift
    end
    @block[:codes][value] = Code.new(value, code_name, attributes.freeze,
                                     list.join(" "))
  end

  # Record one KEY=VALUE attribute of a code, each at most once. y= and
  # the read-set attributes have one value each; an unknown key is
  # refused, since a misspelt one would leave a word reading what its read
  # set, which tools/gen/microword-gen generates from them, does not name.
  def code_attribute(code_name, attributes, key, value)
    raise error("code #{code_name}: unknown attribute #{key}") unless
      CODE_ATTRIBUTES.include?(key)
    raise error("code #{code_name}: attribute #{key} given twice") if
      attributes.key?(key)
    raise error("code #{code_name}: y=#{value}: the only value is a") if
      key == "y" && value != "a"
    raise error("code #{code_name}: reads=#{value}: the only value is " \
                "status") if key == "reads" && value != "status"
    raise error("code #{code_name}: uses=#{value}: the only value is pm") if
      key == "uses" && value != "pm"

    attributes[key] = value
  end

  def close_block
    return unless @block

    b = @block
    @block = nil
    raise error("field #{b[:name]} has no kind") unless b[:kind]
    raise error("field #{b[:name]} has no cite") unless b[:cited]
    raise error("enum field #{b[:name]} has no codes") if
      b[:kind] == "enum" && b[:codes].empty?

    @fields[b[:name]] = Field.new(b[:name], b[:first], b[:width],
                                  b[:when_field], b[:when_values],
                                  b[:shown_when_zero], b[:kind],
                                  b[:codes].freeze)
  end

  # "BITS when=FIELD:v,... cite=ID", BITS being "B" or "B-B".
  def zero_rule(rest)
    list = operands(rest, 2)
    first, last = list[0].split("-", 2)
    first = number(first, WORD_BITS - 1)
    last = last ? number(last, WORD_BITS - 1) : first
    raise error("empty bit range") if last < first
    raise error("expected when=FIELD:values") unless
      list[1].start_with?("when=")

    condition = selection(list[1].delete_prefix("when="))
    claim("zero rule for bits #{first}-#{last}", *condition)
    ZeroRule.new(first, last, *condition)
  end

  # "FIELD:v,... => FIELD:v,... cite=ID"
  def requirement(rest)
    list = operands(rest, 3)
    raise error("expected FIELD:values => FIELD:values") unless
      list[1] == "=>"

    premise = selection(list[0])
    consequence = selection(list[2])
    claim("requires rule for #{consequence[0]}", *premise)
    Requirement.new(*premise, *consequence)
  end

  # Note the findings the rule being read can report, `what` under each
  # of the field's values, and refuse the rule if an earlier one reports
  # one of them: two zero rules for the same bits whose selector values
  # share one, or two requires rules for the same two fields whose
  # premise values share one, would report the same finding twice for one
  # word. Each finding of a word thus comes from one rule, which is what
  # keeps each address once per finding in criterion 2.
  def claim(what, field, values)
    claimed = (@findings[[what, field]] ||= {})
    values.each do |v|
      line = claimed[v]
      raise error("#{what} under #{field} #{v} repeats line #{line}") if
        line && line != @line

      claimed[v] = @line
    end
  end

  def param(rest)
    list = operands(rest, 2)
    @params[name(list[0])] = number(list[1], (1 << MAX_FIELD_WIDTH) - 1)
  end

  # "cm=v,... sprint=v,... cite=ID"
  def refresh_rule(rest)
    list = operands(rest, 2)
    raise error("expected cm=... sprint=...") unless
      list[0].start_with?("cm=") && list[1].start_with?("sprint=")

    @refresh = [list[0].delete_prefix("cm="), list[1].delete_prefix("sprint=")]
               .map { |s| s.split(",").map { |v| number(v, 7) } }
  end

  # "cycle-rule cite=ID": the source of the cycle rows that follow.
  def cycle_rule(rest)
    operands(rest, 0)
    @cycle_rule = true
  end

  # "CM SPRINT [name=v...] -> RESULT", after the "cycle-rule cite=..." line
  # that gives the rule's source.
  def cycle_row(rest)
    raise error("cycle row before the cycle-rule line") unless @cycle_rule

    left, result = rest.split("->", 2).map(&:strip)
    raise error("cycle row needs '-> RESULT'") unless result

    list = left.split
    raise error("cycle row needs CM and SPRINT opcode sets") if list.size < 2

    cm, sprint = list.shift(2).map do |s|
      s.split(",").map { |v| number(v, 7) }
    end
    conditions = list.to_h do |token|
      key, value = token.split("=", 2)
      raise error("unknown cycle input #{token}") unless
        CYCLE_INPUTS.key?(key) && value

      [CYCLE_INPUTS[key], number(value, 1)]
    end
    @cycles << CycleRow.new(cm, sprint, conditions, cycle_result(result))
    @cycle_lines << @line
  end

  # "member PART NAME WIDTH SOURCE [view=READ,...] [bits=BIT,...] cite=ID
  # TEXT": a member of the cycle bundle, which tools/gen/microword-gen
  # reads. This reader checks the line's syntax, its citation and, in
  # finish, the fields it names, and otherwise ignores it.
  def member(rest)
    list = rest.split
    cite_index = 4
    view_list = list[cite_index]&.start_with?("view=") && list[cite_index]
    cite_index += 1 if view_list
    bits_list = list[cite_index]&.start_with?("bits=") && list[cite_index]
    cite_index += 1 if bits_list
    raise error("member needs PART NAME WIDTH SOURCE [view=...] [bits=...] " \
                "cite=ID TEXT") unless
      list.size >= cite_index + 2 && list[cite_index].start_with?("cite=")

    part, member_name, width, source = list
    raise error("unknown member part #{part}") unless
      MEMBER_PARTS.include?(part)
    raise error("bad member name #{member_name}") unless
      member_name.match?(MEMBER_NAME_RE)
    raise error("member #{member_name} has width 0") if
      number(width, MAX_FIELD_WIDTH).zero?

    member_source(member_name, source)
    raise error("member #{member_name}: view= is for a formed member " \
                "only") if view_list && !source.start_with?("formed=")
    member_view_reads(member_name, view_list) if view_list
    member_input_names(member_name, source, view_list) if view_list
    member_bits(bits_list) if bits_list
    note_cite(list[cite_index].delete_prefix("cite="))
  end

  # "view=READ,...": the datapath view's members a formed member's hook
  # reads, each MEMBER or MEMBER@FIELD+FIELD...; finish checks the fields.
  def member_view_reads(member_name, token)
    reads = token.delete_prefix("view=").split(",", -1)
    reads = [""] if reads.empty?
    reads.each do |read|
      view_member, gates = read.split("@", 2)
      raise error("bad view member #{view_member}") unless
        view_member&.match?(MEMBER_NAME_RE)
      next unless gates

      raise error("bad view read #{read}") if gates.empty?

      gates.split("+", -1).each do |g|
        @member_fields << [@line, member_name, name(g)]
      end
    end
  end

  # A formed member's generated input structure names each formed= field
  # as its C member ("DP-A" as "dp_a") and each view member as itself, so
  # no view member may share a formed= field's C name.
  def member_input_names(member_name, source, view_list)
    fields = source.delete_prefix("formed=").split(",")
    view_list.delete_prefix("view=").split(",").each do |read|
      view_member = read.split("@", 2).first
      field = fields.find { |f| f.downcase.tr("-", "_") == view_member }
      raise error("member #{member_name} reads field #{field} and view " \
                  "member #{view_member}, one name in its input " \
                  "structure") if field
    end
  end

  # "view", "field=FIELD" or "formed=FIELD,...", whose fields finish checks.
  def member_source(member_name, source)
    return if source == "view"

    kind, names = source.split("=", 2)
    raise error("member source #{source} is not field=, view or formed=") unless
      %w[field formed].include?(kind) && names

    names = names.split(",", -1).map { |n| name(n) }
    raise error("member #{member_name} reads no field") if names.empty?
    raise error("member #{member_name} copies more than one field") if
      kind == "field" && names.size != 1

    names.each { |n| @member_fields << [@line, member_name, n] }
  end

  # "bits=BIT,...": the names of the member's bits from bit 0 up.
  def member_bits(token)
    token.delete_prefix("bits=").split(",", -1).each do |bit|
      raise error("bad bit name #{bit}") unless bit.match?(NAME_RE)
    end
  end

  def check_member_fields
    @member_fields.each do |line, member_name, field_name|
      @line = line
      raise error("member #{member_name} names undefined field " \
                  "#{field_name}") unless @fields[field_name]
    end
  end

  # A CLK-CNTL code, a param, max(PARAM,PARAM) or none. finish checks that
  # the code is one the table defines.
  def cycle_result(text)
    return nil if text == "none"
    return number(text, 15) if text.match?(NUMBER_RE)

    names = text.match(/\Amax\(([^,()]+),([^,()]+)\)\z/)&.captures || [text]
    names.map do |n|
      @params[n] or raise error("undefined param #{n}")
    end.max
  end

  def finish
    close_block
    check_selections
    check_member_fields
    check_cites
    @line = "end"
    check_required_fields
    check_cycle_results
    roots = (0...ADDRESSES).select { |a| @roots[a] }
    raise error("no root addresses") if roots.empty?
    raise error("no refresh-inhibit rule") unless @refresh
    raise error("no cycle rows") if @cycles.empty?

    entries = (0...ADDRESSES).select { |a| @dispatch_entries[a] }
    Table.new(fields: @fields.freeze, roots: roots.freeze,
              dispatch_entries: entries.freeze,
              zeros: @zeros.freeze, requirements: @requirements.freeze,
              refresh_cm: @refresh[0].freeze,
              refresh_sprint: @refresh[1].freeze, cycles: @cycles.freeze)
  end

  # Each citation is a comma-separated list of references: ID or
  # ID:LOCATION, where ID is a declared source, or a bare LOCATION in the
  # source of the reference before it. After the first item, an item that
  # reads as a location is one; source refuses an ID that would read so,
  # so the 29 of "SEQSCH:sheet12,29" can only be a location.
  def check_cites
    @cites.each do |line, text|
      @line = line
      text.split(",", -1).each_with_index do |item, i|
        next if i.positive? && item.match?(CITE_LOCATION_RE)

        id = item[CITE_ID_RE, 1] or raise error("bad citation #{text}")
        raise error("cite of undeclared source #{id}") unless @sources[id]
      end
    end
  end

  # Every cycle-rule result must be a CLK-CNTL code the table defines.
  def check_cycle_results
    clk = @fields[CYCLE]
    @cycles.zip(@cycle_lines).each do |row, line|
      next if row.result.nil? || clk.codes.key?(row.result)

      @line = line
      raise error("result #{row.result} is not a #{CYCLE} code")
    end
  end

  def check_required_fields
    USED_FIELDS.each do |n|
      raise error("the table defines no field #{n}") unless @fields[n]
    end
    sequencer = @fields[SEQUENCER]
    raise error("SEQ-I must define all #{1 << sequencer.width} codes") unless
      sequencer.codes.size == 1 << sequencer.width
    sequencer.codes.each_value do |c|
      raise error("SEQ-I code #{c.name} has no known flow=") unless
        FLOWS.key?(c.attributes["flow"])
    end
    @fields[CYCLE].codes.each_value do |c|
      ticks = c.attributes["ticks"]
      raise error("CLK-CNTL code #{c.name} has no ticks= from 1 to 255") unless
        ticks&.match?(/\A\d{1,3}\z/) && (1..255).cover?(ticks.to_i)
    end
    raise error("no BR-CNTL code has cond=false") unless
      @fields[CONDITION].codes.each_value.any? do |c|
        c.attributes["cond"] == "false"
      end
    raise error("no #{ALU_DEST} code has y=a") unless
      @fields[ALU_DEST].codes.each_value.any? { |c| c.attributes["y"] == "a" }
    raise error("no parity field") unless
      @fields.each_value.any? { |f| f.kind == "parity" }
  end
end

def parse_table(path)
  TableReader.new(path).read(read_file(path))
end

# ---------------------------------------------------------------------
# Decoding and control flow

# One control-store address map over the image's pool.
class Layout
  attr_reader :name, :out_of_range

  def initialize(name, image)
    @name = name
    @map = image.maps.fetch(name)
    @words = image.words
    @out_of_range = @map.count { |i| i != UNUSED && i >= @words.size }
  end

  # The microword at address, or nil if the address is not mapped.
  def word(address)
    return nil unless address.between?(0, ADDRESSES - 1)

    i = @map[address]
    i == UNUSED || i >= @words.size ? nil : @words[i]
  end

  def pool_index(address)
    @map[address]
  end

  def mapped
    @mapped ||= (0...ADDRESSES).select { |a| word(a) }
  end
end

# The meaning the checks give to field values, all taken from the table.
# Every code the checks name is resolved here, once; a table without one is
# refused.
class Decoder
  attr_reader :table, :dispatch_register, :ififo_upper, :jmap, :force_trap,
              :no_refresh

  def initialize(table)
    @table = table
    @fields = table.fields
    @false_codes = field(CONDITION).codes.each_value.filter_map do |c|
      c.value if c.attributes["cond"] == "false"
    end
    @flows = field(SEQUENCER).codes.transform_values do |c|
      FLOWS.fetch(c.attributes["flow"])
    end
    @na = field(NEXT_ADDRESS)
    @na_format = resolve(SELECTOR, "NA")
    @dispatch_bus = resolve(BRANCH_BUS, "DISPATCH")
    @dispatch_register = resolve(Y_DEST, "DISPATCH")
    @ififo_upper = resolve(D_SOURCE, "IFIFO-UPPER")
    @jmap = resolve(SEQUENCER, "JMAP")
    @force_trap = resolve(CONTROL_A, "FORCE-TRAP")
    @no_refresh = resolve(REFRESH, "NO-REFRESH-ALLOWED")
    @y_from_alu = resolve(Y_SOURCE, "ALU")
    @source_d_zero = resolve(ALU_SOURCE, "DZ")
    @passing = [resolve(ALU_FUNCTION, "OR"), resolve(ALU_FUNCTION, "EXOR")]
    @add = resolve(ALU_FUNCTION, "ADD")
    @y_is_a = field(ALU_DEST).codes.each_value.filter_map do |c|
      c.value if c.attributes["y"] == "a"
    end
  end

  def field(name)
    @fields.fetch(name) do
      raise InputError, "the table defines no field #{name}"
    end
  end

  def value(word, field_name)
    field(field_name).extract(word)
  end

  def present?(word, field)
    field.when_field.nil? ||
      field.when_values.include?(value(word, field.when_field))
  end

  def mnemonic(field_name, value)
    field(field_name).codes[value]&.name
  end

  # :never, :always or :maybe: whether the branch condition can hold.
  def condition(word)
    return :maybe unless @false_codes.include?(value(word, CONDITION))

    value(word, INVERT) == 1 ? :always : :never
  end

  # The successors the word's SEQ-I flow class allows. A successor that
  # needs the condition to hold, or to fail, is left out when it cannot.
  def flow(word)
    condition = condition(word)
    @flows.fetch(value(word, SEQUENCER)).call(condition != :never,
                                              condition != :always)
  end

  def dispatch_branch?(word)
    flow(word).bus && value(word, BRANCH_BUS) == @dispatch_bus
  end

  # The next-address field as the branch-address bus carries it, or nil
  # when the bus carries the dispatch register or is not used.
  def branch_target(word)
    return nil unless flow(word).bus
    return nil if value(word, BRANCH_BUS) == @dispatch_bus

    @na.extract(word)
  end

  # Whether LIT-VERT is NA, the literal format that gives bits 32-49 to
  # the next address alone.
  def next_address_format?(word)
    value(word, SELECTOR) == @na_format
  end

  # The addresses known before run time that can follow the word at
  # address: the word after it, address 0, and the branch target if it is
  # a control-store address.
  def static_successors(word, address)
    f = flow(word)
    return [0] if f.zero

    list = []
    list << address + 1 if f.fall && address + 1 < ADDRESSES
    target = branch_target(word)
    list << target if target && target < ADDRESSES
    list
  end

  # The CLK-CNTL code the cycle-length rule gives, nil when it gives none,
  # or :unmatched when no row applies.
  def rule_cycle(word)
    cm = value(word, CM_OP)
    sprint = value(word, SPRINT_OP)
    row = @table.cycles.find do |r|
      r.cm.include?(cm) && r.sprint.include?(sprint) &&
        r.conditions.all? { |n, v| value(word, n) == v }
    end
    row ? row.result : :unmatched
  end

  # The cycle length of a CLK-CNTL code, or nil for an undefined code.
  def ticks(clk_code)
    field(CYCLE).codes[clk_code]&.attributes&.fetch("ticks")&.to_i
  end

  def refresh_inhibited?(word)
    @table.refresh_cm.include?(value(word, CM_OP)) ||
      @table.refresh_sprint.include?(value(word, SPRINT_OP))
  end

  # Whether the word's Y bus carries the D bus unchanged: R = D, S = 0, a
  # function that passes R, and a destination whose Y output is F, not the
  # A-port register (a code without the table's y=a). This is the Am2901
  # datapath; the tool does not model other ways to pass D.
  def passes_d_to_y?(word)
    passing = @passing + (value(word, CARRY_IN).zero? ? [@add] : [])
    value(word, Y_SOURCE) == @y_from_alu &&
      value(word, ALU_SOURCE) == @source_d_zero &&
      passing.include?(value(word, ALU_FUNCTION)) &&
      !@y_is_a.include?(value(word, ALU_DEST))
  end

  # "NAME=VALUE(MNEMONIC)" for the fields show prints.
  def describe(word)
    @fields.each_value.filter_map do |f|
      next unless present?(word, f)

      v = f.extract(word)
      next if v.zero? && !f.shown_when_zero

      text = value_text(f.width, v)
      label = f.codes[v]&.name
      label ? "#{f.name}=#{text}(#{label})" : "#{f.name}=#{text}"
    end.join(" ")
  end

  # The word's undefined codes, set reserved bits and broken constraints,
  # in table order: the undefined codes field by field, then the zero
  # rules, then the requires rules.
  def faults(word)
    undefined_codes(word) + reserved_bits(word) + broken_rules(word)
  end

  # The comment show prints after the word: the clauses of its faults and,
  # when its parity is even, "even parity", separated by "; "; nil when it
  # has neither.
  def explain(word)
    clauses = faults(word).map(&:clause)
    clauses << "even parity" if word.to_s(2).count("1").even?
    clauses.empty? ? nil : clauses.join("; ")
  end

  private

  def undefined_codes(word)
    @fields.each_value.filter_map do |f|
      next unless f.kind == "enum" && present?(word, f)

      v = f.extract(word)
      next if f.codes.key?(v)

      Fault.new(:undefined, "#{f.name}=#{v}",
                "#{f.name} holds #{value_text(f.width, v)}, which no code " \
                "defines")
    end
  end

  def reserved_bits(word)
    @table.zeros.filter_map do |z|
      selector = field(z.when_field)
      v = selector.extract(word)
      next unless z.when_values.include?(v)

      width = z.last - z.first + 1
      bits = (word >> z.first) & ((1 << width) - 1)
      next if bits.zero?

      set = if width == 1 then "bit #{z.first} is set"
            else "bits #{z.first}-#{z.last} hold #{value_text(width, bits)}"
            end
      Fault.new(:reserved, "bits #{z.first}-#{z.last} with #{z.when_field}=#{v}",
                "#{set}, which #{z.when_field} " \
                "#{value_text(selector.width, v)} reserves")
    end
  end

  def broken_rules(word)
    @table.requirements.filter_map do |r|
      premise = field(r.if_field)
      consequence = field(r.then_field)
      given = premise.extract(word)
      found = consequence.extract(word)
      next unless r.if_values.include?(given)
      next if r.then_values.include?(found)

      Fault.new(:violated, "#{r.if_field}=#{given} with #{r.then_field}=#{found}",
                "#{r.if_field} #{value_text(premise.width, given)} requires " \
                "#{r.then_field} " \
                "#{alternatives(consequence.width, r.then_values)}, not " \
                "#{value_text(consequence.width, found)}")
    end
  end

  # A value as show renders a field of this width: decimal up to 4 bits,
  # otherwise "0x" and lowercase hexadecimal.
  def value_text(width, value)
    width > 4 ? format("0x%x", value) : value.to_s
  end

  # "a", "a or b", "a, b or c": the values in ascending order, without
  # repeats, each rendered as a value of this width.
  def alternatives(width, values)
    texts = values.uniq.sort.map { |v| value_text(width, v) }
    return texts.first if texts.size == 1

    "#{texts[0..-2].join(', ')} or #{texts.last}"
  end

  def resolve(field_name, code_name)
    code = field(field_name).code_named(code_name)
    unless code
      raise InputError, "the table's #{field_name} has no code #{code_name}"
    end

    code.value
  end
end

# ---------------------------------------------------------------------
# Reachability

# Words reached by static successors from a growing set of roots.
class Reach
  attr_reader :counter_transfers, :dispatch_transfers, :unmapped_roots

  def initialize(layout, decoder)
    @layout = layout
    @decoder = decoder
    @seen = Array.new(ADDRESSES, false)
    @count = 0
    @counter_transfers = []
    @dispatch_transfers = []
    @unmapped_roots = []
  end

  def addresses
    (0...ADDRESSES).select { |a| @seen[a] }
  end

  # Add roots and everything they reach; return the reachable count.
  def add(roots)
    queue = []
    roots.each do |a|
      if @layout.word(a).nil?
        @unmapped_roots << a
      elsif !@seen[a]
        @seen[a] = true
        queue << a
      end
    end
    until queue.empty?
      address = queue.shift
      @count += 1
      word = @layout.word(address)
      @counter_transfers << address if @decoder.flow(word).counter
      @dispatch_transfers << address if @decoder.dispatch_branch?(word)
      @decoder.static_successors(word, address).each do |s|
        next if @seen[s] || @layout.word(s).nil?

        @seen[s] = true
        queue << s
      end
    end
    @count
  end
end

def dispatch_codes(entries)
  entries.map(&:dispatch).select { |c| c.positive? && c < ADDRESSES }.uniq
end

def routine_starts(entries, layout_name)
  entries.flat_map { |e| e.place(layout_name).starts }.uniq
end

# The routines of one layout by address range. The ranges must not
# overlap, so the routine holding an address is found exactly; a symbol
# file whose ranges overlap is refused.
class RoutineIndex
  def initialize(entries, layout_name)
    @ranges = entries.filter_map do |e|
      range = e.place(layout_name).range
      [range, e.name] if range
    end.sort_by { |range, name| [range.first, range.last, name] }
    @ranges.each_cons(2) do |(a, a_name), (b, b_name)|
      next if a.last < b.first

      raise InputError, "routines #{a_name} (#{a.first}-#{a.last}) and " \
                        "#{b_name} (#{b.first}-#{b.last}) overlap in the " \
                        "#{layout_name} layout"
    end
    @firsts = @ranges.map { |range, _| range.first }
  end

  # The [range, name] of the routine holding address, or nil.
  def routine_at(address)
    i = @firsts.bsearch_index { |first| first > address } || @firsts.size
    return nil if i.zero?

    candidate = @ranges[i - 1]
    candidate[0].cover?(address) ? candidate : nil
  end

  def name_at(address)
    routine_at(address)&.last || "?"
  end
end

# The words reachable in layout from the table's roots, then also from the
# symbol file's dispatch codes, then also from its routine entries. Returns
# the Reach and the reachable count after each of the three steps.
def reach_all(layout, decoder, entries)
  reach = Reach.new(layout, decoder)
  counts = [decoder.table.roots, dispatch_codes(entries),
            routine_starts(entries, layout.name)].map { |r| reach.add(r) }
  [reach, counts]
end

# Address sets the criteria are evaluated over: the reachable words and
# every mapped word. A criterion passes only if it holds over both.
# Scopes#map visits the reachable words first.
Scope = Data.define(:name, :addresses)
Scopes = Data.define(:reachable, :mapped) do
  def map(&block)
    [reachable, mapped].map(&block)
  end
end

def scopes_of(layout, reach)
  Scopes.new(Scope.new("reachable", reach.addresses),
             Scope.new("mapped", layout.mapped))
end

# ---------------------------------------------------------------------
# Report helpers

# The first SHOWN of addresses, a list or a FoundAt, and ", ..." when
# there are more.
def examples(addresses)
  shown = addresses.first(SHOWN).map(&:to_s).join(", ")
  addresses.size > SHOWN ? "#{shown}, ..." : shown
end

# " (examples)" after a count, or nothing when there are none.
def example_suffix(addresses)
  addresses.empty? ? "" : " (#{examples(addresses)})"
end

def percent(part, whole)
  whole.zero? ? "n/a" : format("%.1f%%", 100.0 * part / whole)
end

def verdict(ok)
  ok ? "PASS" : "FAIL"
end

# The set bits of mask as "a-b, c" ranges, or "none".
def bit_ranges(mask)
  bits = (0...WORD_BITS).select { |b| mask[b] == 1 }
  return "none" if bits.empty?

  bits.slice_when { |a, b| b != a + 1 }
      .map { |run| run.size == 1 ? run.first.to_s : "#{run.first}-#{run.last}" }
      .join(", ")
end

# ---------------------------------------------------------------------
# Criterion 1

# The addresses whose overlay selector holds a code the table does not
# define.
def undefined_selectors(layout, decoder, addresses)
  field = decoder.field(SELECTOR)
  addresses.reject { |a| field.codes.key?(field.extract(layout.word(a))) }
end

# Criterion 1 over one scope: how often each LIT-VERT value occurs, and the
# addresses with an undefined value.
SelectorTally = Data.define(:scope, :histogram, :undefined)

# Returns whether criterion 1 passes.
def criterion1(layout, decoder, scopes)
  field = decoder.field(SELECTOR)
  tallies = scopes.map do |scope|
    histogram = scope.addresses.map { |a| field.extract(layout.word(a)) }.tally
    SelectorTally.new(scope, histogram,
                      undefined_selectors(layout, decoder, scope.addresses))
  end
  ok = tallies.all? { |t| t.undefined.empty? }
  puts "criterion 1 (#{SELECTOR} is a defined code, " \
       "#{field.codes.keys.sort.join(',')}): #{verdict(ok)}"
  tallies.each do |t|
    counts = t.histogram.sort.map { |v, c| "#{v}:#{c}" }.join(" ")
    puts "  #{t.scope.name}: #{counts}; undefined in #{t.undefined.size}" \
         "#{example_suffix(t.undefined)}"
  end
  selector_control(layout, decoder, scopes.reachable)
  ok
end

# 3-bit positions at which no reachable word holds 7: how many places
# criterion 1 could be passed by a wrong selector position.
def selector_control(layout, decoder, scope)
  width = decoder.field(SELECTOR).width
  top = (1 << width) - 1
  positions = (0..(WORD_BITS - width)).select do |p|
    scope.addresses.none? { |a| ((layout.word(a) >> p) & top) == top }
  end
  puts "  control: #{positions.size} of #{WORD_BITS - width + 1} " \
       "#{width}-bit positions never hold #{top} in #{scope.name} words: " \
       "#{positions.join(' ')}"
end

# ---------------------------------------------------------------------
# Criterion 2

# The addresses where one criterion-2 finding occurs, as the report shows
# them: how many there are (size) and the first SHOWN of them (kept).
# Keeping no more bounds what each finding holds, so that a table of many
# rules cannot make criterion 2 hold every address once per finding.
class FoundAt
  attr_reader :size, :kept

  def initialize
    @size = 0
    @kept = []
  end

  def <<(address)
    @kept << address if @kept.size < SHOWN
    @size += 1
    self
  end

  # The first count addresses, as for a list; at most SHOWN are kept.
  def first(count)
    @kept.first(count)
  end
end

# Criterion 2's findings over addresses, by category. Each category maps a
# label to a FoundAt of the addresses where it occurs: :undefined, enum
# values the table does not define; :reserved, documented reserved bits
# found set; :violated, broken constraints; :spare, spare fields found set
# (reported, not a failure: a spare bit may be used, for example as a
# trigger). Each address is counted once per finding: the scopes list each
# address once, and a word's faults name each finding once, since a field
# is defined once and the table reader refuses a rule that repeats an
# earlier rule's finding.
def reserved_findings(layout, decoder, addresses)
  findings = %i[undefined reserved violated spare].to_h do |category|
    [category, Hash.new { |h, k| h[k] = FoundAt.new }]
  end
  addresses.each do |a|
    word = layout.word(a)
    decoder.faults(word).each { |f| findings[f.category][f.label] << a }
    decoder.table.fields.each_value do |f|
      findings[:spare][f.name] << a if
        f.kind == "spare" && decoder.present?(word, f) && f.extract(word) != 0
    end
  end
  findings
end

# Whether reserved_findings found nothing that fails criterion 2.
def reserved_clean?(findings)
  %i[undefined reserved violated].all? { |c| findings[c].empty? }
end

# Returns whether criterion 2 passes.
def criterion2(layout, decoder, scopes)
  results = scopes.map do |s|
    [s, reserved_findings(layout, decoder, s.addresses)]
  end
  ok = results.all? { |_, findings| reserved_clean?(findings) }
  puts "criterion 2 (no undefined code, reserved bit or broken " \
       "constraint): #{verdict(ok)}"
  results.each do |scope, findings|
    counts = findings.map { |category, h| "#{category} #{h.size}" }
    puts "  #{scope.name}: #{counts.join(', ')}"
    findings.each do |category, h|
      h.sort_by { |label, _| label }.each do |label, found|
        puts "    #{category} #{label}: #{found.size} (#{examples(found)})"
      end
    end
  end
  ok
end

# ---------------------------------------------------------------------
# Criterion 3

# Criterion 3's findings over a set of words, each a list of branching
# words: targets, every word that branches through NA-SF; wide, targets
# above 16 bits; unmapped, targets at unmapped addresses; fall_unmapped,
# words that fall through into an unmapped address; other_format, branches
# whose LIT-VERT is not NA; foreign, targets outside the branching word's
# routine that are not a routine entry either.
BranchFindings = Data.define(:targets, :wide, :unmapped, :fall_unmapped,
                             :other_format, :foreign) do
  # Criterion 3 as stated: no wide or unmapped target, no fall-through.
  def mapped?
    wide.empty? && unmapped.empty? && fall_unmapped.empty?
  end

  # The weaker form the controls also report: targets only.
  def targets_mapped?
    wide.empty? && unmapped.empty?
  end

  def share(list)
    percent(list.size, targets.size)
  end
end

def branch_findings(layout, decoder, addresses, routines, starts)
  targets = []
  wide = []
  unmapped = []
  fall_unmapped = []
  other_format = []
  foreign = []
  addresses.each do |a|
    word = layout.word(a)
    fall_unmapped << a if decoder.flow(word).fall && layout.word(a + 1).nil?
    target = decoder.branch_target(word)
    next unless target

    targets << a
    other_format << a unless decoder.next_address_format?(word)
    if target >= ADDRESSES then wide << a
    elsif layout.word(target).nil? then unmapped << a
    end
    own = routines.routine_at(a)&.first
    foreign << a unless own&.cover?(target) || starts.include?(target)
  end
  BranchFindings.new(targets: targets, wide: wide, unmapped: unmapped,
                     fall_unmapped: fall_unmapped, other_format: other_format,
                     foreign: foreign)
end

# Criterion 3's findings over each scope of layout, in scope order.
def scope_branch_findings(layout, decoder, scopes, entries)
  routines = RoutineIndex.new(entries, layout.name)
  starts = routine_starts(entries, layout.name).to_h { |a| [a, true] }
  scopes.map do |scope|
    branch_findings(layout, decoder, scope.addresses, routines, starts)
  end
end

# Returns whether criterion 3 passes.
def criterion3(layout, decoder, scopes, entries)
  findings = scope_branch_findings(layout, decoder, scopes, entries)
  ok = findings.all?(&:mapped?)
  puts "criterion 3 (branch targets and fall-through land on mapped " \
       "control-store addresses): #{verdict(ok)}"
  scopes.map(&:name).zip(findings).each do |name, f|
    puts "  #{name}: #{f.targets.size} words branch through " \
         "#{NEXT_ADDRESS}; above 16 bits #{f.wide.size}; unmapped " \
         "#{f.unmapped.size}; fall-through to unmapped #{f.fall_unmapped.size}"
    puts "    #{SELECTOR} other than NA: " \
         "#{f.other_format.size} (#{f.share(f.other_format)})" \
         "#{example_suffix(f.other_format)}"
    puts "    target outside its routine and not a routine entry: " \
         "#{f.foreign.size} (#{f.share(f.foreign)})" \
         "#{example_suffix(f.foreign)}"
    { wide: f.wide, unmapped: f.unmapped,
      fall_unmapped: f.fall_unmapped }.each do |label, list|
      puts "    #{label}: #{examples(list)}" unless list.empty?
    end
  end
  coverage = percent(scopes.reachable.addresses.size,
                     scopes.mapped.addresses.size)
  puts "  control: reachable words are #{coverage} of mapped words"
  ok
end

# ---------------------------------------------------------------------
# Criterion 4

# :agree, :longer or :shorter (the image against the rule), :none when the
# rule gives no length, :unmatched when no row applies, :undefined when the
# image holds an undefined CLK-CNTL code.
def cycle_outcome(decoder, expected, actual)
  return :none if expected.nil?
  return :unmatched if expected == :unmatched
  return :undefined if decoder.ticks(actual).nil?

  case decoder.ticks(actual) <=> decoder.ticks(expected)
  when 0 then :agree
  when 1 then :longer
  else :shorter
  end
end

# "CM/SPRINT: rule N ticks, image M ticks", the key differences are
# grouped by.
def difference_label(decoder, word, expected, actual)
  cm = decoder.mnemonic(CM_OP, decoder.value(word, CM_OP)) || "cm?"
  sprint = decoder.mnemonic(SPRINT_OP, decoder.value(word, SPRINT_OP)) ||
           "sprint?"
  rule = expected == :unmatched ? "no row" : "#{decoder.ticks(expected)} ticks"
  image = decoder.ticks(actual)
  "#{cm}/#{sprint}: rule #{rule}, image " \
    "#{image ? "#{image} ticks" : "code #{actual}"}"
end

def refresh_agrees?(decoder, word)
  (decoder.value(word, REFRESH) == decoder.no_refresh) ==
    decoder.refresh_inhibited?(word)
end

# Outcome counts, differing words grouped by label and by routine, and the
# words whose REF-CNTL disagrees with the refresh-inhibit rule.
CycleTally = Data.define(:counts, :differences, :by_routine, :refresh_bad) do
  def compared
    counts[:agree] + counts[:longer] + counts[:shorter] + counts[:undefined]
  end
end

def cycle_tally(layout, decoder, addresses, routines)
  counts = Hash.new(0)
  differences = Hash.new { |h, k| h[k] = [] }
  by_routine = Hash.new(0)
  refresh_bad = []
  addresses.each do |a|
    word = layout.word(a)
    refresh_bad << a unless refresh_agrees?(decoder, word)
    expected = decoder.rule_cycle(word)
    actual = decoder.value(word, CYCLE)
    outcome = cycle_outcome(decoder, expected, actual)
    counts[outcome] += 1
    next if %i[agree none].include?(outcome)

    differences[difference_label(decoder, word, expected, actual)] << a
    by_routine[routines.name_at(a)] += 1
  end
  CycleTally.new(counts, differences, by_routine, refresh_bad)
end

# Fraction of [word, ticks] pairs whose CLK-CNTL-sized field at bit
# position p maps to the expected ticks.
def tick_agreement(decoder, pairs, p)
  mask = (1 << decoder.field(CYCLE).width) - 1
  pairs.count { |w, t| decoder.ticks((w >> p) & mask) == t }.fdiv(pairs.size)
end

# The agreement two independent tick distributions reach by chance: the
# CLK-CNTL ticks of the words in pairs against the rule's ticks.
def chance_agreement(decoder, pairs)
  clk = decoder.field(CYCLE)
  image_ticks = pairs.map { |w, _| decoder.ticks(clk.extract(w)) }.tally
  rule_ticks = pairs.map { |_, t| t }.tally
  image_ticks.sum { |t, n| n * rule_ticks.fetch(t, 0) }.fdiv(pairs.size**2)
end

# One comparison set of the criterion-4 controls: the agreement at the
# field's own position, the chance agreement, and the best agreement at any
# other bit position with that position. The field's position is pinned
# when its agreement exceeds both.
PositionControl = Data.define(:label, :size, :own, :chance, :best,
                              :best_position) do
  def pinned?
    own > chance && own > best
  end
end

# The criterion-4 controls over one scope: a PositionControl for the words
# the rule gives a length for and, because most words get the rule's most
# common result, another for the words that get any other result. Empty
# when the rule gives no length.
def cycle_controls(layout, decoder, scope)
  pairs = scope.addresses.filter_map do |a|
    word = layout.word(a)
    expected = decoder.rule_cycle(word)
    [word, decoder.ticks(expected)] if expected.is_a?(Integer)
  end
  return [] if pairs.empty?

  clk = decoder.field(CYCLE)
  common = pairs.map { |_, t| t }.tally.max_by { |t, n| [n, -t] }.first
  others = (0..(WORD_BITS - clk.width)).reject { |p| p == clk.first }
  sets = [["#{scope.name} words", pairs],
          ["#{scope.name} words the rule gives other than #{common} ticks",
           pairs.reject { |_, t| t == common }]]
  sets.reject { |_, set| set.empty? }.map do |label, set|
    best, position = others.map { |p| [tick_agreement(decoder, set, p), p] }.max
    own = tick_agreement(decoder, set, clk.first)
    PositionControl.new(label: label, size: set.size, own: own,
                        chance: chance_agreement(decoder, set), best: best,
                        best_position: position)
  end
end

# Criterion 4 over one scope: the comparison with the rule and the
# controls.
CycleResult = Data.define(:scope, :tally, :controls) do
  def pinned?
    !controls.empty? && controls.all?(&:pinned?)
  end
end

# Criterion 4 asks whether the cycle-length field is pinned: in each scope,
# its agreement with the assembler's rule must exceed the chance agreement
# and the agreement at every other bit position, both over all words the
# rule gives a length for and over those it gives other than its most
# common length. Strict equality with the rule is reported, not required:
# the microcode sources set some cycle lengths explicitly. Returns whether
# criterion 4 passes.
def criterion4(layout, decoder, scopes, entries)
  routines = RoutineIndex.new(entries, layout.name)
  results = scopes.map do |s|
    CycleResult.new(s, cycle_tally(layout, decoder, s.addresses, routines),
                    cycle_controls(layout, decoder, s))
  end
  ok = results.all?(&:pinned?)
  reachable = results.first.tally # Scopes#map gives the reachable first
  puts "criterion 4 (#{CYCLE} agrees with the cycle-length rule more often " \
       "than chance and than at any other bit position): #{verdict(ok)}; " \
       "strict agreement over reachable words " \
       "#{percent(reachable.counts[:agree], reachable.compared)}"
  results.each { |r| report_cycle_result(decoder, r) }
  ok
end

def report_cycle_result(decoder, result)
  name = result.scope.name
  t = result.tally
  c = t.counts
  puts "  #{name}: rule gives a length for #{t.compared}: agree " \
       "#{c[:agree]}, image longer #{c[:longer]}, image shorter " \
       "#{c[:shorter]}, undefined code #{c[:undefined]}; rule gives none " \
       "#{c[:none]}; no row #{c[:unmatched]}"
  t.differences.sort_by { |k, v| [-v.size, k] }.first(SHOWN).each do |k, v|
    puts "    #{k}: #{v.size} (#{examples(v)})"
  end
  top = t.by_routine.sort_by { |k, v| [-v, k] }.first(SHOWN)
  puts "    most differences in: " +
       top.map { |k, v| "#{k} #{v}" }.join(", ") unless top.empty?
  puts "  #{name}: #{REFRESH} disagrees with the refresh-inhibit " \
       "rule in #{t.refresh_bad.size}#{example_suffix(t.refresh_bad)}"
  result.controls.each do |x|
    puts format("  control, %s (%d): bit %d %.1f%%, chance %.1f%%, best " \
                "other position bit %d %.1f%%", x.label, x.size,
                decoder.field(CYCLE).first, 100 * x.own, 100 * x.chance,
                x.best_position, 100 * x.best)
  end
end

# ---------------------------------------------------------------------
# Criterion 5

# Breadth-first search from start over static successors for the nearest
# word that branches through the dispatch register. Returns the address
# path, or nil if none is found within MAX_SEARCH words.
def dispatch_path(layout, decoder, start)
  return nil if layout.word(start).nil?

  parent = { start => nil }
  queue = [start]
  until queue.empty? || parent.size > MAX_SEARCH
    address = queue.shift
    word = layout.word(address)
    if decoder.dispatch_branch?(word)
      path = [address]
      path.unshift(parent[path.first]) while parent[path.first]
      return path
    end
    decoder.static_successors(word, address).each do |s|
      next if parent.key?(s) || layout.word(s).nil?

      parent[s] = address
      queue << s
    end
  end
  nil
end

# The last word on path that loads the dispatch register, and whether it
# loads input-FIFO bits 31:20 unchanged; returns [ok, description]. Only
# this one shortest path is examined, not every path to the branch.
def dispatch_load(layout, decoder, path)
  at = path.reverse.find do |a|
    decoder.value(layout.word(a), Y_DEST) == decoder.dispatch_register
  end
  return [false, "no load of the dispatch register on the path"] unless at

  word = layout.word(at)
  source = decoder.value(word, D_SOURCE)
  upper = source == decoder.ififo_upper
  passes = decoder.passes_d_to_y?(word)
  [upper && passes,
   "loaded at #{at} from #{D_SOURCE}=" \
   "#{decoder.mnemonic(D_SOURCE, source) || source}, " \
   "#{passes ? 'passed unchanged' : 'not passed unchanged'} through the ALU"]
end

# Report the path from start to its dispatch branch; return whether the
# branch can be taken and the register holds input-FIFO bits 31:20.
def report_dispatch_entry(layout, decoder, start)
  path = dispatch_path(layout, decoder, start)
  unless path
    puts "  from #{start}: FAIL; no branch through the dispatch register " \
         "within #{MAX_SEARCH} words"
    return false
  end
  branch = layout.word(path.last)
  seq = decoder.mnemonic(SEQUENCER, decoder.value(branch, SEQUENCER))
  condition = decoder.condition(branch)
  loaded, load_text = dispatch_load(layout, decoder, path)
  ok = loaded && condition != :never
  puts "  from #{start}: #{verdict(ok)}; path #{path.join(' ')}; #{seq} " \
       "through the dispatch register at #{path.last} (condition " \
       "#{condition}); #{load_text}"
  ok
end

def traps?(decoder, word)
  decoder.value(word, CONTROL_A) == decoder.force_trap
end

# What the table entry for one coded routine holds: :jumps (a JMAP to the
# routine's first address), :traps (a forced trap, for a routine absent
# from the layout), :unmapped or :other.
def table_entry_kind(layout, decoder, entry)
  word = layout.word(entry.dispatch)
  return :unmapped if word.nil?

  place = entry.place(layout.name)
  if place.present?
    jumps = decoder.value(word, SEQUENCER) == decoder.jmap &&
            decoder.branch_target(word) == place.first
    return jumps ? :jumps : :other
  end
  traps?(decoder, word) ? :traps : :other
end

# The bits that differ among the words at addresses, as a mask.
def varying_bits(layout, addresses)
  words = addresses.map { |a| layout.word(a) }
  words.reduce(0) { |mask, w| mask | (w ^ words.first) }
end

# Whether each dispatch-table entry jumps to its routine's first address,
# or forces a trap when the routine is absent from this layout; and which
# bits differ among the entries of each kind. Returns whether the table
# holds no other entries and the jumps differ only in the next-address and
# parity fields.
def report_dispatch_table(layout, decoder, entries)
  coded = entries.select { |e| e.dispatch.positive? && e.dispatch < ADDRESSES }
  tally = Hash.new { |h, k| h[k] = [] }
  coded.each { |e| tally[table_entry_kind(layout, decoder, e)] << e.dispatch }
  codes = coded.map(&:dispatch)
  puts "  dispatch table: #{coded.size} coded routines " \
       "(#{codes.size - codes.uniq.size} duplicate codes); jump to the " \
       "first address #{tally[:jumps].size}; trap (routine absent from " \
       "this layout) #{tally[:traps].size}; other #{tally[:other].size}; " \
       "unmapped #{tally[:unmapped].size}"
  puts "    other: #{examples(tally[:other])}" unless tally[:other].empty?
  return false if codes.empty?

  uncoded = (codes.min..codes.max).to_a - codes
  uncoded_traps, uncoded_other = uncoded.partition do |a|
    word = layout.word(a)
    word && traps?(decoder, word)
  end
  puts "    uncoded addresses in #{codes.min}-#{codes.max}: " \
       "#{uncoded.size}, of which trap #{uncoded_traps.size}" \
       "#{uncoded_other.empty? ? '' : "; others #{examples(uncoded_other)}"}"
  template_ok = report_table_template(layout, decoder, tally[:jumps],
                                      tally[:traps] + uncoded_traps)
  tally[:other].empty? && tally[:unmapped].empty? && template_ok
end

# The table's jumps are one microword template with different addresses:
# only the next-address field and the parity bit may differ among them.
def report_table_template(layout, decoder, jumps, traps)
  parity = decoder.table.fields.each_value.select { |f| f.kind == "parity" }
  allowed = parity.map(&:mask).reduce(decoder.field(NEXT_ADDRESS).mask, :|)
  jump_bits = varying_bits(layout, jumps)
  ok = !jumps.empty? && (jump_bits & ~allowed).zero?
  puts "    bits that differ among the #{jumps.size} jumps: " \
       "#{bit_ranges(jump_bits)}; all within #{NEXT_ADDRESS} and parity: " \
       "#{ok ? 'yes' : 'no'}"
  puts "    bits that differ among the #{traps.size} traps: " \
       "#{bit_ranges(varying_bits(layout, traps))}" unless traps.empty?
  ok
end

# Returns whether criterion 5 passes.
def criterion5(layout, decoder, entries)
  starts = [0, *decoder.table.dispatch_entries].uniq
  puts "criterion 5 (dispatch through the dispatch register on input-FIFO " \
       "bits 31:20):"
  from_zero, *others = starts.map do |s|
    report_dispatch_entry(layout, decoder, s)
  end
  table_ok = report_dispatch_table(layout, decoder, entries)
  ok = from_zero && table_ok
  puts "  criterion 5: #{verdict(ok)} (address 0 path and table); other " \
       "entries #{others.count(true)}/#{others.size} pass"
  ok
end

# ---------------------------------------------------------------------
# Wrong-layout controls

ALL_BITS = (1 << WORD_BITS) - 1

# Bit permutations of a 128-bit microword. Applied to every word of an
# image, each yields a wrong layout the field table can be checked against.
WRONG_LAYOUTS = {
  "rotate right 1" => ->(w) { ((w >> 1) | (w << 127)) & ALL_BITS },
  "rotate left 1" => ->(w) { ((w << 1) | (w >> 127)) & ALL_BITS },
  "bit reversal" => ->(w) { w.to_s(2).rjust(WORD_BITS, "0").reverse.to_i(2) },
  "word order reversed" => lambda { |w|
    (0..3).sum { |k| ((w >> (32 * k)) & 0xffffffff) << (32 * (3 - k)) }
  },
  "halfwords swapped" => lambda { |w|
    (0..7).sum { |k| ((w >> (16 * k)) & 0xffff) << (16 * (k ^ 1)) }
  },
  "rotate 16" => ->(w) { ((w >> 16) | (w << 112)) & ALL_BITS },
  "rotate 64" => ->(w) { ((w >> 64) | (w << 64)) & ALL_BITS }
}.freeze

# Criteria 1-3 on one layout, for the controls table. c1-c3 are the
# verdicts over both scopes, weak_c3 criterion 3 over the reachable words'
# branch targets only, reachable the share of mapped words reachable, and
# findings the criterion-3 findings in each scope.
ControlRow = Data.define(:label, :c1, :c2, :c3, :weak_c3, :reachable,
                         :findings) do
  def rejected?
    !(c1 && c2 && c3)
  end

  # The share of the reachable words' branches in one criterion-3 list.
  def reachable_share(list)
    reachable_findings = findings.first
    reachable_findings.share(reachable_findings.public_send(list))
  end
end

def control_row(label, layout, decoder, entries)
  reach, = reach_all(layout, decoder, entries)
  scopes = scopes_of(layout, reach)
  findings = scope_branch_findings(layout, decoder, scopes, entries)
  c1 = scopes.map { |s| undefined_selectors(layout, decoder, s.addresses) }
             .all?(&:empty?)
  c2 = scopes.map { |s| reserved_findings(layout, decoder, s.addresses) }
             .all? { |f| reserved_clean?(f) }
  ControlRow.new(label: label, c1: c1, c2: c2, c3: findings.all?(&:mapped?),
                 weak_c3: findings.first.targets_mapped?,
                 reachable: percent(scopes.reachable.addresses.size,
                                    scopes.mapped.addresses.size),
                 findings: findings)
end

# The controls table's columns: a heading, a width (negative to left-align)
# and how a row shows in it. One list drives both the heading and the rows.
ControlColumn = Data.define(:heading, :width, :cell)
CONTROL_COLUMNS = [
  ControlColumn.new("permutation", -20, ->(r) { r.label }),
  ControlColumn.new("c1", -4, ->(r) { verdict(r.c1) }),
  ControlColumn.new("c2", -4, ->(r) { verdict(r.c2) }),
  ControlColumn.new("c3", -4, ->(r) { verdict(r.c3) }),
  ControlColumn.new("c3-weak", -7, ->(r) { verdict(r.weak_c3) }),
  ControlColumn.new("rejected", -8, ->(r) { r.rejected? ? "yes" : "no" }),
  ControlColumn.new("reach", 6, ->(r) { r.reachable }),
  ControlColumn.new("not-NA", 6, ->(r) { r.reachable_share(:other_format) }),
  ControlColumn.new("foreign", 7, ->(r) { r.reachable_share(:foreign) }),
  ControlColumn.new("wide/unmapped/fall (mapped)", -27, lambda { |r|
    f = r.findings.last
    "#{f.wide.size}/#{f.unmapped.size}/#{f.fall_unmapped.size}"
  })
].freeze

def control_line(texts)
  CONTROL_COLUMNS.zip(texts).map { |c, t| format("%*s", c.width, t) }
                 .join(" ").rstrip
end

# Criteria 1-3 and the criterion-3 measures for the true layout and for
# each wrong layout of WRONG_LAYOUTS. Returns whether the true layout
# passes and every wrong layout is rejected.
def controls(image, decoder, symbols)
  LAYOUTS.map do |name|
    puts "== layout #{name}: criteria 1-3 on bit-permuted microwords"
    puts control_line(CONTROL_COLUMNS.map(&:heading))
    rows = [control_row("true layout", Layout.new(name, image), decoder,
                        symbols.entries)]
    WRONG_LAYOUTS.each do |label, permute|
      permuted = Image.new(image.maps, image.words.map(&permute))
      rows << control_row(label, Layout.new(name, permuted), decoder,
                          symbols.entries)
    end
    rows.each do |row|
      puts control_line(CONTROL_COLUMNS.map { |c| c.cell.call(row) })
    end
    true_layout, *wrong = rows
    !true_layout.rejected? && wrong.all?(&:rejected?)
  end.all?
end

# ---------------------------------------------------------------------
# Commands

def parity_report(layout, addresses)
  even = addresses.select { |a| layout.word(a).to_s(2).count("1").even? }
  puts "parity: #{addresses.size - even.size} of #{addresses.size} mapped " \
       "words have odd parity" \
       "#{even.empty? ? '' : "; even: #{examples(even)}"}"
end

# Check one layout; returns whether every criterion passes.
def check_layout(layout, decoder, symbols)
  entries = symbols.entries
  mapped = layout.mapped
  puts "== layout #{layout.name}: #{mapped.size} addresses mapped, " \
       "#{layout.out_of_range} map entries outside the pool; symbol file: " \
       "#{entries.size} entries, #{symbols.stray_bytes} non-blank bytes " \
       "outside entries"
  reach, (roots, coded, all) = reach_all(layout, decoder, entries)
  puts "reachable: #{roots} from the roots; #{coded} adding dispatch " \
       "codes; #{all} adding routine entries; #{mapped.size - all} " \
       "mapped words unreached"
  puts "  unmapped roots: #{examples(reach.unmapped_roots)}" unless
    reach.unmapped_roots.empty?
  puts "  run-time transfers in reachable words: dispatch register " \
       "#{reach.dispatch_transfers.size}" \
       "#{example_suffix(reach.dispatch_transfers)}; counter register " \
       "#{reach.counter_transfers.size}" \
       "#{example_suffix(reach.counter_transfers)}"
  scopes = scopes_of(layout, reach)
  verdicts = [criterion1(layout, decoder, scopes),
              criterion2(layout, decoder, scopes),
              criterion3(layout, decoder, scopes, entries),
              criterion4(layout, decoder, scopes, entries),
              criterion5(layout, decoder, entries)]
  parity_report(layout, mapped)
  verdicts.all?
end

def show(layout, decoder, ranges)
  ranges.each do |range|
    range.each do |a|
      word = layout.word(a)
      unless word
        puts format("%5d unmapped", a)
        next
      end
      # Words 3, 2, 1, 0, as hexadecimal.
      words = 3.downto(0).map do |k|
        format("%08x", (word >> (32 * k)) & 0xffffffff)
      end
      puts format("%5d [%d] %s  %s", a, layout.pool_index(a), words.join(" "),
                  decoder.describe(word))
      explanation = decoder.explain(word)
      puts ";   #{explanation}" if explanation
    end
  end
  true
end

def parse_ranges(args)
  args.map do |arg|
    raise InputError, "bad address range #{printable_name(arg)}" unless
      arg.match?(/\A(0x\h{1,5}|\d{1,6})(-(0x\h{1,5}|\d{1,6}))?\z/)

    first, last = arg.split("-", 2).map do |s|
      s.start_with?("0x") ? s[2..].to_i(16) : s.to_i(10)
    end
    last ||= first
    raise InputError, "bad address range #{arg}" unless
      first <= last && last < ADDRESSES

    first..last
  end
end

# The header comment of this file, without its comment marks.
def usage
  lines = File.foreach(__FILE__).drop_while do |line|
    line.start_with?("#!", "# SPDX-") || line.chomp == "#"
  end
  lines.take_while { |line| line.start_with?("#") }
       .map { |line| line.sub(/\A# ?/, "") }.join
end

# Run one command; returns whether it found everything as it should be.
def run(argv)
  command, table, image_path, *rest = argv
  decoder = Decoder.new(parse_table(table))
  image = parse_image(read_file(image_path))
  if command == "show"
    return show(Layout.new(rest[0], image), decoder, parse_ranges(rest[1..]))
  end

  symbols = parse_symbols(read_file(rest[0]))
  raise InputError, "#{rest[0]}: no symbol entries" if symbols.entries.empty?

  if command == "check"
    LAYOUTS.map { |l| check_layout(Layout.new(l, image), decoder, symbols) }
           .all?
  else
    controls(image, decoder, symbols)
  end
end

def main(argv)
  command = argv[0]
  unless (%w[check controls].include?(command) && argv.size == 4) ||
         (command == "show" && argv.size >= 5 && LAYOUTS.include?(argv[3]))
    $stderr.puts usage
    return EXIT_REFUSED
  end
  begin
    run(argv) ? 0 : EXIT_FAILED
  rescue InputError => e
    $stderr.puts "ucdecode.rb: #{e.message}"
    EXIT_REFUSED
  end
rescue StandardError => e # a bug, reported in one line
  first_line = e.message.lines.first&.chomp
  $stderr.puts "ucdecode.rb: unexpected #{e.class}: #{first_line}"
  EXIT_BUG
end

exit main(ARGV) if __FILE__ == $PROGRAM_NAME

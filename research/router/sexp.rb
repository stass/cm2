# SPDX-License-Identifier: BSD-2-Clause
#
# A bounded reader for the quoted lists in TMC's Lisp sources and in the
# output of "lfasl.rb objects", shared by the router research scripts. It
# reads integers, #x integers, symbols and nested lists, and nothing else:
# no form is evaluated. Comments run from ";" to the end of the line.
# parameter() also checks the shape of the list it returns, so a script
# indexes and shifts only values it has checked.

MAX_INPUT = 1 << 20             # bytes read from one file
MAX_DEPTH = 32                  # list nesting the reader accepts
MAX_ITEMS = 4096                # items in one list parameter() accepts
MAX_VALUE = 0xFFFF              # the largest integer parameter() accepts

# Reads one form from text, starting at byte offset start.
class Reader
  def initialize(text, start)
    @text = text
    @pos = start
  end

  def read(depth = 0)
    raise ArgumentError, "lists nest too deeply" if depth > MAX_DEPTH

    skip_blank
    raise ArgumentError, "end of input inside a form" if @pos >= @text.size

    if @text[@pos] == "("
      @pos += 1
      read_list(depth)
    else
      read_atom
    end
  end

  private

  def skip_blank
    loop do
      @pos += 1 while @pos < @text.size && @text[@pos] =~ /\s/
      break unless @pos < @text.size && @text[@pos] == ";"

      @pos += 1 while @pos < @text.size && @text[@pos] != "\n"
    end
  end

  def read_list(depth)
    items = []
    loop do
      skip_blank
      raise ArgumentError, "end of input inside a list" if @pos >= @text.size

      if @text[@pos] == ")"
        @pos += 1
        return items
      end
      items << read(depth + 1)
    end
  end

  def read_atom
    start = @pos
    @pos += 1 while @pos < @text.size && @text[@pos] !~ /[\s()]/
    token = @text[start...@pos]
    case token
    when /\A-?\d+\z/ then Integer(token, 10)
    when /\A#x(\h+)\z/i then Integer(Regexp.last_match(1), 16)
    else token.upcase
    end
  end
end

# The whole file at path, as bytes, refusing one longer than MAX_INPUT.
def read_text(path)
  text = File.open(path, "rb") { |f| f.read(MAX_INPUT + 1) }
  raise ArgumentError, "#{path}: longer than #{MAX_INPUT} bytes" if text.size > MAX_INPUT

  text.force_encoding(Encoding::BINARY)
end

# The quoted list a defparameter gives name, read from the quote on and
# checked against shape: one entry per level of nesting, each the exact
# number of items a list at that level holds, or nil for any number from
# 1 to MAX_ITEMS. The leaves are integers from 0 to MAX_VALUE. The shape
# comes from the script, so the check recurses only as deep as the script
# says, whatever the input holds.
def parameter(text, name, shape)
  at = text.index(/\(defparameter\s+#{Regexp.escape(name)}\s/i)
  raise ArgumentError, "no defparameter of #{name}" unless at

  quote = text.index("'", at)
  raise ArgumentError, "#{name} has no quoted value" unless quote

  value = Reader.new(text, quote + 1).read
  check_shape(value, shape, name)
  value
end

# Raises ArgumentError unless value has the shape parameter() describes.
def check_shape(value, shape, name)
  if shape.empty?
    return if value.is_a?(Integer) && value.between?(0, MAX_VALUE)

    raise ArgumentError, "#{name}: an item is not an integer from 0 to #{MAX_VALUE}"
  end
  count = shape.first
  sizes = count ? count..count : 1..MAX_ITEMS
  unless value.is_a?(Array) && sizes.cover?(value.size)
    raise ArgumentError, "#{name}: a list does not hold #{count || "1 to #{MAX_ITEMS}"} items"
  end

  value.each { |item| check_shape(item, shape.drop(1), name) }
end

#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Assemble the CM-2 book from its sources into a static HTML site.
#
# usage: build-book.rb [-o DIR] [--docs DIR] [--doc KEY=PATH]... [--no-render]
#                      [--strict] [--root DIR]
#
#   -o DIR          output directory (default: build/book), which each build
#                   replaces; check_output_dir states where it may be
#   --docs DIR      the document store holding the PDFs and photographs
#                   that document crops come from (default: $CM2_BOOK_DOCS,
#                   else .chipdocs/raw in the repository)
#   --doc KEY=PATH  use PATH for source KEY ("TS90", or "VMEPH:1" for a
#                   photograph) instead of the store's copy; repeatable
#   --no-render     run no PDF or image tool; crops become placeholders
#   --strict        treat warnings as errors
#   --root DIR      read the inputs from DIR instead of this repository
#
# Inputs: docs/book/OUTLINE.md (title, parts, chapters with their
# questions, and the term introduction map), docs/book/front.html (the
# contents page's introduction), docs/book/chapters/ID.html (one HTML
# fragment per written chapter), docs/book/figures/*.svg (diagrams),
# docs/book/sources.txt (key, SHA-256 and store path of each document a
# crop comes from), docs/book/book.css, docs/cm2-manual.md (whose
# References section is the book's list of sources, and whose sections
# chapters link to), docs/cm2-manual-microcode.md (optional, linked like
# the manual) and docs/research-survey.md (which should record every hash
# in sources.txt).
#
# Output: one page per written chapter, the pages in SITE_PAGES, book.css,
# figures/ and doc-figures/ (crops rendered from the reader's own copies)
# and the stamp file STAMP. OutputDir writes them into a new directory
# that then takes the old site's place.
#
# Trust. The book's own files are written and reviewed with the
# repository. The lints catch a writer's honest mistakes: a term used
# before the reader has met it, a citation key the manual does not list,
# a link or anchor that leads nowhere, a malformed figure, non-ASCII text,
# and anything that would load from outside the site, which loads nothing
# from the network. The one outside input is the reader's copy of each
# historical document: it is hashed against sources.txt as it is copied
# into a private directory, and only that checked copy is handed to
# external tools, which are found on absolute PATH directories, started
# with an argument vector (never a shell) and killed after TOOL_TIMEOUT
# seconds; at most MAX_TOOL_OUTPUT bytes of a tool's output are kept.
# Images of documents are written only into the output directory.
#
# A build reads its inputs, parses and analyses every chapter (so each
# page can number and link to the terms, figures and sections of every
# other), lints the book, renders the crops and writes the site.
#
# Every diagnostic names a place, FILE:LINE (line 1 for a problem with a
# whole file). Exit status: 0 on success; 1 for lint errors (or warnings,
# with --strict), with the site still written so the problems can be
# seen; 2 for a usage error or an input or output that cannot be used;
# 128 + N when stopped by signal N (130 for an interrupt); 3 for an
# internal error, which is a bug.

# Fail clearly under an old Ruby such as macOS's /usr/bin/ruby 2.6, which
# must therefore be able to parse this file: no endless method
# definitions, no pattern matching, no hash shorthand.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "build-book.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "digest"
require "fileutils"
require "open3"
require "optparse"
require "pathname"
require "strscan"
require "tmpdir"

SCRIPT_ROOT = File.expand_path("../..", __dir__)
TOOL_TIMEOUT = 60             # seconds an external tool may run
OUTPUT_GRACE = 5              # seconds to collect a tool's output after exit
MAX_TOOL_OUTPUT = 1 << 20     # bytes kept of a tool's stdout or stderr
MAX_PDF = 512 << 20           # bytes of a PDF we copy; data books reach 90 MB
MAX_IMAGE = 64 << 20          # bytes of a photograph we copy
MAX_PNG = 64 << 20            # bytes a rendered crop may have
MAX_CROP_PIXELS = 40_000_000  # a 600 dpi letter page is about 34 million
STALE_AGE = 3600              # seconds before a killed build's directory goes
DEFAULT_DPI = 150
DPI_RANGE = (50..600).freeze
PNG_SIGNATURE = "\x89PNG\r\n\x1a\n".b
JPEG_SIGNATURE = "\xFF\xD8\xFF".b
# ImageMagick's limits: memory, mapped memory and disk for its pixel
# cache, run time in seconds, and the largest image it accepts.
MAGICK_LIMITS = %w[-limit memory 256MiB -limit map 512MiB -limit disk 1GiB
                   -limit time 60 -limit width 20000 -limit height 20000
                   -limit area 100MP].freeze
# The file in the root of every site the build writes; only a directory
# holding it is ever replaced.
STAMP = ".book-site"
SHA256_RE = /\A\h{64}\z/
KEY_RE = /\A[A-Za-z0-9][A-Za-z0-9-]*\z/ # a key of the manual's References
# A key in sources.txt: a reference key for a PDF, or "KEY:N" for page N
# of a document whose pages are separate photographs (JPEG files).
SOURCE_KEY_RE = /\A[A-Za-z0-9][A-Za-z0-9-]*(?::[1-9]\d{0,4})?\z/
ID_RE = /\A[a-z0-9][a-z0-9-]*\z/
SVG_NAME_RE = /\A[a-z0-9][a-z0-9-]*\.svg\z/
PAGE_RE = /\A[1-9]\d{0,4}\z/

class UsageError < StandardError
end

# An input the build cannot use at all, or an output it refuses to write.
class InputError < StandardError
end

# Problems found while building, each placed as "path:line". Errors fail
# the build; warnings fail it with --strict; notes describe the local
# setup (a document copy that is missing) and never fail it.
class Diagnostics
  def initialize
    @messages = []
  end

  def error(where, text)
    @messages << [:error, where, text]
  end

  def warning(where, text)
    @messages << [:warning, where, text]
  end

  def note(where, text)
    @messages << [:note, where, text]
  end

  def count(level)
    @messages.count { |m| m[0] == level }
  end

  def failed?(strict)
    count(:error).positive? || (strict && count(:warning).positive?)
  end

  def print(io)
    @messages.each do |level, where, text|
      io.puts printable("#{where}: #{level}: #{text}")
    end
  end
end

# Text for the terminal: printable ASCII only.
def printable(text)
  text.to_s.scrub("?").gsub(/[^\x20-\x7e\n]/, "?")
end

# ---------------------------------------------------------------------------
# What a chapter may write
# ---------------------------------------------------------------------------

AUTHOR_ELEMENTS = %w[p h2 h3 h4 ul ol li dl dt dd table caption thead tbody
                     tfoot tr th td strong em b i code var sup sub br span
                     div a dfn ref figure figcaption section blockquote pre
                     small].freeze
# Elements that sit inside a line of text, and those that hold only such.
PHRASING_ELEMENTS = %w[a b br code dfn em i ref small span strong sub sup
                       var].freeze
PHRASING_CONTAINERS = (PHRASING_ELEMENTS +
                       %w[p h2 h3 h4 dt caption figcaption pre]).freeze
# Elements that may hold only the listed children (and white space), and
# elements that belong only inside one of the listed parents.
ALLOWED_CHILDREN = {
  "ul" => %w[li], "ol" => %w[li], "dl" => %w[dt dd],
  "table" => %w[caption thead tbody tfoot tr], "thead" => %w[tr],
  "tbody" => %w[tr], "tfoot" => %w[tr], "tr" => %w[th td],
  "figure" => %w[figcaption]
}.freeze
ALLOWED_PARENTS = {
  "li" => %w[ul ol], "dt" => %w[dl], "dd" => %w[dl],
  "tr" => %w[table thead tbody tfoot], "th" => %w[tr], "td" => %w[tr],
  "caption" => %w[table], "thead" => %w[table], "tbody" => %w[table],
  "tfoot" => %w[table], "figcaption" => %w[figure]
}.freeze
# Elements that become links on the page, so cannot sit inside a link.
LINK_ELEMENTS = %w[a ref].freeze

# The documents a chapter may link into, each by the attribute that names
# one of its numbered sections: <a data-manual="4.3"></a>. Only the manual
# is required, since its References section is the book's list of sources.
ManualDocument = Data.define(:attribute, :path, :label, :required)
MANUAL_DOCUMENTS = [
  ManualDocument.new(attribute: "data-manual", path: "docs/cm2-manual.md",
                     label: "manual", required: true),
  ManualDocument.new(attribute: "data-microcode",
                     path: "docs/cm2-manual-microcode.md",
                     label: "microcode companion", required: false)
].freeze
# The attributes that make an <a> a cross-reference to a figure, a chapter
# (or a section of one) or a manual's section.
CROSS_REFERENCE_ATTRIBUTES = (%w[data-fig data-chapter] +
                              MANUAL_DOCUMENTS.map(&:attribute)).freeze

# Attributes a chapter may write: those copied to the page, and those the
# build reads and drops.
OUTPUT_ATTRIBUTES = %w[id class href colspan rowspan title].freeze
BUILD_ATTRIBUTES = (%w[data-term data-gloss data-forward data-plain data-svg
                       data-crop data-page data-box data-dpi data-alt] +
                    CROSS_REFERENCE_ATTRIBUTES).freeze
# An href may only name a page of the book and an anchor on it, so nothing
# a chapter writes can lead off the site.
LOCAL_HREF_RE = /\A(?=.)
                 (?:[a-z0-9][a-z0-9_-]*\.html)?   # a page
                 (?:\#[a-z0-9][a-z0-9-]*)?\z      # an anchor
                /x
# A data-chapter target: a chapter's id, and an anchor in it.
CHAPTER_TARGET_RE = /\A([a-z0-9][a-z0-9-]*)(?:#([a-z0-9][a-z0-9-]*))?\z/

# What is wrong with one attribute of a chapter's element, or nil. The lint
# reports it and the renderer drops the attribute.
def attribute_problem(element_name, name, value)
  if !OUTPUT_ATTRIBUTES.include?(name) && !BUILD_ATTRIBUTES.include?(name)
    "#{name}= is not an attribute the book uses"
  elsif name == "href" && (element_name != "a" || !LOCAL_HREF_RE.match?(value))
    "href must link to a page of the book, as page.html#anchor"
  elsif name == "id" && !ID_RE.match?(value)
    "id #{value.inspect} must be lower case letters, digits and -"
  end
end

# The two sections that close a chapter, by their class, with the heading
# the build gives each.
CLOSING_SECTIONS = { "in-short" => "In short",
                     "sources" => "Where this comes from" }.freeze

def closing_kind(element)
  return nil unless element.name == "section"

  (element.classes & CLOSING_SECTIONS.keys).first
end

def cross_reference_attribute(element)
  CROSS_REFERENCE_ATTRIBUTES.find { |attribute| element.attrs.key?(attribute) }
end

# What the renderer makes of a chapter's element. top is true at the top
# level of its fragment, the only place a closing section is one. Every
# role but :author is an element the build makes itself.
def element_role(element, top:)
  case element.name
  when "dfn" then :definition
  when "ref" then :citation
  when "figure" then :figure
  when "a"
    if cross_reference_attribute(element) then :cross_reference
    elsif element.attrs.key?("data-term") then :term_link
    else :author
    end
  when "section" then top && closing_kind(element) ? :closing : :author
  else :author
  end
end

# The author's id an element carries on the page, or nil. The renderer
# writes an element with the role :author as its author wrote it, id
# included, and names every other element itself. The lint's list of
# link targets comes from this function and the renderer copies ids only
# through FragmentRenderer#author_element, which only :author elements
# reach, so the two cannot disagree.
def page_id(element, top:)
  element_role(element, top: top) == :author ? element["id"] : nil
end

# A local href split into its page (nil for this page) and anchor (or nil).
def split_href(href)
  page, anchor = href.split("#", 2)
  [page.to_s.empty? ? nil : page, anchor]
end

# The id of an element the build generates: a kind word and the parts it
# is made from, joined by "_". An author's id has no "_" (ID_RE), so the
# two never collide. The page frame's own id is "book_main".
def generated_id(kind, *parts)
  [kind, *parts].join("_")
end

# ---------------------------------------------------------------------------
# Output markup
# ---------------------------------------------------------------------------

# Builds the pages' HTML. Out.el makes an element from a name, attributes
# and content; a plain String in the content is text and is escaped, and
# only a Markup made here passes unchanged. Chapter text is decoded when
# parsed and escaped again here, so it reads as the writer meant it.
module Out
  Markup = Struct.new(:html)
  VOID = %w[br img meta link].freeze

  # Out.el("a", { href: "x.html" }, "text", markup); an attribute whose
  # value is nil is left out.
  def self.el(name, attrs = {}, *content)
    html = +"<#{name}"
    attrs.each do |attribute, value|
      html << " #{attribute}=\"#{escape(value.to_s)}\"" unless value.nil?
    end
    html << ">"
    html << join(*content).html << "</#{name}>" unless VOID.include?(name)
    Markup.new(html)
  end

  # Pieces in order: each Markup as it is, anything else as text.
  def self.join(*parts)
    pieces = parts.flatten.compact.map do |part|
      part.is_a?(Markup) ? part.html : escape(part.to_s)
    end
    Markup.new(pieces.join)
  end

  def self.escape(text)
    text.gsub("&", "&amp;").gsub("<", "&lt;").gsub(">", "&gt;")
        .gsub('"', "&quot;")
  end
end

# ---------------------------------------------------------------------------
# HTML fragments
# ---------------------------------------------------------------------------

# A parser for the book's own HTML fragments, written to a strict subset:
# every non-void element closed, attribute values in double quotes, "<",
# ">" and a literal "&" written as entities, and only the references
# NAMED_ENTITIES lists or numeric ones. It reports anything outside the
# subset rather than guess. Html.parse returns a tree of Element and
# TextNode with every text and attribute value decoded.
module Html
  VOID_ELEMENTS = %w[area base br col embed hr img input link meta source
                     track wbr].freeze

  # Tokens, as scanned.
  Text = Data.define(:raw, :line)
  Tag = Data.define(:name, :attrs, :closing, :line)

  # The tree. order is the node's place in document order, which every
  # "before" within a fragment compares.
  Element = Struct.new(:name, :attrs, :children, :line, :order) do
    def [](attribute)
      attrs[attribute]
    end

    def classes
      (attrs["class"] || "").split
    end

    def elements
      children.grep(Element)
    end

    # The decoded text of the element and its descendants.
    def text
      children.map(&:text).join
    end

    # The text as a list or a title shows it: without citations (their
    # text belongs in the notes) and the white space before each.
    def title_text
      Html.squeeze(text_with_citation_marks.gsub(/\s*#{CITATION_MARK}/o, ""))
    end

    def text_with_citation_marks
      children.map do |child|
        if child.is_a?(TextNode) then child.text
        elsif child.name == "ref" then CITATION_MARK
        else child.text_with_citation_marks
        end
      end.join
    end

    # Yield every element below this one with whether it is a child of
    # the fragment's root, in document order.
    def each_element(top: name == "#fragment", &block)
      elements.each do |child|
        yield child, top
        child.each_element(top: false, &block)
      end
    end
  end
  TextNode = Data.define(:text, :line, :order)
  CITATION_MARK = "\u0000"

  NAMED_ENTITIES = {
    "amp" => "&", "lt" => "<", "gt" => ">", "quot" => '"', "apos" => "'",
    "nbsp" => "\u00a0", "mdash" => "\u2014", "ndash" => "\u2013",
    "hellip" => "\u2026", "lsquo" => "\u2018", "rsquo" => "\u2019",
    "ldquo" => "\u201c", "rdquo" => "\u201d", "times" => "\u00d7",
    "minus" => "\u2212", "rarr" => "\u2192", "larr" => "\u2190",
    "middot" => "\u00b7", "sect" => "\u00a7", "thinsp" => "\u2009",
    "le" => "\u2264", "ge" => "\u2265", "ne" => "\u2260",
    "asymp" => "\u2248", "micro" => "\u00b5", "deg" => "\u00b0"
  }.freeze
  REFERENCE_RE = /&(?:#x(\h{1,6})|#(\d{1,7})|([a-zA-Z][a-zA-Z0-9]{1,7}));/

  # Parse a fragment into a tree under a pseudo-element "#fragment".
  # Returns nil, after reporting why, when an end tag does not match or an
  # element is never closed: the structure is then unknown, and the page
  # shows a notice instead.
  #
  # The tree of a fragment with such an error is thrown away, but the
  # parse goes on to the end so that one build reports every nesting error
  # in the fragment. To keep those later reports about the writer's real
  # mistakes rather than echoes of the first, an end tag that does not
  # match closes the nearest open element of its name and every element
  # opened inside it; an end tag that matches no open element is skipped.
  def self.parse(source, where, diag)
    root = Element.new("#fragment", {}, [], 1, 0)
    stack = [root]
    well_formed = true
    tokenize(source, where, diag).each_with_index do |token, i|
      order = i + 1
      if token.is_a?(Text)
        text = TextNode.new(decode(token.raw), token.line, order)
        stack.last.children << text
      elsif !token.closing
        attrs = token.attrs.transform_values { |value| decode(value) }
        element = Element.new(token.name, attrs, [], token.line, order)
        stack.last.children << element
        stack.push(element) unless VOID_ELEMENTS.include?(token.name)
      elsif stack.size > 1 && stack.last.name == token.name
        stack.pop
      else
        expected = stack.size > 1 ? "</#{stack.last.name}>" : "nothing open"
        diag.error("#{where}:#{token.line}",
                   "</#{token.name}> does not match (expected #{expected})")
        well_formed = false
        # Index 0 is the root, which no end tag closes.
        matching = stack.rindex { |e| e.name == token.name }
        stack.slice!(matching..) if matching&.positive?
      end
    end
    stack.drop(1).each do |unclosed|
      diag.error("#{where}:#{unclosed.line}",
                 "<#{unclosed.name}> is never closed")
      well_formed = false
    end
    well_formed ? root : nil
  end

  # Split source into Text and Tag tokens; comments are dropped.
  def self.tokenize(source, where, diag)
    tokens = []
    scanner = StringScanner.new(source)
    line = 1
    until scanner.eos?
      at = "#{where}:#{line}"
      if (raw = scanner.scan(/<!--/))
        body = scanner.scan_until(/-->/)
        unless body
          diag.error(at, "a comment that is never closed")
          break
        end
        raw += body
      elsif (raw = scanner.scan(/<[^<>]*>/))
        tag = parse_tag(raw, line)
        if tag
          check_references(raw, where, line, diag)
          tokens << tag
        else
          diag.error(at, "malformed tag #{raw[0, 60].inspect}")
          tokens << Text.new(Out.escape(raw), line)
        end
      elsif (raw = scanner.scan(/[^<]+/))
        check_references(raw, where, line, diag)
        tokens << Text.new(raw, line)
      else
        raw = scanner.getch
        diag.error(at, 'a "<" that starts no tag; write it as &lt;')
        tokens << Text.new("&lt;", line)
      end
      line += raw.count("\n")
    end
    tokens
  end

  # One tag, or nil when raw is not a tag of the subset: attribute values
  # in double quotes, none repeated, and "<x/>" only for a void element.
  def self.parse_tag(raw, line)
    match = %r{\A<(/?)([a-zA-Z][a-zA-Z0-9-]*)(.*?)(/?)>\z}m.match(raw)
    return nil unless match

    name = match[2].downcase
    closing = !match[1].empty?
    attrs = {}
    scanner = StringScanner.new(match[3])
    attribute = /([a-zA-Z_:][-a-zA-Z0-9_:.]*)(?:\s*=\s*"([^"<>]*)")?/
    until scanner.skip(/\s*/) && scanner.eos?
      return nil unless scanner.scan(attribute)
      return nil if attrs.key?(scanner[1].downcase)

      attrs[scanner[1].downcase] = scanner[2].to_s
    end
    return nil if closing && (!attrs.empty? || !match[4].empty?)
    return nil if !match[4].empty? && !VOID_ELEMENTS.include?(name)

    Tag.new(name, attrs, closing, line)
  end

  # The character a match of REFERENCE_RE stands for, or nil when the book
  # does not allow it: a name NAMED_ENTITIES does not list, or a number
  # that is no character a page may hold. That is a control character
  # other than tab and newline (the build marks places in decoded text
  # with control characters such as CITATION_MARK, so a written one would
  # pass for a mark, and a browser reads the C1 controls as other
  # characters), a noncharacter, a surrogate, or a number beyond Unicode.
  # check_references and decode both use it, so no reference the check
  # rejects is ever decoded.
  def self.referenced_character(match)
    hex, decimal, name = match.captures
    return NAMED_ENTITIES[name] if name

    code = hex ? hex.to_i(16) : decimal.to_i
    return nil if code > 0x10ffff || (0xd800..0xdfff).cover?(code)

    character = code.chr(Encoding::UTF_8)
    return character if character == "\t" || character == "\n"

    character.match?(/\p{Cc}|\p{Noncharacter_Code_Point}/) ? nil : character
  end

  # Report each "&" in raw, which starts on line first, that does not
  # start a reference the book allows, at its own line.
  def self.check_references(raw, where, first, diag)
    raw.each_line.with_index(first) do |text, line|
      text.scan(/&[^&]{0,12}/) do |candidate|
        m = /\A#{REFERENCE_RE}/o.match(candidate)
        next if m && referenced_character(m)

        problem = if m && !m[3]
                    "#{m[0].inspect} is not a character a page may hold " \
                      "(a control character, a noncharacter or no " \
                      "character at all)"
                  else
                    "#{candidate[0, 12].strip.inspect} is not a character " \
                      "reference the book allows; write a literal & as &amp;"
                  end
        diag.error("#{where}:#{line}", problem)
      end
    end
  end

  # raw with every allowed character reference replaced by its character;
  # a reference the book does not allow is left as written.
  def self.decode(raw)
    raw.gsub(REFERENCE_RE) do |found|
      referenced_character(Regexp.last_match) || found
    end
  end

  # HTML in ASCII: every other character as a numeric reference.
  def self.ascii(text)
    text.gsub(/[^\x00-\x7f]/) { |c| "&##{c.ord};" }
  end

  # Collapse runs of ASCII white space, for titles and lists. A no-break
  # space is kept: it is there so a line does not break.
  def self.squeeze(text)
    text.gsub(/\s+/, " ").strip
  end
end

# ---------------------------------------------------------------------------
# Files and the output directory's place
# ---------------------------------------------------------------------------

def strerror(error)
  SystemCallError.new(nil, error.errno).message
end

# The repository-relative form of path, for diagnostics.
def shown(path, root)
  Pathname.new(path).relative_path_from(Pathname.new(root)).to_s
rescue ArgumentError
  path
end

# A UTF-8 text input.
def read_text(path, root)
  text = File.binread(path).force_encoding(Encoding::UTF_8)
  unless text.valid_encoding?
    raise InputError, "#{shown(path, root)} is not valid UTF-8"
  end

  text
rescue SystemCallError => e
  raise InputError, "#{shown(path, root)}: #{strerror(e)}"
end

# A committed text input, which must be ASCII.
def read_source(path, root, diag)
  text = read_text(path, root)
  text.each_line.with_index(1) do |line, number|
    next if line.ascii_only?

    diag.error("#{shown(path, root)}:#{number}",
               "non-ASCII character; write it as an HTML entity")
  end
  text
end

# The line of text on which offset (a character index) falls.
def line_at(text, offset)
  text[0, offset].count("\n") + 1
end

# The absolute form of path with every symbolic link resolved, for a path
# that need not exist yet: its deepest existing ancestor is resolved,
# which also settles the letter case on a case-insensitive file system.
def canonical_path(path)
  current = File.expand_path(path)
  missing = []
  until File.exist?(current) || File.symlink?(current)
    missing.unshift(File.basename(current))
    current = File.dirname(current)
  end
  File.join(File.realpath(current), *missing)
end

# True when the canonical path is dir or lies below it.
def within?(path, dir)
  path == dir || path.start_with?(dir.end_with?("/") ? dir : "#{dir}/")
end

# The nearest directory at or above path that holds .git, or nil.
def enclosing_repository(path)
  dir = path
  loop do
    return dir if File.exist?(File.join(dir, ".git"))

    parent = File.dirname(dir)
    return nil if parent == dir

    dir = parent
  end
end

# Where the site may go. Each build replaces the whole output directory,
# so this one rule decides it, and it is strict:
# - the directory itself may not be a symbolic link; only its parent is
#   resolved, so every comparison below sees real paths and letter case;
# - it may not hold the book's inputs (--root) or this script;
# - inside a directory tree that holds .git (the nearest one above it),
#   it must be a directory under that tree's build/, so a build can
#   replace no source and puts no image of a document among another
#   checkout's files;
# - if it exists, it must be empty or a site an earlier build wrote,
#   which the stamp file STAMP marks, so no other directory is deleted.
# Returns the directory's canonical path.
def check_output_dir(out, root)
  out = File.expand_path(out)
  if File.symlink?(out)
    raise UsageError, "refusing to write the site into #{out}: " \
                      "it is a symbolic link"
  end

  out = File.join(canonical_path(File.dirname(out)), File.basename(out))
  [root, SCRIPT_ROOT].each do |source|
    source = canonical_path(source)
    if within?(source, out)
      raise UsageError, "refusing to write the site into #{out}, " \
                        "which holds #{source}"
    end
  end
  repository = enclosing_repository(out)
  build = repository && File.join(repository, "build")
  if build && (!within?(out, build) || out == build)
    raise UsageError, "refusing to write the site into #{out}: inside " \
                      "#{repository} it must go in a directory under #{build}"
  end
  earlier_site = File.directory?(out) &&
                 (Dir.empty?(out) || File.file?(File.join(out, STAMP)))
  if File.exist?(out) && !earlier_site
    raise UsageError, "refusing to replace #{out}: it holds no #{STAMP}, " \
                      "so it is not a site this build wrote"
  end
  out
end

# ---------------------------------------------------------------------------
# The outline
# ---------------------------------------------------------------------------

# A chapter or an appendix (or the front matter, kind :front); index is its
# place in reading order, which every "before" between chapters compares.
Entry = Struct.new(:kind, :number, :id, :title, :question, :part, :index,
                   :source_path, :line, keyword_init: true) do
  def label
    kind == :chapter ? "Chapter #{number}" : "Appendix #{number}"
  end

  def written?
    !source_path.nil?
  end

  # The page the entry is shown on; the front matter is on the contents page.
  def page
    kind == :front ? "index.html" : "#{id}.html"
  end
end

# The front matter's entry: on the contents page, before every chapter.
def front_entry(path)
  Entry.new(kind: :front, number: 0, id: "front", title: "Front matter",
            index: -1, source_path: path)
end

Part = Struct.new(:label, :title, :entries, keyword_init: true)
Term = Data.define(:id, :text, :entry_id, :matches, :line)

# The book as the outline gives it; entries and terms in reading order.
Book = Struct.new(:title, :subtitle, :parts, :entries, :terms,
                  keyword_init: true) do
  def entry(id)
    entries.find { |e| e.id == id }
  end

  def term(id)
    terms.find { |t| t.id == id }
  end
end

# The site's own pages, in the order of the navigation bar: the file, its
# name in the bar and in the contents' list of extras, its title, the Site
# method that builds it, and the id of its section in print.html (nil when
# the whole-book page leaves it out). A chapter may not take one of these
# names as its id.
SitePage = Data.define(:file, :nav, :long, :title, :builder, :print_anchor)
SITE_PAGES = [
  SitePage.new(file: "index.html", nav: "Contents", long: "Contents",
               title: nil, builder: :contents_page,
               print_anchor: generated_id("book", "contents")),
  SitePage.new(file: "glossary.html", nav: "Glossary", long: "Glossary",
               title: "Glossary", builder: :glossary,
               print_anchor: generated_id("book", "glossary")),
  SitePage.new(file: "references.html", nav: "References", long: "References",
               title: "References", builder: :references,
               print_anchor: generated_id("book", "references")),
  SitePage.new(file: "figures.html", nav: "Figures", long: "Index of figures",
               title: "Index of figures", builder: :figure_index,
               print_anchor: nil),
  SitePage.new(file: "print.html", nav: "Print",
               long: "The whole book on one page", title: "The whole book",
               builder: :print_book, print_anchor: nil)
].freeze

PART_RE = /\A## Part ([IVXLC]+)\. (.+?)\s*\z/
APPENDICES_RE = /\A## Appendices\s*\z/
ENTRY_RE = Regexp.new('\A### (Chapter (\d+)|Appendix ([A-Z]))\. (.+?) ' \
                      '\{#([a-z0-9][a-z0-9-]*)\}\s*\z')
# A heading meant as a chapter or an appendix, well formed or not.
ENTRY_HEADING_RE = /\A### (?:Chapter|Appendix)\b/
TERM_MAP_RE = /\A## Term introduction map\s*\z/
QUESTION_RE = /\A\s*(?:[-*]\s+)?\*\*Question:\*\*\s*(.*?)\s*\z/
TITLE_RE = /\A[-*]\s+\*\*Title:\*\*\s*(.+?)\s*\z/
SUBTITLE_RE = /\A[-*]\s+\*\*Subtitle:\*\*\s*(.+?)\s*\z/
TERM_MAP_HEADER = ["term", "id", "introduced in", "also matches"].freeze

# Parse the outline: the title, the parts with their chapters and
# appendices in reading order, each with its question, and the term
# introduction map.
#
# The outline is read line by line. Each "## " heading starts a section,
# which sets the state the lines after it are read in:
#
#   :prose     before the first section, and in a section that is neither
#              a part nor the term map. The **Title:** and **Subtitle:**
#              lines are read here. A chapter or appendix heading here is
#              an error, since its chapter would be left out of the book;
#              any other line, a "### " heading of prose included, is text
#              about the book and is ignored.
#   :part      in a part ("## Part I. Title") or the appendices, before
#              the first chapter: a "### " heading is a chapter or an
#              appendix, and starts :entry.
#   :entry     after a chapter's heading: its **Question:** line starts
#              :question, and a "### " heading starts the next chapter.
#   :question  after the first line of a question: a line indented by two
#              spaces that is not a list item continues the question; any
#              other line ends it and is read as in :entry.
#   :term_map  in the term introduction map: each table row is kept.
def read_outline(text, where, diag)
  book = Book.new(title: nil, subtitle: nil, parts: [], entries: [],
                  terms: [])
  state = :prose
  part = nil  # the part being read, in :part, :entry and :question
  entry = nil # the chapter being read, in :entry and :question
  term_rows = []

  text.each_line.with_index(1) do |raw_line, number|
    line = raw_line.chomp
    at = "#{where}:#{number}"

    if state == :question
      if question_continues?(line)
        entry.question << (entry.question.empty? ? "" : " ") << line.strip
        next
      end
      state = :entry
    end

    if line.start_with?("## ")
      part = outline_part(line)
      book.parts << part if part
      entry = nil
      state = if part then :part
              elsif TERM_MAP_RE.match?(line) then :term_map
              else :prose
              end
      next
    end

    case state
    when :prose
      if (m = TITLE_RE.match(line))
        book.title = m[1]
      elsif (m = SUBTITLE_RE.match(line))
        book.subtitle = m[1]
      elsif ENTRY_HEADING_RE.match?(line)
        diag.error(at, "a chapter or appendix heading outside a part is " \
                       "left out of the book; put it under a ## Part or " \
                       "## Appendices heading")
      end
    when :term_map
      term_rows << [line, at] if line.lstrip.start_with?("|")
    when :part, :entry
      if line.start_with?("### ")
        entry = outline_entry(line, part, book, at, diag)
        state = entry ? :entry : :part
      elsif state == :entry && (m = QUESTION_RE.match(line))
        entry.question = +m[1]
        state = :question
      end
    end
  end

  check_outline(book, where, diag)
  book.terms = parse_term_map(term_rows, book, where, diag)
  book
end

# The part a "## " heading starts, or nil for a section that is not one.
def outline_part(line)
  if (m = PART_RE.match(line))
    Part.new(label: "Part #{m[1]}", title: m[2], entries: [])
  elsif APPENDICES_RE.match?(line)
    Part.new(label: "Appendices", title: nil, entries: [])
  end
end

# True when line continues a question: indented by two spaces, and not an
# item of the list the question line belongs to.
def question_continues?(line)
  line.start_with?("  ") && !line.lstrip.start_with?("- ", "* ")
end

# One "### Chapter N. Title {#id}" or "### Appendix X. Title {#id}" line.
def outline_entry(line, part, book, at, diag)
  m = ENTRY_RE.match(line)
  unless m
    diag.warning(at, "heading inside a part is neither a chapter nor an " \
                     "appendix; ignored")
    return nil
  end
  id = m[5]
  if book.entry(id)
    diag.error(at, "duplicate chapter id #{id}")
    return nil
  end

  kind = m[2] ? :chapter : :appendix
  if (kind == :appendix) != (part.label == "Appendices")
    diag.error(at, "#{kind} heading in the wrong group")
  end
  if SITE_PAGES.any? { |p| p.file == "#{id}.html" }
    diag.error(at, "#{id} is reserved for a page of the site; " \
                   "choose another id")
  end
  entry = Entry.new(kind: kind, number: m[2] ? m[2].to_i : m[3], id: id,
                    title: m[4], part: part, index: book.entries.size,
                    line: at)
  part.entries << entry
  book.entries << entry
  entry
end

# The chapters are numbered 1, 2, ... and the appendices A, B, ..., after
# every chapter.
def check_outline(book, where, diag)
  unless book.title
    diag.error("#{where}:1", "no **Title:** line")
    book.title = "Untitled book"
  end
  chapters, appendices = book.entries.partition { |e| e.kind == :chapter }
  chapters.each_with_index do |e, i|
    next if e.number == i + 1

    diag.error(e.line, "#{e.label} should be Chapter #{i + 1}")
  end
  appendices.each_with_index do |e, i|
    letter = ("A".ord + i).chr
    if e.number != letter
      diag.error(e.line, "#{e.label} should be Appendix #{letter}")
    end
    if chapters.any? { |c| c.index > e.index }
      diag.error(e.line, "appendices must follow every chapter")
    end
  end
  book.entries.each do |e|
    next if e.question

    diag.warning(e.line, "#{e.label} has no **Question:** line")
  end
end

# Split one markdown table row into cells, honouring "\|" escapes.
def table_cells(line)
  line.strip.sub(/\A\|/, "").sub(/(?<!\\)\|\z/, "").split(/(?<!\\)\|/)
      .map { |cell| cell.strip.gsub(/\\([\\`*_|#])/, '\1') }
end

# The term introduction map: a header row, the |---| row, and a row per
# term with the term, its id, the chapter that explains it, and other
# spellings separated by commas.
def parse_term_map(rows, book, where, diag)
  headed = rows.size >= 2 &&
           table_cells(rows[0][0]).map(&:downcase) == TERM_MAP_HEADER &&
           table_cells(rows[1][0]).all? { |cell| /\A:?-{3,}:?\z/.match?(cell) }
  unless headed
    diag.error(rows.dig(0, 1) || "#{where}:1",
               "the term map must be a table headed " \
               "Term | Id | Introduced in | Also matches")
    return []
  end

  terms = []
  rows.drop(2).each do |line, at|
    cells = table_cells(line)
    text, id, entry_id, matches = cells
    problem = if cells.size != 4
                "term map row needs 4 cells, has #{cells.size}"
              elsif text.empty? || !ID_RE.match?(id)
                "term map row needs a term and an id of a-z, 0-9 and -"
              elsif !book.entry(entry_id)
                "term #{id}: no chapter #{entry_id.inspect} in the outline"
              elsif terms.any? { |t| t.id == id } then "duplicate term id #{id}"
              elsif terms.any? { |t| t.text.casecmp?(text) }
                "the term #{text.inspect} is listed twice"
              end
    if problem
      diag.error(at, problem)
      next
    end
    spellings = matches.split(",").map(&:strip).reject(&:empty?)
    terms << Term.new(id: id, text: text, entry_id: entry_id,
                      matches: spellings, line: at)
  end
  terms
end

# ---------------------------------------------------------------------------
# The manual: sources and sections
# ---------------------------------------------------------------------------

# The source list: the keyed entries in their groups (each a "### "
# heading of the manual's References), every entry by key, and the leads
# (entries without a key). A Reference's html is its description.
Reference = Data.define(:key, :html, :group)
ReferenceGroup = Data.define(:name, :references)
ReferenceList = Struct.new(:groups, :by_key, :leads, keyword_init: true)

# Markdown inline markup (code spans, strong, emphasis, backslash escapes)
# as markup: enough for the manual's reference entries. An escaped
# character is held as a control character (\x01 to \x06, by its place in
# MARKDOWN_ESCAPABLE) while code and emphasis are found, so an escaped "*"
# never starts emphasis.
MARKDOWN_ESCAPABLE = "\\`*_|#"
def markdown_inline(text)
  held = text.gsub(/\\([\\`*_|#])/) do
    (1 + MARKDOWN_ESCAPABLE.index(Regexp.last_match(1))).chr
  end
  restore = lambda do |s|
    s.gsub(/[\x01-\x06]/) { |c| MARKDOWN_ESCAPABLE[c.ord - 1] }
  end
  pieces = held.split(/(`[^`]*`)/).map do |piece|
    if piece.size >= 2 && piece.start_with?("`") && piece.end_with?("`")
      next Out.el("code", {}, restore.call(piece[1..-2]))
    end

    piece.split(/(\*\*.+?\*\*)/).map do |part|
      if part.size > 4 && part.start_with?("**") && part.end_with?("**")
        Out.el("strong", {}, markdown_emphasis(part[2..-3], restore))
      else
        markdown_emphasis(part, restore)
      end
    end
  end
  Out.join(pieces)
end

# Emphasis is "*text*" with no "*" inside, as markdown finds it: the
# opening "*" starts a word and the closing one ends a word, so neither
# the "*" in "2 * 3" nor those inside "a*b*c" start emphasis.
EMPHASIS_RE = /
  (                 # captured, so that split keeps the emphasis as a piece
    (?<![*\w]) \*   # an opening "*" after neither a word character nor "*"
    (?=[^\s*])      # and before text: neither a space nor another "*"
    [^*]+?          # the emphasised text, holding no "*"
    (?<=\S) \*      # a closing "*" right after text, not after a space
    (?![*\w])       # and before neither a word character nor "*"
  )
/x

def markdown_emphasis(text, restore)
  text.split(EMPHASIS_RE).map do |part|
    if part.size > 2 && part.start_with?("*") && part.end_with?("*")
      Out.el("em", {}, restore.call(part[1..-2]))
    else
      restore.call(part)
    end
  end
end

# A reference bullet's text: "**KEY**", a dash or a colon, the description.
KEYED_BULLET_RE = /\A\*\*([A-Za-z0-9][A-Za-z0-9-]*)\*\*
                   \s*(?:\u2014|--|-|:)\s*(.*)\z/mx

# Read the manual's References section: "### Group" headings and bullets,
# each "- **KEY** -- text", continued on lines indented by two spaces.
# Bullets without a key (the leads to read) are kept as a plain list.
def read_manual_references(text, where, diag)
  list = ReferenceList.new(groups: [], by_key: {}, leads: [])
  lines = text.lines.map(&:chomp)
  start = lines.index { |l| l.strip == "## References" }
  unless start
    diag.error("#{where}:1", "no '## References' section; " \
                             "the references page will be empty")
    return list
  end

  reference_bullets(lines, start + 1).each do |group_name, body, line|
    m = KEYED_BULLET_RE.match(body)
    unless m
      list.leads << markdown_inline(body)
      next
    end
    if list.by_key.key?(m[1])
      diag.warning("#{where}:#{line}", "reference key #{m[1]} appears twice")
    end
    group = list.groups.find { |g| g.name == group_name }
    unless group
      group = ReferenceGroup.new(name: group_name, references: [])
      list.groups << group
    end
    reference = Reference.new(key: m[1], html: markdown_inline(m[2]),
                              group: group.name)
    list.by_key[m[1]] = reference
    group.references << reference
  end
  list
end

# The bullets of the References section, which starts at index first of
# lines and ends at the next "#" or "##" heading or "---" rule, each as
# [group, text with its continuation lines, line number].
def reference_bullets(lines, first)
  bullets = []
  group = "Sources"
  continuing = false # whether an indented line continues the last bullet
  lines.each_with_index.drop(first).each do |line, i|
    break if line.start_with?("# ", "## ") || line.strip == "---"

    if line.start_with?("### ")
      group = line.delete_prefix("### ").strip
      continuing = false
    elsif line.start_with?("- ")
      bullets << [group, +line[2..].strip, i + 1]
      continuing = true
    elsif continuing && line.start_with?("  ") && !line.strip.empty?
      bullets.last[1] << " " << line.strip
    else
      continuing = false
    end
  end
  bullets
end

# The anchor GitHub gives a heading when it renders the markdown: the
# heading's text without inline markup, in lower case, with every
# character that is not a letter, mark, digit, connector (such as "_"),
# hyphen or space removed and each space made a hyphen.
def github_slug(heading)
  plain = heading.gsub(/`([^`]*)`/, '\1')
                 .gsub(/\[([^\[\]]*)\]\([^()]*\)/, '\1')
  plain.downcase.gsub(/[^\p{Word}\- ]/, "").tr(" ", "-")
end

# The numbered sections of a manual ("4" and "A" from "## " headings,
# "4.2" from "### " headings) mapped to their anchors on GitHub. Every
# heading counts towards GitHub's numbering of repeated anchors ("-1",
# "-2"); a "#" line inside a fenced code block is not a heading.
def read_manual_sections(text)
  sections = {}
  seen = Hash.new(0)
  fenced = false
  text.each_line do |line|
    if line.start_with?("```", "~~~")
      fenced = !fenced
      next
    end
    m = /\A(\#{1,6})\s+(.+?)(?:\s+#+)?\s*\z/.match(line)
    next if fenced || !m

    heading = m[2]
    slug = github_slug(heading)
    anchor = seen[slug].zero? ? slug : "#{slug}-#{seen[slug]}"
    seen[slug] += 1
    number = case m[1].size
             when 2
               heading[/\A(\d+)\.\s/, 1] || heading[/\AAppendix ([A-Z])\.\s/, 1]
             when 3 then heading[/\A(\d+\.\d+)\s/, 1]
             end
    # The first heading with a number wins.
    sections[number] = anchor if number && !sections.key?(number)
  end
  sections
end

# ---------------------------------------------------------------------------
# Document sources, diagrams and the stylesheet
# ---------------------------------------------------------------------------

# One file document crops come from: a PDF (kind :pdf), or one photograph
# of a document whose pages are photographs (kind :jpeg).
CropSource = Data.define(:key, :kind, :sha256, :relative_path, :line)

# sources.txt: one "KEY SHA256 PATH" line per file, PATH relative to the
# document store. A PDF is listed under its reference key and its PATH
# ends in .pdf; a photograph under "KEY:N", N being the photo number a
# figure's data-page names, and its PATH ends in .jpg or .jpeg. A line
# starting with "#" is a comment.
def read_crop_sources(text, where, diag)
  sources = {}
  text.each_line.with_index(1) do |raw, number|
    line = raw.strip
    next if line.empty? || line.start_with?("#")

    at = "#{where}:#{number}"
    key, sha, path, extra = line.split
    kind = key.to_s.include?(":") ? :jpeg : :pdf
    problem = if !path || extra then "expected KEY SHA256 PATH"
              elsif !SOURCE_KEY_RE.match?(key) || !SHA256_RE.match?(sha)
                "bad key or SHA-256"
              elsif path.start_with?("/") || path.split("/").include?("..")
                "PATH must be relative to the document store, without .."
              elsif !(kind == :jpeg ? /\.jpe?g\z/i : /\.pdf\z/i).match?(path)
                "a PDF is listed as KEY and must end in .pdf; a photograph " \
                  "is listed as KEY:N and must end in .jpg or .jpeg"
              elsif sources.key?(key) then "duplicate key #{key}"
              end
    if problem
      diag.error(at, problem)
      next
    end
    sources[key] = CropSource.new(key: key, kind: kind, sha256: sha.downcase,
                                  relative_path: path, line: at)
  end
  sources
end

# The SVG elements a diagram may use: the shapes, text, markers and
# patterns the book's diagrams are drawn with.
SVG_ELEMENTS = %w[svg g defs title marker pattern path rect circle line
                  polyline polygon text tspan].freeze
SVG_NAMESPACE = "http://www.w3.org/2000/svg"

# XML's white space as regex source, for use inside a [] class only:
# space, tab, carriage return and line feed. Ruby's \s also matches the
# vertical tab and the form feed, which XML does not allow anywhere.
XML_SPACE_CLASS = ' \t\r\n'

# The forms an attribute value of a diagram may take. No form admits "&",
# "\" or a double quote, so neither a character reference nor a CSS
# escape can spell a value in another form, and the only reference one
# can make is url(#id), to an element of the same file.
SVG_ID = "[A-Za-z][A-Za-z0-9_-]*"
SVG_NUMBER = /\A-?(?:\d+\.?\d*|\.\d+)\z/
SVG_NUMBERS = /\A[-0-9.,#{XML_SPACE_CLASS}]+\z/
SVG_LOCAL_URL = "url\\((?:##{SVG_ID}|'##{SVG_ID}')\\)"
SVG_PAINT = /\A(?:#\h{3}|#\h{6}|none|#{SVG_LOCAL_URL})\z/
SVG_MARKER = /\A(?:none|#{SVG_LOCAL_URL})\z/
SVG_TRANSFORM = /\A(?:[#{XML_SPACE_CLASS}]*(?:rotate|translate|scale)
                   \([-0-9.,#{XML_SPACE_CLASS}]*\))+[#{XML_SPACE_CLASS}]*\z/x

# Lengths, coordinates and the other attributes whose value is a number.
SVG_NUMBER_ATTRIBUTES = %w[x y width height x1 y1 x2 y2 cx cy r rx refX refY
                           markerWidth markerHeight stroke-width font-size
                           opacity].freeze

# The attributes a diagram may use, each with the form of its value: the
# basic presentation attributes and geometry of SVG_ELEMENTS, as the
# book's diagrams use them. None is an event handler, a style, or a link.
SVG_ATTRIBUTES = {
  "xmlns" => /\A#{Regexp.escape(SVG_NAMESPACE)}\z/,
  "id" => /\A#{SVG_ID}\z/,
  "viewBox" => SVG_NUMBERS, "points" => SVG_NUMBERS,
  "stroke-dasharray" => SVG_NUMBERS,
  "d" => /\A[MmZzLlHhVvCcSsQqTtAa0-9.,#{XML_SPACE_CLASS}-]+\z/,
  "fill" => SVG_PAINT, "stroke" => SVG_PAINT,
  "marker-start" => SVG_MARKER, "marker-end" => SVG_MARKER,
  "transform" => SVG_TRANSFORM, "patternTransform" => SVG_TRANSFORM,
  "font-family" => /\A[A-Za-z0-9 ,-]+\z/,
  "font-weight" => /\A(?:normal|bold|[1-9]00)\z/,
  "text-anchor" => /\A(?:start|middle|end)\z/,
  "orient" => /\A(?:auto|auto-start-reverse|-?\d+)\z/,
  "patternUnits" => /\A(?:userSpaceOnUse|objectBoundingBox)\z/,
  **SVG_NUMBER_ATTRIBUTES.to_h { |name| [name, SVG_NUMBER] }
}.freeze

# A diagram's markup, as XML reads it. A start tag's attribute values are
# in double quotes and may hold ">" (XML forbids only "<" in them), so a
# tag ends at the first ">" outside a quoted value.
SVG_ATTRIBUTE_RE = /[#{XML_SPACE_CLASS}]+([^#{XML_SPACE_CLASS}=<>"'\/]+)
                    [#{XML_SPACE_CLASS}]*=[#{XML_SPACE_CLASS}]*"([^"<]*)"/x
SVG_START_TAG_RE = %r{<(?<name>[A-Za-z][\w.-]*)
                     (?<attributes>(?:#{SVG_ATTRIBUTE_RE})*)
                     [#{XML_SPACE_CLASS}]*
                     (?<self_closing>/?)>}x
SVG_END_TAG_RE = /<\/([A-Za-z][\w.-]*)[#{XML_SPACE_CLASS}]*>/

# One pseudo-attribute of an XML declaration, its value in single or
# double quotes.
def xml_pseudo_attribute(name, value_form)
  "[#{XML_SPACE_CLASS}]+#{name}[#{XML_SPACE_CLASS}]*=[#{XML_SPACE_CLASS}]*" \
    "(?:\"#{value_form}\"|'#{value_form}')"
end

# The XML declaration a diagram may start with, as XML defines it: a
# version, then an optional encoding and an optional standalone, in that
# order. The encoding may only be one the file really has: diagrams are
# ASCII, so UTF-8 or US-ASCII.
XML_DECLARATION_RE = Regexp.new(
  "\\A<\\?xml#{xml_pseudo_attribute("version", '1\.[0-9]+')}" \
  "(?:#{xml_pseudo_attribute("encoding", '(?i:UTF-8|US-ASCII)')})?" \
  "(?:#{xml_pseudo_attribute("standalone", "(?:yes|no)")})?" \
  "[#{XML_SPACE_CLASS}]*\\?>"
)

# A character a diagram may not hold: the control characters other than
# tab, line feed and carriage return, which XML forbids, and DEL, which
# XML allows but no diagram needs.
XML_FORBIDDEN_RE = /[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]/

# The references text may hold: XML's five entities, and a numeric
# reference to a character a page may hold (Html.referenced_character).
XML_ENTITY_RE = /\A&(?:lt|gt|amp|quot|apos);/

# What is wrong with a diagram, as [line, problem] pairs. A diagram passes
# only if it is well-formed XML: besides comments and an optional XML
# declaration at its start, one element tree, with no character XML
# forbids, and in its text no "]]>" and no "&" that does not start one of
# XML's five entities or a numeric reference. Its root is an <svg> in
# the SVG namespace with a viewBox, with no other <svg> in it, and the
# tree is made only of elements in SVG_ELEMENTS and attributes in
# SVG_ATTRIBUTES, each value in the form the table gives it. The tags are
# read as XML reads them, so this holds however a tag is spelled; and
# since no listed attribute runs code, sets a style or links, and no
# value form names anything but an element of the same file, a diagram
# that passes can run no script, use no style sheet and load nothing.
#
# A comment must also end where an HTML parser ends it, since a browser
# may read the copied diagram as HTML: one that starts with ">" or "->" is
# refused, because HTML closes it at once, and "--" inside one is refused
# as XML requires. A diagram is copied to the site as written.
def svg_problems(text)
  problems = []
  open_elements = [] # [name, line] of each element opened and not closed
  root_seen = false
  text.each_line.with_index(1) do |text_line, number|
    if XML_FORBIDDEN_RE.match?(text_line)
      problems << [number, "a control character, which XML does not allow"]
    end
  end
  scanner = StringScanner.new(text)
  line = 1 + scanner.scan(XML_DECLARATION_RE).to_s.count("\n")
  until scanner.eos?
    if scanner.scan(/<!--(?<body>.*?)-->/m)
      body = scanner[:body]
      if body.start_with?(">", "->")
        problems << [line, "a comment that starts with > or ->, which a " \
                           "browser ends at once"]
      elsif body.include?("--") || body.end_with?("-")
        problems << [line, "a comment holding -- or ending in --->, which " \
                           "XML does not allow"]
      end
    elsif scanner.check(/<!--/)
      problems << [line, "a comment that is never closed"]
      break
    elsif scanner.scan(SVG_START_TAG_RE)
      name = scanner[:name]
      if open_elements.empty? && (root_seen || name != "svg")
        problems << [line, "content outside its one <svg> root"]
      elsif name == "svg" && !open_elements.empty?
        problems << [line, "an <svg> inside another"]
      end
      attributes = svg_tag_problems(name, scanner[:attributes], line,
                                    problems)
      if open_elements.empty? && !root_seen &&
         (attributes["xmlns"] != SVG_NAMESPACE || !attributes["viewBox"])
        problems << [line, "an <svg> root without xmlns=\"#{SVG_NAMESPACE}\" " \
                           "and a viewBox"]
      end
      root_seen = true
      open_elements.push([name, line]) if scanner[:self_closing].empty?
    elsif scanner.scan(SVG_END_TAG_RE)
      svg_close(open_elements, scanner[1], line, problems)
    elsif scanner.scan(/[^<]+/)
      if open_elements.empty? && !scanner.matched.strip.empty?
        problems << [line, "content outside its one <svg> root"]
      end
      svg_text_problems(scanner.matched, line, problems)
    else
      markup = scanner.scan(/<[^>]*>?/)
      problem = if markup.match?(/\A<\?xml[#{XML_SPACE_CLASS}?]/o)
                  "an XML declaration that is not at the start or holds " \
                    "more than version, encoding and standalone"
                elsif markup.start_with?("<?", "<!")
                  "a processing instruction, a document type or a CDATA " \
                    "section"
                else
                  "a tag that is not well formed: #{markup[0, 60].inspect}"
                end
      problems << [line, problem]
    end
    line += scanner.matched.to_s.count("\n")
  end
  problems << [1, "no <svg> root"] unless root_seen
  open_elements.each do |name, opened|
    problems << [opened, "<#{name}>, which is never closed"]
  end
  problems
end

# Add to problems what XML does not allow in text, the characters between
# tags, which starts on line: "]]>", and an "&" that starts neither one of
# XML's five entities nor a numeric reference to a character a page may
# hold. The book's named entities (Html::NAMED_ENTITIES) are HTML's, not
# XML's, so only numeric references go through the HTML check.
def svg_text_problems(text, first, problems)
  text.each_line.with_index(first) do |text_line, line|
    if text_line.include?("]]>")
      problems << [line, "]]> in text, which XML does not allow"]
    end
    text_line.scan(/&[^&;<#{XML_SPACE_CLASS}]{0,12};?/) do |candidate|
      next if XML_ENTITY_RE.match?(candidate)

      numeric = /\A#{Html::REFERENCE_RE}/o.match(candidate)
      next if numeric && !numeric[3] && Html.referenced_character(numeric)

      problems << [line, "#{candidate.inspect} in text is not a reference " \
                         "XML allows; write a literal & as &amp;"]
    end
  end
end

# Add to problems what is wrong with the start tag of element name, whose
# attributes are attributes_source and which is on line. Returns its
# attributes by name.
def svg_tag_problems(name, attributes_source, line, problems)
  unless SVG_ELEMENTS.include?(name)
    problems << [line, "element <#{name}>, which a diagram may not use"]
  end
  attributes = {}
  attributes_source.scan(SVG_ATTRIBUTE_RE) do |attribute, value|
    form = SVG_ATTRIBUTES[attribute]
    if attributes.key?(attribute)
      problems << [line, "the attribute #{attribute}= twice in one tag"]
    elsif form.nil?
      problems << [line, "the attribute #{attribute}=, which a diagram " \
                         "may not use"]
    elsif !form.match?(value)
      problems << [line, "#{attribute}=#{value[0, 60].inspect}, a value " \
                         "#{attribute}= may not take in a diagram"]
    end
    attributes[attribute] = value
  end
  attributes
end

# Close element name at its end tag on line. An end tag that does not
# close the innermost open element is a problem; it closes the nearest
# open element of its name and those opened inside it, if there is one,
# so that one mistake is not reported again at every later end tag.
def svg_close(open_elements, name, line, problems)
  if open_elements.last&.first == name
    open_elements.pop
    return
  end

  innermost = open_elements.last&.first
  expected = innermost ? "<#{innermost}> is the innermost open element" :
                         "no element is open"
  problems << [line, "</#{name}>, but #{expected}"]
  matching = open_elements.rindex { |open_name, _| open_name == name }
  open_elements.slice!(matching..) if matching
end

# Every diagram in dir by file name, with its text, or nil when it has
# problems, so that it is not copied. Only diagrams belong in dir: any
# other entry is an error, so that no picture, such as a crop of a page
# of a historical document, can sit among them unnoticed and be committed
# with the book. Hidden files, such as a file manager's, are skipped.
def read_diagrams(dir, root, diag)
  return {} unless Dir.exist?(dir)

  names = Dir.children(dir).reject { |name| name.start_with?(".") }.sort
  diagrams, others = names.partition do |name|
    name.end_with?(".svg") && File.file?(File.join(dir, name))
  end
  others.each do |name|
    diag.error("#{shown(File.join(dir, name), root)}:1",
               "only diagrams, .svg files, belong in this directory; " \
               "pictures of documents are never committed")
  end
  diagrams.to_h do |name|
    path = File.join(dir, name)
    where = shown(path, root)
    unless SVG_NAME_RE.match?(name)
      diag.warning("#{where}:1", "a diagram's name must be lower case " \
                                 "letters, digits and -; ignored")
      next [name, nil]
    end
    text = read_source(path, root, diag)
    problems = svg_problems(text)
    problems.each do |line, problem|
      diag.error("#{where}:#{line}", "the diagram holds #{problem}")
    end
    [name, problems.empty? && text.ascii_only? ? text : nil]
  end
end

# The stylesheet loads nothing from elsewhere: no @import, no url(), and
# no URL with a scheme or "//" anywhere (image-set() takes a bare string).
def check_stylesheet(text, where, diag)
  checks = { /@import/i => "@import", /url\s*\(/i => "url()",
             %r{//} => "a URL (\"//\")" }
  checks.each do |pattern, what|
    text.to_enum(:scan, pattern).each do
      diag.error("#{where}:#{line_at(text, Regexp.last_match.begin(0))}",
                 "the stylesheet uses #{what}; the site loads no other file")
    end
  end
end

# ---------------------------------------------------------------------------
# Analysis: what each fragment defines and refers to
# ---------------------------------------------------------------------------

Definition = Data.define(:term_id, :entry, :position, :gloss, :text, :line)
# A figure as written. refs names the diagram or the sources.txt keys it
# asks for, valid or not; spec holds its checked parts, or is nil when it
# has problems. The renderer and the crop renderer read only spec.
Figure = Data.define(:id, :entry, :number, :position, :caption, :alt, :line,
                     :refs, :spec)
# svg is a file name in docs/book/figures. For a crop, crop_key is the
# reference key, page the PDF page or photo number, source the
# sources.txt entry, box four fractions of the page, and dpi the
# resolution (a PDF's only; a photograph keeps its own pixels).
FigureSpec = Data.define(:id, :svg, :crop_key, :page, :source, :box, :dpi)
# What a figure is checked against.
FigureContext = Data.define(:diagrams, :crop_sources, :references)
Section = Data.define(:id, :title)
TermUse = Data.define(:term_id, :position, :forward, :line)
Citation = Data.define(:parts, :line)
CrossReference = Data.define(:attribute, :target, :line)
LocalLink = Data.define(:page, :anchor, :line)
AuthorId = Data.define(:id, :line)

# What one fragment defines and refers to. root is the parsed tree, or nil
# when the fragment is not well formed; positions are document order. ids
# are the authors' ids the page carries (page_id).
Analysis = Struct.new(:entry, :where, :root, :definitions, :figures,
                      :sections, :uses, :citations, :cross_refs, :ids, :links,
                      keyword_init: true) do
  def well_formed?
    !root.nil?
  end
end

CERTAINTY_CLASSES = %w[established inference unknown].freeze

# The crop box "LEFT TOP RIGHT BOTTOM" as fractions of the page, or nil.
CROP_BOX_RE = /\A\s*(\d*\.?\d+)\s+(\d*\.?\d+)\s+(\d*\.?\d+)\s+(\d*\.?\d+)\s*\z/
def crop_box(text)
  m = CROP_BOX_RE.match(text.to_s)
  return nil unless m

  box = m.captures.map(&:to_f)
  left, top, right, bottom = box
  return nil unless box.all? { |v| v.between?(0.0, 1.0) }

  left < right && top < bottom ? box : nil
end

# The sources a citation names: its text split at ";" into parts, each a
# source key and the location in that source, such as ["TS90", "p. 93"].
# A space or a comma ends the key; a comma stays at the start of the
# location, as in ["rev-4-uwdefs", ", BR CNTL"], so the note reads as
# written.
def citation_parts(text)
  text.split(";").map(&:strip).reject(&:empty?).map do |part|
    key, location = part.split(/(?=,)|\s+/, 2)
    [key, location.to_s.sub(/\A,\s*/, ", ").rstrip]
  end
end

# The names in docs/book/figures or sources.txt a figure asks for, valid
# or not, so a figure with an error does not also make its diagram or its
# source look unused.
def figure_refs(element)
  return [element["data-svg"]] if element["data-svg"]
  return [] unless element["data-crop"]

  [element["data-crop"], "#{element['data-crop']}:#{element['data-page']}"]
end

# The one definition of a valid figure: its parts, its caption, and the
# diagram or source it shows. Returns the checked spec (nil when there is
# any problem) and the list of problems.
def check_figure(element, context)
  problems = []
  id = element["data-fig"].to_s
  svg = element["data-svg"]
  key = element["data-crop"]
  unless ID_RE.match?(id)
    problems << "data-fig must be lower case letters, digits and -"
  end
  if element["data-alt"].to_s.strip.empty?
    problems << "figure #{id} needs a data-alt description"
  end
  captions = element.elements.select { |child| child.name == "figcaption" }
  problems << "figure #{id} needs one <figcaption>" unless captions.size == 1
  if captions.size == 1 && captions.first.title_text.empty?
    problems << "figure #{id} needs a caption with words besides its citation"
  end
  if element["id"]
    problems << "a figure's id comes from data-fig; do not give it an id"
  end
  unless svg.nil? ^ key.nil?
    problems << "figure #{id} needs exactly one of data-svg and data-crop"
    return [nil, problems]
  end

  if svg
    problems << if !SVG_NAME_RE.match?(svg)
                  "data-svg must name a file in docs/book/figures"
                elsif !context.diagrams.key?(svg)
                  "no figure file docs/book/figures/#{svg}"
                elsif context.diagrams[svg].nil?
                  "the figure file docs/book/figures/#{svg} has errors"
                end
    problems.compact!
    spec = FigureSpec.new(id: id, svg: svg, crop_key: nil, page: nil,
                          source: nil, box: nil, dpi: nil)
    return [problems.empty? ? spec : nil, problems]
  end

  box = crop_box(element["data-box"])
  page = element["data-page"].to_s
  unless PAGE_RE.match?(page)
    problems << "data-page must be a positive page number"
  end
  unless box
    problems << "data-box must be LEFT TOP RIGHT BOTTOM fractions of the page"
  end
  source = nil
  if !KEY_RE.match?(key)
    problems << "data-crop must be a source key"
  else
    unless context.references.by_key[key]
      problems << "crop source #{key} is not a reference key"
    end
    source = context.crop_sources[key] ||
             context.crop_sources["#{key}:#{page}"]
    unless source
      problems << "no source #{key} (a PDF) or #{key}:#{page} " \
                  "(a photograph) in docs/book/sources.txt"
    end
  end
  dpi = element["data-dpi"]
  if source&.kind == :jpeg
    if dpi
      problems << "data-dpi applies only to a PDF page; a photograph " \
                  "keeps its own pixels"
    end
  else
    dpi ||= DEFAULT_DPI.to_s
    unless /\A\d{1,3}\z/.match?(dpi) && DPI_RANGE.cover?(dpi.to_i)
      problems << "data-dpi must be a whole number in #{DPI_RANGE}"
    end
  end
  return [nil, problems] unless problems.empty?

  spec = FigureSpec.new(id: id, svg: nil, crop_key: key, page: page.to_i,
                        source: source, box: box,
                        dpi: source.kind == :pdf ? dpi.to_i : nil)
  [spec, problems]
end

def analyze_fragment(entry, text, where, context, diag)
  root = Html.parse(text, where, diag)
  analysis = Analysis.new(entry: entry, where: where, root: root,
                          definitions: [], figures: [], sections: [],
                          uses: [], citations: [], cross_refs: [], ids: [],
                          links: [])
  return analysis unless root

  lint_markup(root, where, diag)
  root.elements.each do |element|
    analyze_element(analysis, element, context, diag, forward: false, top: true)
  end
  analysis
end

# Record what element and its descendants define and refer to. forward is
# true inside an element marked data-forward; top is true for a child of
# the fragment's root.
def analyze_element(analysis, element, context, diag, forward:, top:)
  at = "#{analysis.where}:#{element.line}"
  forward ||= element.attrs.key?("data-forward")
  id = page_id(element, top: top)
  analysis.ids << AuthorId.new(id: id, line: at) if id
  case element.name
  when "dfn"
    analysis.definitions << Definition.new(
      term_id: element["data-term"], entry: analysis.entry,
      position: element.order, gloss: element["data-gloss"],
      text: Html.squeeze(element.text), line: at
    )
  when "a"
    if element["data-term"]
      analysis.uses << TermUse.new(term_id: element["data-term"],
                                   position: element.order, forward: forward,
                                   line: at)
    end
    if (attribute = cross_reference_attribute(element))
      analysis.cross_refs << CrossReference.new(attribute: attribute,
                                                target: element[attribute],
                                                line: at)
    end
    if element["href"] && LOCAL_HREF_RE.match?(element["href"])
      page, anchor = split_href(element["href"])
      analysis.links << LocalLink.new(page: page, anchor: anchor, line: at)
    end
  when "ref"
    analysis.citations << Citation.new(parts: citation_parts(element.text),
                                       line: at)
  when "h2"
    analysis.sections << Section.new(id: element["id"],
                                     title: element.title_text)
  when "figure"
    spec, problems = check_figure(element, context)
    problems.each { |problem| diag.error(at, problem) }
    caption = element.elements.find { |child| child.name == "figcaption" }
    # A data-alt wrapped across source lines is one line of text.
    analysis.figures << Figure.new(
      id: element["data-fig"].to_s, entry: analysis.entry,
      number: analysis.figures.size + 1, position: element.order,
      caption: caption&.title_text,
      alt: Html.squeeze(element["data-alt"].to_s),
      line: at, refs: figure_refs(element), spec: spec
    )
  end
  element.elements.each do |child|
    analyze_element(analysis, child, context, diag, forward: forward,
                                                    top: false)
  end
end

# True when an element named child may not sit directly in parent: a block
# in a line of text, or anything but the listed children in a list, a
# table or a figure.
def misplaced?(parent, child)
  allowed = ALLOWED_CHILDREN[parent]
  block_in_text = PHRASING_CONTAINERS.include?(parent) &&
                  !PHRASING_ELEMENTS.include?(child)
  block_in_text || (allowed && !allowed.include?(child))
end

# An empty link into a manual is labelled "manual \u00a7N" by the build, so a
# "section" or "\u00a7" written before it says "section" twice.
SECTION_WORD_RE = /(?:\bsections?|\u00a7)[[:space:]]*\z/i

def section_word_before?(element, previous)
  MANUAL_DOCUMENTS.any? { |document| element.attrs.key?(document.attribute) } &&
    element.children.empty? && previous.is_a?(Html::TextNode) &&
    SECTION_WORD_RE.match?(previous.text)
end

# Report elements and attributes outside what a chapter may write,
# elements in a place they cannot be (a block inside a paragraph, a list
# item outside a list, a link inside a link at any depth), markup inside a
# citation, and "section" written before a link that names its section.
# in_link is true below an <a>.
def lint_markup(parent, where, diag, in_link: false)
  parent.children.each_with_index do |child, i|
    if child.is_a?(Html::TextNode)
      if ALLOWED_CHILDREN.key?(parent.name) && !child.text.strip.empty?
        diag.error("#{where}:#{child.line}",
                   "text directly inside <#{parent.name}>")
      end
      next
    end

    at = "#{where}:#{child.line}"
    unless AUTHOR_ELEMENTS.include?(child.name)
      diag.error(at, "<#{child.name}> is not an element the book uses")
      next
    end
    child.attrs.each do |name, value|
      problem = attribute_problem(child.name, name, value)
      diag.error(at, problem) if problem
    end
    if misplaced?(parent.name, child.name)
      diag.error(at, "<#{parent.name}> cannot hold <#{child.name}>")
    end
    diag.error(at, "<a> cannot hold <#{child.name}>, which is a link too") if
      in_link && LINK_ELEMENTS.include?(child.name)
    parents = ALLOWED_PARENTS[child.name]
    if parents && !parents.include?(parent.name)
      places = parents.map { |p| "<#{p}>" }.join(" or ")
      diag.error(at, "<#{child.name}> belongs in #{places}")
    end
    if child.name == "ref" && !child.elements.empty?
      diag.error(at, "a <ref> holds only text: source keys and locations")
    end
    if section_word_before?(child, i.positive? ? parent.children[i - 1] : nil)
      diag.error(at, "the link's label already names the section " \
                     "(&sect;N); drop the \"section\" or &sect; before it")
    end
    lint_markup(child, where, diag, in_link: in_link || child.name == "a")
  end
end

# ---------------------------------------------------------------------------
# Lints
# ---------------------------------------------------------------------------

# Everything the lints and the renderer look up across the book.
# definitions holds the first definition of each term of the map.
class Index
  attr_reader :book, :analyses, :front, :definitions, :figures,
              :duplicate_figures, :references, :manual_sections, :page_ids

  def initialize(book, analyses, front, references, manual_sections)
    @book = book
    @analyses = analyses
    @front = front
    @references = references
    @manual_sections = manual_sections
    @definitions = {}
    @figures = {}
    @duplicate_figures = []
    analyses.each do |analysis|
      analysis.definitions.each do |d|
        next unless book.term(d.term_id) && !@definitions.key?(d.term_id)

        @definitions[d.term_id] = d
      end
      analysis.figures.each do |f|
        if @figures.key?(f.id)
          @duplicate_figures << f
        else
          @figures[f.id] = f
        end
      end
    end
    # The pages of the site and the authors' ids on each, for checking
    # links. The front matter is the contents page's introduction.
    @page_ids = SITE_PAGES.to_h { |p| [p.file, []] }
    (analyses + [front].compact).each do |analysis|
      @page_ids[analysis.entry.page] = analysis.ids.map(&:id)
    end
  end

  # True when figure is shown as a figure: the first with its id, and
  # valid. Any other <figure> is shown as a broken figure.
  def shown_figure?(figure)
    !figure.nil? && !figure.spec.nil? && @figures[figure.id].equal?(figure)
  end

  def reference(key)
    references.by_key[key]
  end

  def figure_label(figure)
    "Figure #{figure.entry.number}.#{figure.number}"
  end
end

def lint_book(index, diag)
  index.analyses.select(&:well_formed?).each do |analysis|
    lint_structure(analysis, diag)
    lint_definitions(analysis, index, diag)
    lint_references_in(analysis, index, diag)
    lint_citations(analysis, index, diag)
    lint_unmarked_mentions(analysis, index, diag)
  end
  index.duplicate_figures.each do |figure|
    first = index.figures[figure.id]
    diag.error(figure.line,
               "figure id #{figure.id} is already used at #{first.line}")
  end
  lint_front(index.front, index, diag) if index.front&.well_formed?
  lint_term_map(index, diag)
  lint_unique_ids(index.analyses + [index.front].compact, diag)
end

# The chapter template: an opening line first, then the body, then "In
# short", then "Where this comes from", which ends the chapter; both
# closing sections sit at the top level. Every section heading carries an
# id for the chapter's table of contents. A missing part is reported at
# the line where it belongs.
def lint_structure(analysis, diag)
  where = analysis.where
  analysis.root.children.grep(Html::TextNode).each do |text|
    next if text.text.strip.empty?

    diag.error("#{where}:#{text.line}", "text outside any element")
  end
  top = analysis.root.elements
  first = top.first
  unless first && first.name == "p" && first.classes.include?("lede")
    diag.error("#{where}:#{first&.line || 1}",
               'the chapter must open with <p class="lede">')
  end

  end_line = analysis.root.children.last&.line || 1
  closing = CLOSING_SECTIONS.keys.to_h do |name|
    [name, top.select { |e| closing_kind(e) == name }]
  end
  closing.each do |name, found|
    if found.empty?
      diag.error("#{where}:#{end_line}", "no <section class=\"#{name}\">")
    end
    found.drop(1).each do |extra|
      diag.error("#{where}:#{extra.line}", "more than one #{name} section")
    end
  end
  in_short = closing["in-short"].first
  sources = closing["sources"].first
  if in_short && sources && in_short.order > sources.order
    diag.error("#{where}:#{in_short.line}",
               '"In short" must come before "Where this comes from"')
  end
  after = sources && top[top.index { |e| e.equal?(sources) } + 1]
  if after
    diag.error("#{where}:#{after.line}",
               '"Where this comes from" must end the chapter')
  end

  analysis.root.each_element do |element, at_top|
    at = "#{where}:#{element.line}"
    if element.name == "h2" && !element["id"]
      diag.error(at, "every <h2> needs an id")
    end
    if closing_kind(element) && !at_top
      diag.error(at, "<section class=\"#{closing_kind(element)}\"> must be " \
                     "at the top of the chapter")
    end
  end
end

def lint_definitions(analysis, index, diag)
  analysis.definitions.each do |definition|
    at = definition.line
    term = index.book.term(definition.term_id)
    unless term
      diag.error(at, "<dfn> needs data-term naming a term of the outline's " \
                     "term map (#{definition.term_id.inspect} is not there)")
      next
    end
    if term.entry_id != analysis.entry.id
      diag.error(at, "#{term.id} is defined here but the term map " \
                     "introduces it in " \
                     "#{index.book.entry(term.entry_id).label}")
    end
    first = index.definitions[term.id]
    if first && !first.equal?(definition)
      diag.error(at, "#{term.id} is defined twice (first at #{first.line})")
    end
    if definition.gloss.to_s.strip.empty?
      diag.error(at, "<dfn> for #{term.id} needs a data-gloss for the glossary")
    end
    unless /\A(?:#{term_forms(term)})\z/i.match?(definition.text)
      diag.warning(at, "<dfn> text #{definition.text.inspect} differs from " \
                       "the term map's #{term.text.inspect}")
    end
  end
end

# Term links, cross-references and plain links: each must name something
# that exists, and a term may not be used before the reader has met it.
def lint_references_in(analysis, index, diag)
  lint_uses(analysis, index, diag)
  lint_cross_refs(analysis, index, diag)
  lint_links(analysis, index, diag)
end

def lint_uses(analysis, index, diag)
  analysis.uses.each do |use|
    term = index.book.term(use.term_id)
    unless term
      diag.error(use.line, "link to undefined term #{use.term_id.inspect} " \
                           "(not in the outline's term map)")
      next
    end
    next if use.forward

    home = index.book.entry(term.entry_id)
    definition = index.definitions[term.id]
    defined_later_here = home.equal?(analysis.entry) &&
                         definition&.entry.equal?(analysis.entry) &&
                         definition.position > use.position
    if home.index > analysis.entry.index
      diag.error(use.line, "#{term.id} is used before #{home.label} " \
                           "introduces it; explain it here, or mark the " \
                           "passage data-forward")
    elsif defined_later_here
      diag.error(use.line, "#{term.id} is used before its definition at " \
                           "#{definition.line}")
    end
  end
end

def lint_cross_refs(analysis, index, diag)
  analysis.cross_refs.each do |ref|
    case ref.attribute
    when "data-fig"
      unless index.figures[ref.target]
        diag.error(ref.line, "no figure #{ref.target.inspect}")
      end
    when "data-chapter"
      problem = chapter_target_problem(ref.target, index)
      diag.error(ref.line, problem) if problem
    else
      document = MANUAL_DOCUMENTS.find { |d| d.attribute == ref.attribute }
      unless index.manual_sections[ref.attribute].key?(ref.target)
        diag.error(ref.line, "the #{document.label} has no section " \
                             "#{ref.target.inspect}")
      end
    end
  end
end

# What is wrong with a data-chapter target, "ID" or "ID#anchor", or nil:
# the chapter must be in the outline, and an anchor must be an id written
# in that chapter, which therefore must be written.
def chapter_target_problem(target, index)
  m = CHAPTER_TARGET_RE.match(target)
  entry = m && index.book.entry(m[1])
  return "no chapter #{target.inspect} in the outline" unless entry
  return nil unless m[2]
  unless entry.written?
    return "#{entry.label} is not written yet; link to the chapter itself"
  end
  return nil if index.page_ids[entry.page].include?(m[2])

  "no anchor #{m[2].inspect} in #{entry.label}"
end

# A plain link must lead to a page of the site and an id written on it.
def lint_links(analysis, index, diag)
  analysis.links.each do |link|
    page = link.page || analysis.entry.page
    ids = index.page_ids[page]
    if ids.nil?
      diag.error(link.line, "no page #{page} in the site")
    elsif link.anchor && !ids.include?(link.anchor)
      on = link.page ? "on #{page}" : "on this page"
      diag.error(link.line, "no anchor #{link.anchor.inspect} #{on}")
    end
  end
end

def lint_citations(analysis, index, diag)
  analysis.citations.each do |citation|
    diag.error(citation.line, "empty <ref>") if citation.parts.empty?
    citation.parts.each do |key, _location|
      if !KEY_RE.match?(key.to_s)
        diag.error(citation.line,
                   "citation #{key.inspect} does not start with a source key")
      elsif !index.reference(key)
        diag.error(citation.line, "unknown source key #{key.inspect}; the " \
                                  "manual's References section lists the " \
                                  "book's sources")
      end
    end
  end
end

def lint_front(front, index, diag)
  front.definitions.each do |d|
    diag.error(d.line, "the front matter cannot define terms")
  end
  front.citations.each do |c|
    diag.error(c.line, "the front matter has no notes; cite in a chapter")
  end
  front.figures.each do |f|
    diag.error(f.line, "the front matter cannot hold numbered figures")
  end
  lint_references_in(front, index, diag)
  lint_unmarked_mentions(front, index, diag)
end

# Every term of a written chapter must be defined there.
def lint_term_map(index, diag)
  parsed = index.analyses.select(&:well_formed?).map { |a| a.entry.id }
  index.book.terms.each do |term|
    next unless parsed.include?(term.entry_id) && !index.definitions[term.id]

    home = index.book.entry(term.entry_id)
    diag.error(term.line, "#{home.label} (#{home.id}) is written but does " \
                          "not define #{term.id}; add a " \
                          "<dfn data-term=\"#{term.id}\"> or move the term")
  end
end

# The whole book is also rendered as one page, so every author's id must
# be unique across all chapters.
def lint_unique_ids(analyses, diag)
  first_seen = {}
  analyses.flat_map(&:ids).each do |author_id|
    if first_seen.key?(author_id.id)
      diag.error(author_id.line, "id #{author_id.id.inspect} is already " \
                                 "used at #{first_seen[author_id.id]}")
    else
      first_seen[author_id.id] = author_id.line
    end
  end
end

# ---------------------------------------------------------------------------
# Mentions: terms named before the reader has met them
# ---------------------------------------------------------------------------

# Elements whose text the mention check skips: headings (a heading may
# name what its section is about to explain), code, and the roles whose
# text is a definition, a citation or a link (lint_uses and
# lint_cross_refs check those). A passage marked data-forward (a
# deliberate mention ahead of the explanation) or data-plain (an everyday
# word spelled like a term) is skipped with its attributes.
MENTION_EXEMPT_ELEMENTS = %w[h2 h3 h4 code pre].freeze
MENTION_EXEMPT_ROLES = %i[definition citation term_link cross_reference].freeze
# Attributes whose text a reader sees: a figure's description, a term's
# gloss (read even on a <dfn>), a tooltip.
MENTION_ATTRIBUTES = %w[data-alt data-gloss title].freeze

def marked_aside?(element)
  element.attrs.key?("data-forward") || element.attrs.key?("data-plain")
end

def mention_exempt?(element)
  MENTION_EXEMPT_ELEMENTS.include?(element.name) || marked_aside?(element) ||
    MENTION_EXEMPT_ROLES.include?(element_role(element, top: false))
end

# A stretch of text a reader sees as one: a block element's text through
# its phrasing elements, so a term split by <em> is still found. The text
# of an exempt element becomes MENTION_BARRIER, which no term can match
# across. pieces holds, in order, the byte offset where each text node's
# text starts in text, and that node's line and document order.
MentionRun = Struct.new(:text, :pieces)
MentionPiece = Data.define(:offset, :line, :order)
MENTION_BARRIER = "\u0001"

# Splits a fragment into the runs of text the mention check reads: one for
# the own text of each block element, and one for each attribute a reader
# sees. A phrasing element adds to the run being built; a block element
# closes it, gets runs of its own, and a new run starts after it.
class MentionCollector
  attr_reader :runs

  def self.runs(root)
    collector = new
    collector.collect(root)
    collector.finish_run
    collector.runs
  end

  def initialize
    @runs = []
    @run = MentionRun.new(+"", [])
  end

  def collect(element)
    element.children.each do |child|
      if child.is_a?(Html::TextNode)
        add_text(child)
        next
      end
      add_attributes(child) unless marked_aside?(child)
      if mention_exempt?(child)
        @run.text << MENTION_BARRIER
      elsif child.name == "br"
        @run.text << " "
      elsif PHRASING_ELEMENTS.include?(child.name)
        collect(child)
      else
        finish_run
        collect(child)
        finish_run
      end
    end
  end

  # Close the run being built and start an empty one.
  def finish_run
    @runs << @run unless @run.pieces.empty?
    @run = MentionRun.new(+"", [])
  end

  private

  def add_text(node)
    @run.pieces << MentionPiece.new(offset: @run.text.bytesize,
                                    line: node.line, order: node.order)
    @run.text << node.text
  end

  def add_attributes(element)
    MENTION_ATTRIBUTES.select { |name| element[name] }.each do |name|
      piece = MentionPiece.new(offset: 0, line: element.line,
                               order: element.order)
      @runs << MentionRun.new(element[name].dup, [piece])
    end
  end
end

# The regular expression source for every form of term: each spelling, as
# one word or several separated by any white space (a no-break space
# included), alone or with its plural ending ("s"; "es" after s, x, z, ch
# or sh; "ies" for a consonant and "y"). A spelling with two or more
# capitals (an acronym such as FEBI) matches only as written; any other
# in any case. The <dfn> check and the mention check both use it.
def term_forms(term)
  ([term.text] + term.matches).uniq.map do |spelling|
    words = spelling.split.map { |word| Regexp.escape(word) }
                    .join("[[:space:]]+")
    forms = if /[^aeiou]y\z/i.match?(spelling)
              "(?:#{words}s?|#{words[0..-2]}ies)"
            elsif /(?:s|x|z|ch|sh)\z/i.match?(spelling) then "#{words}(?:es)?"
            else "#{words}s?"
            end
    spelling.count("A-Z") >= 2 ? "(?-i:#{forms})" : "(?i:#{forms})"
  end.join("|")
end

# A term the mention check looks for in one fragment, and the cutoff: the
# document order before which a mention is too early.
MentionCandidate = Data.define(:term, :cutoff, :pattern)

# Warn when the text of a fragment mentions a term before the reader has
# met it: a term introduced in a later chapter (cutoff: everywhere), or
# one introduced later in this chapter (cutoff: its definition; a term
# this chapter fails to define is reported by lint_term_map). A marked use
# (<a data-term>) is checked by lint_uses. Each term is reported once.
def lint_unmarked_mentions(analysis, index, diag)
  pending = index.book.terms.filter_map do |term|
    home = index.book.entry(term.entry_id)
    definition = index.definitions[term.id]
    defined_here = home.equal?(analysis.entry) &&
                   definition&.entry.equal?(analysis.entry)
    cutoff = if home.index > analysis.entry.index then Float::INFINITY
             elsif defined_here then definition.position
             end
    pattern = /(?<![[:alnum:]])(?:#{term_forms(term)})(?![[:alnum:]])/
    MentionCandidate.new(term: term, cutoff: cutoff, pattern: pattern) if cutoff
  end
  MentionCollector.runs(analysis.root).each do |run|
    pending = pending.reject do |candidate|
      line = early_mention(run, candidate)
      next false unless line

      home = index.book.entry(candidate.term.entry_id)
      where = if home.equal?(analysis.entry) then "later in this chapter"
              else "in #{home.label}"
              end
      diag.warning("#{analysis.where}:#{line}",
                   "#{candidate.term.text.inspect} appears before it is " \
                   "explained (#{where}); rephrase, or mark the passage " \
                   "data-forward")
      true
    end
  end
end

# The line of candidate's first mention in run if it comes before the
# cutoff, else nil. Within a run, document order grows with the offset,
# so the first mention is the only one that can be too early. Its line is
# that of the text node it falls in (the last piece starting at or before
# it), plus the line breaks before it in that node.
def early_mention(run, candidate)
  match = candidate.pattern.match(run.text)
  return nil unless match

  offset = match.byteoffset(0).first
  index = run.pieces.bsearch_index { |piece| piece.offset > offset } ||
          run.pieces.size
  piece = run.pieces[[index - 1, 0].max]
  return nil unless piece.order < candidate.cutoff

  before = run.text.byteslice(piece.offset, offset - piece.offset)
  piece.line + before.count("\n")
end

# ---------------------------------------------------------------------------
# Document crops
# ---------------------------------------------------------------------------

# How one crop came out: :rendered with the image's path relative to the
# output directory, or a reason it is a placeholder.
CropResult = Data.define(:status, :image)
# A document's private copy: :verified with its path, or why it is not.
CopyResult = Data.define(:status, :path)
# A PDF page's size in points, or the problem that leaves it unknown.
PageSize = Data.define(:width, :height, :problem) do
  def self.unusable(problem)
    new(width: nil, height: nil, problem: problem)
  end
end

CROP_STATUS_TEXT = {
  disabled: "rendering was turned off (--no-render)",
  unregistered: "the source is not listed in docs/book/sources.txt",
  missing: "no copy of the document was found",
  mismatch: "the copy found is not the recorded edition (SHA-256 differs)",
  too_large: "the copy found is larger than the build reads " \
             "(#{MAX_PDF >> 20} MB for a PDF, #{MAX_IMAGE >> 20} MB for a " \
             "photograph)",
  unreadable: "the copy found could not be read",
  not_jpeg: "the copy is not a JPEG image",
  no_poppler: "pdfinfo or pdftoppm (poppler) is not installed",
  no_magick: "magick (ImageMagick) is not installed",
  failed: "the tools could not render the region"
}.freeze
# Statuses reported as warnings: a copy that is not the one recorded, or a
# tool that is missing or failed. A copy that is simply absent is a note,
# since a reader without the documents still gets a complete book.
CROP_WARNINGS = %i[mismatch too_large unreadable not_jpeg no_poppler no_magick
                   failed].freeze

# Find an executable in PATH, as a shell would, without running a shell,
# and never in a relative directory such as the current one.
def find_executable(name)
  ENV.fetch("PATH", "").split(File::PATH_SEPARATOR).each do |dir|
    next unless dir.start_with?("/")

    candidate = File.join(dir, name)
    return candidate if File.file?(candidate) && File.executable?(candidate)
  end
  nil
end

# A thread that reads io to its end, keeping the first MAX_TOOL_OUTPUT
# bytes, so a talkative tool never blocks on a full pipe.
def drain_thread(io)
  Thread.new do
    kept = +""
    while (chunk = io.read(65_536))
      room = MAX_TOOL_OUTPUT - kept.bytesize
      kept << chunk[0, room] if room.positive?
    end
    kept
  rescue IOError
    kept
  end
end

# Run a tool with an argument vector, never a shell, and a time limit.
# Returns [success, stdout, stderr]. A tool that runs past TOOL_TIMEOUT is
# killed and reported as a failure; so is one still running when the
# build itself is stopped, before the build goes on stopping.
def run_tool(executable, args)
  Open3.popen3([executable, executable], *args) do |stdin, stdout, stderr,
                                                    wait|
    stdin.close
    readers = [drain_thread(stdout), drain_thread(stderr)]
    finished = false
    begin
      finished = !wait.join(TOOL_TIMEOUT).nil?
    ensure
      stop_tool(wait) unless finished
    end
    unless finished
      readers.each(&:kill)
      return [false, "", "killed after #{TOOL_TIMEOUT} s"]
    end
    out, err = readers.map { |reader| collected_output(reader) }
    [wait.value.success?, out, err]
  end
rescue SystemCallError => e
  [false, "", strerror(e)]
end

# Kill a tool and wait for it to end.
def stop_tool(wait)
  Process.kill("KILL", wait.pid)
rescue Errno::ESRCH
  nil
ensure
  wait.join
end

# What a drain thread kept. A process the tool left behind may hold the
# pipe open after the tool exits, so the output is awaited for at most
# OUTPUT_GRACE seconds, and is empty after that.
def collected_output(reader)
  return reader.value if reader.join(OUTPUT_GRACE)

  reader.kill
  ""
end

# The pixel rectangle [x, y, width, height] that box (fractions of the
# page) covers on a page of width by height pixels, kept inside the page.
def crop_pixels(box, width, height)
  left, top, right, bottom = box
  x = (left * width).floor.clamp(0, width - 1)
  y = (top * height).floor.clamp(0, height - 1)
  [x, y, ((right * width).ceil - x).clamp(1, width - x),
   ((bottom * height).ceil - y).clamp(1, height - y)]
end

# Renders document crops. Each document is copied once into a private
# temporary directory and hashed as it is copied, for two reasons: the
# tools read exactly the bytes that were checked against sources.txt, and
# they are given a name the build chose (document-N.pdf, photo-N.jpg),
# in which no tool can find an option, or, as ImageMagick may in a
# reader's file name, a frame ("name[0]") or a pattern ("%d"). Each crop
# is made in a directory of its own below that, checked to be a PNG of
# bounded size, and only then written to the site, named by the figure's
# id.
class CropRenderer
  # Yield a renderer whose private directory exists for the block. With
  # render false it renders nothing, and every crop is a placeholder.
  def self.open(store:, overrides:, output:, render:, diag:)
    Dir.mktmpdir("build-book-") do |dir|
      yield new(store: store, overrides: overrides, output: output,
                render: render, diag: diag, dir: dir)
    end
  end

  def initialize(store:, overrides:, output:, render:, diag:, dir:)
    @store = store
    @overrides = overrides
    @output = output
    @render = render
    @diag = diag
    @dir = dir
    @copies = {} # source key => CopyResult
    @pdfinfo = find_executable("pdfinfo")
    @pdftoppm = find_executable("pdftoppm")
    @magick = find_executable("magick")
  end

  # Render figure's crop, or say why it stays a placeholder.
  def render(figure)
    source = figure.spec.source
    return result(:disabled, figure) unless @render

    unless @copies.key?(source.key)
      path = File.expand_path(@overrides[source.key] ||
                              File.join(@store, source.relative_path))
      @copies[source.key] = private_copy(path, source, @copies.size)
    end
    copy = @copies[source.key]
    return result(copy.status, figure) unless copy.status == :verified

    Dir.mktmpdir("crop-", @dir) do |work|
      if source.kind == :pdf
        render_pdf(copy.path, figure, work)
      else
        render_photo(copy.path, figure, work)
      end
    end
  end

  private

  def result(status, figure, detail = nil)
    message = "crop #{figure.id}: #{CROP_STATUS_TEXT[status]}"
    message += " (#{detail})" if detail
    if CROP_WARNINGS.include?(status)
      @diag.warning(figure.line, message)
    elsif status != :disabled
      @diag.note(figure.line, message)
    end
    CropResult.new(status: status, image: nil)
  end

  # Copy the file at path into the private directory as copy number n,
  # hashing it on the way. The copy is :verified when it is the file
  # sources.txt records (and, for a photograph, starts like a JPEG).
  def private_copy(path, source, n)
    return CopyResult.new(status: :missing, path: nil) unless File.file?(path)

    limit = source.kind == :pdf ? MAX_PDF : MAX_IMAGE
    name = source.kind == :pdf ? "document-#{n}.pdf" : "photo-#{n}.jpg"
    copy = File.join(@dir, name)
    digest = Digest::SHA256.new
    size = 0
    new_file = File::WRONLY | File::CREAT | File::EXCL | File::BINARY
    File.open(path, "rb") do |input|
      File.open(copy, new_file, 0o600) do |output|
        while (chunk = input.read(1 << 20))
          size += chunk.bytesize
          return CopyResult.new(status: :too_large, path: nil) if size > limit

          digest << chunk
          output.write(chunk)
        end
      end
    end
    not_jpeg = source.kind == :jpeg &&
               File.binread(copy, 3) != JPEG_SIGNATURE
    status = if digest.hexdigest != source.sha256 then :mismatch
             elsif not_jpeg then :not_jpeg
             else :verified
             end
    CopyResult.new(status: status, path: status == :verified ? copy : nil)
  rescue SystemCallError
    CopyResult.new(status: :unreadable, path: nil)
  end

  # The box is a fraction of the page as a reader sees it: the CropBox,
  # whose size pdfinfo reports and which pdftoppm renders with -cropbox.
  def render_pdf(pdf, figure, dir)
    return result(:no_poppler, figure) unless @pdfinfo && @pdftoppm

    spec = figure.spec
    size = page_size(pdf, spec.page)
    return result(:failed, figure, size.problem) if size.problem

    scale = spec.dpi / 72.0
    page_width = (size.width * scale).floor
    page_height = (size.height * scale).floor
    if page_width < 1 || page_height < 1
      return result(:failed, figure,
                    "the page is too small at #{spec.dpi} dpi")
    end

    x, y, width, height = crop_pixels(spec.box, page_width, page_height)
    if width * height > MAX_CROP_PIXELS
      return result(:failed, figure, "crop too large")
    end

    prefix = File.join(dir, "crop")
    page = spec.page.to_s
    ok, _out, err = run_tool(@pdftoppm,
                             ["-f", page, "-l", page, "-r", spec.dpi.to_s,
                              "-cropbox", "-x", x.to_s, "-y", y.to_s,
                              "-W", width.to_s, "-H", height.to_s,
                              "-png", "-singlefile", pdf, prefix])
    unless ok && png_ok?("#{prefix}.png")
      return result(:failed, figure, first_line(err))
    end

    install("#{prefix}.png", figure)
  end

  # The page's CropBox size in points, rotation applied, or the problem
  # that leaves it unknown or unusable.
  def page_size(pdf, page)
    ok, out, err = run_tool(@pdfinfo, ["-f", page.to_s, "-l", page.to_s, pdf])
    return PageSize.unusable("pdfinfo: #{first_line(err)}") unless ok

    pages = out[/^Pages:\s+(\d+)/, 1].to_i
    unless page.between?(1, pages)
      return PageSize.unusable("the document has #{pages} pages")
    end

    m = /^Page\s+#{page}\s+size:\s+([\d.]+)\s+x\s+([\d.]+)/.match(out)
    return PageSize.unusable("pdfinfo gave no page size") unless m

    width = m[1].to_f
    height = m[2].to_f
    if width < 1 || height < 1
      return PageSize.unusable("the page is smaller than 1 point")
    end

    rotation = out[/^Page\s+#{page}\s+rot:\s+(\d+)/, 1].to_i
    width, height = height, width if [90, 270].include?(rotation % 360)
    PageSize.new(width: width, height: height, problem: nil)
  end

  # The "jpeg:" prefix makes ImageMagick use its JPEG decoder whatever the
  # bytes say, and MAGICK_LIMITS bound what decoding may cost. The box is a
  # fraction of the photograph as a viewer shows it, after the camera's
  # orientation tag is applied.
  def render_photo(photo, figure, dir)
    return result(:no_magick, figure) unless @magick

    input = "jpeg:#{photo}"
    ok, out, err = run_tool(@magick, [*MAGICK_LIMITS, input, "-auto-orient",
                                      "-format", "%m %w %h", "info:"])
    size = /\AJPEG (\d+) (\d+)\z/.match(out.strip)
    unless ok && size
      return result(:failed, figure, ok ? "not a plain JPEG" : first_line(err))
    end

    x, y, width, height = crop_pixels(figure.spec.box, size[1].to_i,
                                      size[2].to_i)
    if width * height > MAX_CROP_PIXELS
      return result(:failed, figure, "crop too large")
    end

    output = File.join(dir, "crop.png")
    ok, _out, err = run_tool(@magick,
                             [*MAGICK_LIMITS, input, "-auto-orient",
                              "-crop", "#{width}x#{height}+#{x}+#{y}",
                              "+repage", "-strip", "png24:#{output}"])
    unless ok && png_ok?(output)
      return result(:failed, figure, first_line(err))
    end

    install(output, figure)
  end

  def install(png, figure)
    name = "doc-figures/#{figure.spec.id}.png"
    @output.write(name, File.binread(png))
    CropResult.new(status: :rendered, image: name)
  end

  def png_ok?(path)
    File.file?(path) &&
      File.size(path).between?(PNG_SIGNATURE.size + 1, MAX_PNG) &&
      File.binread(path, PNG_SIGNATURE.size) == PNG_SIGNATURE
  end

  def first_line(text)
    text.to_s.lines.first.to_s.strip[0, 160]
  end
end

# ---------------------------------------------------------------------------
# The output directory
# ---------------------------------------------------------------------------

# The site is written into a new directory beside the output directory
# and, once complete, swapped into its place, so a reader (or a browser
# reloading a page) sees no site or a complete one, never one half
# written, and no file of an earlier build survives. The new directory is
# the build's own (made by mkdir), and every name written into it has a
# form NAME_RE allows, so every file lands inside it.
#
# On failure: a build that stops before publish deletes its new directory
# (discard) and leaves the old site as it was. publish keeps the old site
# too unless the new one takes its place; see there. A build killed
# outright leaves its directory behind, and a later build sweeps it once
# it is older than STALE_AGE (see sweep_stale).
class OutputDir
  NAME_RE = %r{\A(?:(?:figures|doc-figures)/)?
               [a-z0-9][a-z0-9_-]*\.(?:html|css|svg|png)\z}x
  STAMP_TEXT = "The CM-2 book, written by tools/book/build-book.rb. " \
               "The next build replaces this directory.\n"
  ATTEMPTS = 3

  # out is the output directory, already checked by check_output_dir. The
  # new directory is named "OUT.new-" and 16 random hexadecimal digits,
  # and the old site is renamed to that name and ".old"; staging_name?
  # recognises exactly these names.
  def initialize(out)
    @out = out
    parent = File.dirname(out)
    FileUtils.mkdir_p(parent)
    sweep_stale(parent)
    random = Random.urandom(8).unpack1("H*")
    @staging = File.join(parent, "#{File.basename(out)}.new-#{random}")
    Dir.mkdir(@staging)
    @old = "#{@staging}.old"
    begin
      File.chmod(0o755, @staging)
      File.write(File.join(@staging, STAMP), STAMP_TEXT)
    rescue SystemCallError
      # Without the stamp no later build would sweep the directory.
      FileUtils.rm_rf(@staging)
      raise
    end
  end

  def write(name, data)
    unless NAME_RE.match?(name)
      raise ArgumentError, "#{name.inspect} is not a name the site uses"
    end

    path = File.join(@staging, name)
    FileUtils.mkdir_p(File.dirname(path))
    File.binwrite(path, data)
  end

  # Put the finished site in place of the old one: rename the old site, if
  # any, to @old, rename the new one into place, then delete @old. If
  # another build put its site in place between the two renames, the
  # attempt is repeated, and that site is replaced in turn. If the second
  # rename fails otherwise, or the build is stopped between the renames,
  # the old site is renamed back before the failure goes on.
  def publish
    ATTEMPTS.times do
      begin
        move_aside
        File.rename(@staging, @out)
      rescue Errno::EEXIST, Errno::ENOTEMPTY
        FileUtils.rm_rf(@old)
        next
      rescue Exception # rubocop:disable Lint/RescueException
        restore
        raise
      end
      FileUtils.rm_rf(@old)
      return
    end
    raise InputError, "could not put the site in place at #{@out}: " \
                      "other builds kept replacing it"
  end

  # Delete what a build leaves beside the site: the new directory of a
  # build that did not finish, and the old site once the new one has taken
  # its place (when the build was stopped before publish deleted it).
  def discard
    FileUtils.rm_rf(@old) unless File.exist?(@staging)
    FileUtils.rm_rf(@staging)
  end

  private

  # Rename the current site, if there is one, to @old.
  def move_aside
    File.rename(@out, @old)
  rescue Errno::ENOENT
    nil
  end

  # Rename the old site, if it was moved aside, back into place; if
  # another site already stands there, the old one is no longer wanted.
  def restore
    File.rename(@old, @out) if File.exist?(@old)
  rescue SystemCallError
    FileUtils.rm_rf(@old)
  end

  # Delete the directories builds that were killed left beside the output
  # directory: a directory (not a link) with a name a build gives
  # (staging_name?) that holds STAMP and is older than STALE_AGE. A build
  # takes seconds, so nothing that old belongs to a running build; and the
  # name and the stamp together keep a reader's directory with a similar
  # name from being taken for one. An entry that vanishes while it is
  # looked at, as when another build sweeps it first, is already gone.
  def sweep_stale(parent)
    Dir.children(parent).each do |name|
      next unless staging_name?(name)

      path = File.join(parent, name)
      begin
        status = File.lstat(path)
      rescue Errno::ENOENT
        next
      end
      next unless status.directory? && File.file?(File.join(path, STAMP))
      next unless Time.now - status.mtime > STALE_AGE

      FileUtils.rm_rf(path)
    end
  end

  # True when name is one a build gives the directories beside the site.
  def staging_name?(name)
    stem = "#{Regexp.escape(File.basename(@out))}\\.new-\\h{16}"
    /\A#{stem}(?:\.old)?\z/.match?(name)
  end
end

# ---------------------------------------------------------------------------
# Rendering
# ---------------------------------------------------------------------------

# Every link the book's content makes to a page or an anchor is made here.
# Each page links to another by its file name and an anchor; in
# print.html, which holds the contents, every chapter, the glossary and
# the references, a link to one of those becomes an anchor on that one
# page. print_anchors maps each page print.html includes to the id of its
# section there. The site's own navigation (the bar, the pager, a
# chapter's list of sections) names files or same-page anchors directly.
class Linker
  def initialize(print_anchors, mode, page)
    @print_anchors = print_anchors
    @mode = mode
    @page = page
  end

  # The same linker for another page, or for print.html (mode :print).
  def for_page(page, mode = @mode)
    Linker.new(@print_anchors, mode, page)
  end

  # The href of anchor on page, or of the page itself.
  def href(page, anchor = nil)
    if @mode == :print && @print_anchors.key?(page)
      "##{anchor || @print_anchors[page]}"
    elsif page == @page
      anchor ? "##{anchor}" : page
    else
      anchor ? "#{page}##{anchor}" : page
    end
  end
end

# Turns one analysed fragment into markup, element by element, choosing
# what the page shows for each by its element_role.
class FragmentRenderer
  def initialize(index, analysis, crops, linker, manual_hrefs)
    @index = index
    @analysis = analysis
    @entry = analysis.entry
    @crops = crops
    @linker = linker
    @manual_hrefs = manual_hrefs
    @figures_at = analysis.figures.to_h { |f| [f.position, f] }
    @notes = []
    @note_numbers = {}
  end

  # The fragment's markup. mini_toc, the chapter's table of contents, goes
  # after the opening <p class="lede">, or first when there is none.
  def render(mini_toc = nil)
    top = @analysis.root.children
    parts = top.map { |node| node(node, top: true) }
    if mini_toc
      lede = top.index do |n|
        n.is_a?(Html::Element) && n.name == "p" && n.classes.include?("lede")
      end
      parts.insert(lede ? lede + 1 : 0, "\n", mini_toc)
    end
    Out.join(parts)
  end

  private

  def node(node, top: false)
    node.is_a?(Html::TextNode) ? node.text : element(node, top: top)
  end

  def inner(element)
    element.children.map { |child| node(child) }
  end

  def element(element, top:)
    case element_role(element, top: top)
    when :citation then citation(element)
    when :figure then figure(element)
    when :definition then definition(element)
    when :cross_reference
      cross_reference(element, cross_reference_attribute(element))
    when :term_link then term_link(element)
    when :closing then closing_section(element, closing_kind(element))
    else author_element(element)
    end
  end

  # An element as the chapter wrote it, with the attributes that pass
  # attribute_problem (an href resolved by the linker) and prefix before
  # its content; this is the one place an author's id reaches the page
  # (see page_id). A passage marked established, inference or unknown is
  # labelled so. An element a chapter may not use is shown as text, so the
  # page shows what went wrong.
  def author_element(element, prefix: nil)
    unless AUTHOR_ELEMENTS.include?(element.name)
      void = Html::VOID_ELEMENTS.include?(element.name)
      closing = void ? nil : "</#{element.name}>"
      return Out.join("<#{element.name}>", inner(element), closing)
    end

    attrs = {}
    element.attrs.each do |name, value|
      next unless OUTPUT_ATTRIBUTES.include?(name)
      next if attribute_problem(element.name, name, value)

      if name == "href"
        page, anchor = split_href(value)
        value = @linker.href(page || @entry.page, anchor)
      end
      attrs[name.to_sym] = value
    end
    certainty = (element.classes & CERTAINTY_CLASSES).first
    return Out.el(element.name, attrs, prefix, inner(element)) unless certainty

    attrs[:class] = (attrs[:class].split + ["certainty"]).uniq.join(" ")
    label = Out.el("span", { class: "cert-label" }, certainty.capitalize)
    Out.el(element.name, attrs, prefix, label, " ", inner(element))
  end

  # A closing section gets its heading, and "Where this comes from" the
  # chapter's notes, which are complete once its own content is rendered,
  # since it ends the chapter.
  def closing_section(element, kind)
    body = inner(element)
    notes = kind == "sources" ? notes_list : nil
    Out.el("section", { class: kind, id: generated_id(kind, @entry.id) },
           "\n", Out.el("h2", {}, CLOSING_SECTIONS[kind]), body, notes)
  end

  def definition(element)
    first = @index.definitions[element["data-term"].to_s]
    is_first = first && first.entry.equal?(@entry) &&
               first.position == element.order
    id = is_first ? generated_id("term", first.term_id) : nil
    Out.el("dfn", { class: "term-def", id: id }, inner(element))
  end

  def term_link(element)
    term = @index.book.term(element["data-term"])
    definition = term && @index.definitions[term.id]
    if definition
      href = @linker.href(definition.entry.page, generated_id("term", term.id))
      title = Html.squeeze(definition.gloss.to_s)
      Out.el("a", { class: "term", href: href, title: title }, inner(element))
    else
      home = term && @index.book.entry(term.entry_id)
      title = if home then "Explained in #{home.label}, not yet written"
              else "Undefined term"
              end
      Out.el("span", { class: "term planned", title: title }, inner(element))
    end
  end

  # A link to a figure, a chapter (or a section of one) or a manual's
  # section. An empty element gets the target's label as its text. A
  # target that cannot be linked (a missing one, or a manual when the site
  # is outside the repository) is shown as text.
  def cross_reference(element, attribute)
    href, label = cross_reference_target(element[attribute], attribute)
    content = element.children.empty? ? label : inner(element)
    return Out.el("span", { class: "xref" }, content) unless href

    Out.el("a", { class: "xref", href: href }, content)
  end

  def cross_reference_target(target, attribute)
    case attribute
    when "data-fig"
      figure = @index.figures[target]
      return [nil, "Figure ?"] unless @index.shown_figure?(figure)

      href = @linker.href(figure.entry.page, generated_id("fig", figure.id))
      [href, @index.figure_label(figure)]
    when "data-chapter"
      m = CHAPTER_TARGET_RE.match(target)
      entry = m && @index.book.entry(m[1])
      return [nil, "Chapter ?"] unless entry
      return [@linker.href(entry.page, m[2]), entry.label] if entry.written?

      [@linker.href("index.html", generated_id("toc", entry.id)), entry.label]
    else
      document = MANUAL_DOCUMENTS.find { |d| d.attribute == attribute }
      base = @manual_hrefs[attribute]
      anchor = @index.manual_sections[attribute][target]
      href = base && anchor ? "#{base}##{anchor}" : nil
      [href, "#{document.label} \u00a7#{target}"]
    end
  end

  # A <figure> becomes a numbered diagram or document crop with its
  # caption. A figure with problems, or one that repeats an earlier
  # figure's id, is shown as a broken figure, its caption unnumbered.
  def figure(element)
    figure = @figures_at[element.order]
    caption = element.elements.find { |child| child.name == "figcaption" }
    unless @index.shown_figure?(figure)
      notice = Out.el("p", { class: "crop-missing" },
                      "This figure has errors; the build output says what " \
                      "is wrong.")
      return Out.el("figure", { class: "figure broken" }, "\n", notice,
                    caption && author_element(caption), "\n")
    end

    number = Out.el("span", { class: "fig-num" },
                    "#{@index.figure_label(figure)}.")
    if figure.spec.svg
      media = Out.el("img", { src: "figures/#{figure.spec.svg}",
                              alt: figure.alt })
      kind = nil
      css = "figure diagram"
    else
      crop = @crops[figure.id]
      media = if crop&.status == :rendered
                Out.el("img", { src: crop.image, alt: figure.alt })
              else
                placeholder(figure, crop)
              end
      kind = [Out.el("span", { class: "fig-kind" },
                     "From the original document."), " "]
      css = "figure document"
    end
    Out.el("figure", { class: css, id: generated_id("fig", figure.id) },
           "\n", media, "\n",
           author_element(caption, prefix: [number, " ", kind]), "\n")
  end

  # The box shown in place of a crop that was not rendered: what it is,
  # why it is missing, and how to get it.
  def placeholder(figure, crop)
    spec = figure.spec
    source = spec.source
    where = if source.kind == :pdf then "PDF page #{spec.page}"
            else "photograph #{spec.page}"
            end
    region = spec.box.map { |f| format("%.3g", f) }.join(" ")
    code = ->(text) { Out.el("code", {}, text) }
    how = ["save your copy as ", code.call(source.relative_path),
           " in the document store (", code.call("--docs DIR"), " or ",
           code.call("CM2_BOOK_DOCS"), "; by default ",
           code.call(".chipdocs/raw"), " in the repository), or pass ",
           code.call("--doc #{source.key}=PATH"),
           ". The copy must be the edition with SHA-256 ",
           Out.el("code", { class: "hash" }, source.sha256)]
    why = CROP_STATUS_TEXT[crop&.status || :unregistered]
    what = "Document figure: #{spec.crop_key}, #{where}, region #{region}."
    reason = "This picture is a region of a third-party document, so it " \
             "is not kept with the book. It was not rendered because " \
             "#{why}. To see it, "
    Out.el("div", { class: "crop-missing", role: "img",
                    "aria-label": figure.alt },
           Out.el("p", { class: "crop-what" }, what),
           Out.el("p", {}, reason, how, ", then rebuild."),
           Out.el("p", { class: "crop-alt" }, "What it shows: #{figure.alt}"))
  end

  # A footnote-style marker for a <ref>; identical citations share a note.
  def citation(element)
    parts = citation_parts(element.text)
    signature = parts.map do |key, location|
      "#{key} #{Html.squeeze(location)}"
    end.join("; ")
    first = !@note_numbers.key?(signature)
    if first
      @notes << note(parts)
      @note_numbers[signature] = @notes.size
    end
    number = @note_numbers[signature]
    href = @linker.href(@entry.page, generated_id("note", @entry.id, number))
    id = first ? generated_id("cite", @entry.id, number) : nil
    Out.el("sup", { class: "cite" },
           Out.el("a", { href: href, id: id }, number.to_s))
  end

  def note(parts)
    parts.each_with_index.map do |(key, location), i|
      link = if @index.reference(key)
               href = @linker.href("references.html", generated_id("ref", key))
               Out.el("a", { href: href }, key)
             else
               key
             end
      # A location that starts with a comma follows the key directly.
      separator = location.empty? || location.start_with?(",") ? "" : " "
      [i.zero? ? nil : "; ", link, separator, location]
    end
  end

  def notes_list
    return nil if @notes.empty?

    items = @notes.each_with_index.map do |note, i|
      number = i + 1
      href = @linker.href(@entry.page, generated_id("cite", @entry.id, number))
      back = Out.el("a", { class: "back", href: href,
                           "aria-label": "Back to the text" }, "\u21a9")
      item = Out.el("li", { id: generated_id("note", @entry.id, number) },
                    note, " ", back)
      ["\n", item]
    end
    ["\n", Out.el("h3", {}, "Notes"), "\n",
     Out.el("ol", { class: "notes" }, items, "\n"), "\n"]
  end
end

# Writes the site's pages, stylesheet and diagrams through output.
class Site
  def initialize(index, crops, css, diagrams, manual_hrefs, output)
    @index = index
    @book = index.book
    @crops = crops
    @css = css
    @diagrams = diagrams
    @manual_hrefs = manual_hrefs
    @output = output
    @written = @book.entries.select(&:written?)
    print_anchors = SITE_PAGES.select(&:print_anchor).to_h do |p|
      [p.file, p.print_anchor]
    end
    @written.each do |entry|
      print_anchors[entry.page] = generated_id("chapter", entry.id)
    end
    @linker = Linker.new(print_anchors, :page, "index.html")
  end

  def write
    @output.write("book.css", @css)
    @index.figures.each_value do |figure|
      name = figure.spec&.svg
      next unless name && @index.shown_figure?(figure)

      @output.write("figures/#{name}", @diagrams[name])
    end
    @written.each_with_index do |entry, i|
      article = chapter_article(entry, @linker.for_page(entry.page))
      pager = pager(i.zero? ? nil : @written[i - 1], @written[i + 1])
      write_page(entry.page, "#{entry.label}. #{entry.title}", article, pager)
    end
    SITE_PAGES.each do |site_page|
      mode = site_page.file == "print.html" ? :print : :page
      linker = @linker.for_page(site_page.file, mode)
      content = send(site_page.builder, linker)
      write_page(site_page.file, site_page.title, content, nil)
    end
  end

  private

  # Write a page: content inside the frame every page shares. title is the
  # page's own title, or nil for the contents page, whose title is the
  # book's.
  def write_page(name, title, content, pager)
    nav = SITE_PAGES.map do |site_page|
      current = site_page.file == name ? "page" : nil
      link = Out.el("a", { href: site_page.file, "aria-current": current },
                    site_page.nav)
      [link, " "]
    end
    viewport = { name: "viewport",
                 content: "width=device-width, initial-scale=1" }
    page_title = title ? "#{title} - #{@book.title}" : @book.title
    head = Out.el("head", {}, "\n", Out.el("meta", { charset: "utf-8" }), "\n",
                  Out.el("meta", viewport), "\n",
                  Out.el("title", {}, page_title), "\n",
                  Out.el("link", { rel: "stylesheet", href: "book.css" }), "\n")
    book_title = Out.el("a", { class: "book-title", href: "index.html" },
                        @book.title)
    site_nav = Out.el("nav", { class: "site-nav", "aria-label": "Book" }, nav)
    header = Out.el("header", { class: "site-header" }, "\n",
                    book_title, "\n", site_nav, "\n")
    skip = Out.el("a", { class: "skip", href: "#book_main" },
                  "Skip to the text")
    main = Out.el("main", { id: "book_main" }, "\n", content, "\n")
    foot = Out.el("footer", { class: "site-footer" }, "\n", footer, "\n")
    body = Out.el("body", {}, "\n", skip, "\n", header, "\n", main, "\n",
                  pager && [pager, "\n"], foot, "\n")
    html = Out.el("html", { lang: "en" }, "\n", head, "\n", body, "\n")
    @output.write(name, Html.ascii("<!DOCTYPE html>\n#{html.html}\n"))
  end

  def footer
    rendered = @crops.values.count { |c| c.status == :rendered }
    Out.el("p", {}, "Built from the cm2 repository's ",
           Out.el("code", {}, "docs/book"),
           ". Diagrams are drawn for this book. Document figures are " \
           "rendered from your own copies at build time (#{rendered} of " \
           "#{@crops.size} rendered in this build) and are not part of the " \
           "repository. No script; no remote resources.")
  end

  def pager(previous, following)
    links = [
      previous && Out.el("a", { class: "prev", href: previous.page },
                         "\u2190 #{previous.label}. #{previous.title}"),
      Out.el("a", { class: "up", href: "index.html" }, "Contents"),
      following && Out.el("a", { class: "next", href: following.page },
                          "#{following.label}. #{following.title} \u2192")
    ].compact
    Out.el("nav", { class: "pager", "aria-label": "Chapters" },
           links.flat_map { |l| [l, "\n"] })
  end

  MARKUP_ERROR = "This part of the book has markup errors and is not " \
                 "shown; the build output lists them."

  # A fragment's markup, or a notice when it is not well formed.
  def fragment(analysis, linker, mini_toc = nil)
    unless analysis.well_formed?
      return Out.el("p", { class: "crop-missing" }, MARKUP_ERROR)
    end

    FragmentRenderer.new(@index, analysis, @crops, linker, @manual_hrefs)
                    .render(mini_toc)
  end

  def chapter_article(entry, linker)
    analysis = @index.analyses.find { |a| a.entry.equal?(entry) }
    part = if entry.part.title
             "#{entry.part.label}: #{entry.part.title} \u00b7 "
           else
             ""
           end
    label = Out.el("p", { class: "chapter-label" }, "#{part}#{entry.label}")
    head = Out.el("header", { class: "chapter-head" }, "\n", label, "\n",
                  Out.el("h1", {}, entry.title), "\n")
    toc = analysis.well_formed? ? mini_toc(analysis) : nil
    Out.el("article", { class: "chapter",
                        id: generated_id("chapter", entry.id) },
           "\n", head, "\n", fragment(analysis, linker, toc), "\n")
  end

  # The chapter's table of contents: its sections and the two closing ones.
  # Its links stay on the chapter's page in every mode.
  def mini_toc(analysis)
    closing = CLOSING_SECTIONS.map do |kind, heading|
      [generated_id(kind, analysis.entry.id), heading]
    end
    items = analysis.sections.map { |s| [s.id, s.title] } + closing
    list = items.map do |anchor, title|
      ["\n", Out.el("li", {}, Out.el("a", { href: "##{anchor}" }, title))]
    end
    Out.el("nav", { class: "mini-toc", "aria-label": "In this chapter" }, "\n",
           Out.el("p", {}, "In this chapter"), "\n",
           Out.el("ol", {}, list, "\n"), "\n")
  end

  def contents_page(linker)
    front = @index.front && fragment(@index.front, linker)
    subtitle = if @book.subtitle
                 Out.el("p", { class: "subtitle" }, @book.subtitle)
               end
    head = Out.el("header", { class: "book-head" }, "\n",
                  Out.el("h1", {}, @book.title), "\n", subtitle)
    Out.join(head, "\n", Out.el("div", { class: "front" }, "\n", front, "\n"),
             "\n", table_of_contents(linker))
  end

  def table_of_contents(linker)
    parts = @book.parts.map do |part|
      heading = part.title ? "#{part.label}. #{part.title}" : part.label
      items = part.entries.map { |entry| ["\n", toc_item(entry, linker)] }
      ["\n", Out.el("li", { class: "toc-part" }, Out.el("h3", {}, heading),
                    "\n", Out.el("ol", { class: "toc-entries" }, items, "\n"))]
    end
    other_pages = SITE_PAGES.reject { |p| p.file == "index.html" }
    extras = other_pages.each_with_index.map do |site_page, i|
      link = Out.el("a", { href: linker.href(site_page.file) }, site_page.long)
      [i.zero? ? nil : " \u00b7 ", link]
    end
    status = if @written.size == @book.entries.size
               "All #{@written.size} chapters and appendices are written."
             else
               "#{@written.size} of #{@book.entries.size} chapters and " \
                 "appendices are written; the others are listed with the " \
                 "question they will answer."
             end
    Out.el("section", { class: "toc", id: generated_id("book", "contents") },
           "\n", Out.el("h2", {}, "Contents"),
           "\n", Out.el("p", { class: "toc-status" }, status),
           "\n", Out.el("ol", { class: "toc-parts" }, parts, "\n"),
           "\n", Out.el("p", { class: "toc-extra" }, extras), "\n")
  end

  def toc_item(entry, linker)
    question = if entry.question
                 Out.el("span", { class: "toc-question" }, entry.question)
               end
    label = Out.el("span", { class: "toc-label" }, "#{entry.label}.")
    id = generated_id("toc", entry.id)
    if entry.written?
      link = Out.el("a", { href: linker.href(entry.page) }, label, " ",
                    entry.title)
      Out.el("li", { id: id, class: "written" }, link, " ", question)
    else
      planned = Out.el("span", { class: "toc-planned" }, "(planned)")
      Out.el("li", { id: id, class: "planned" }, label, " ", entry.title, " ",
             planned, " ", question)
    end
  end

  def glossary(linker)
    terms = @index.definitions.values.sort_by do |d|
      d.text.downcase.sub(/\A[^a-z0-9]+/, "")
    end
    items = terms.map do |d|
      href = linker.href(d.entry.page, generated_id("term", d.term_id))
      link = Out.el("a", { href: href }, d.text)
      term = Out.el("dt", { id: generated_id("gloss", d.term_id) }, link)
      where = Out.el("span", { class: "where" }, "#{d.entry.label}.")
      gloss = Out.el("dd", {}, Html.squeeze(d.gloss.to_s), " ", where)
      ["\n", term, "\n", gloss]
    end
    Out.el("section", { class: "glossary",
                        id: generated_id("book", "glossary") }, "\n",
           Out.el("h1", {}, "Glossary"), "\n",
           Out.el("p", {}, "Every term the book explains, in its own words, " \
                           "with a link to the place where it is first " \
                           "explained. Only chapters already written " \
                           "contribute terms."), "\n",
           Out.el("dl", {}, items, "\n"), "\n")
  end

  def references(linker)
    list = @index.references
    groups = list.groups.map do |group|
      items = group.references.map { |r| reference_item(r, linker) }
      ["\n", Out.el("h2", {}, group.name), "\n",
       Out.el("dl", { class: "refs" }, items, "\n")]
    end
    unless list.leads.empty?
      leads = list.leads.map { |lead| ["\n", Out.el("li", {}, lead)] }
      groups << ["\n", Out.el("h2", {}, "Leads to read"), "\n",
                 Out.el("ul", { class: "leads" }, leads, "\n")]
    end
    introduction = Out.el(
      "p", {},
      "The book shares its list of sources with the cm2 reference manual (",
      Out.el("code", {}, "docs/cm2-manual.md"),
      "), from whose References section this page is generated. Page " \
      "numbers in notes are PDF pages of the scans listed here, unless an " \
      "entry says otherwise."
    )
    Out.el("section", { class: "references",
                        id: generated_id("book", "references") }, "\n",
           Out.el("h1", {}, "References"), "\n", introduction, groups, "\n")
  end

  # A source and its description, with the chapters that cite it.
  def reference_item(reference, linker)
    citing = @index.analyses.select do |a|
      a.citations.any? { |c| c.parts.any? { |key, _| key == reference.key } }
    end
    cited = citing.each_with_index.map do |a, i|
      link = Out.el("a", { href: linker.href(a.entry.page) }, a.entry.label)
      [i.zero? ? nil : ", ", link]
    end
    cited_html = unless cited.empty?
                   [" ", Out.el("span", { class: "cited" }, "Cited in ", cited,
                                ".")]
                 end
    ["\n", Out.el("dt", { id: generated_id("ref", reference.key) },
                  reference.key),
     "\n", Out.el("dd", {}, reference.html, cited_html)]
  end

  # Each chapter's figures, by number, with the first sentence of each
  # caption.
  def figure_index(linker)
    sections = @written.filter_map do |entry|
      figures = @index.figures.values.select do |f|
        f.entry.equal?(entry) && @index.shown_figure?(f)
      end
      next nil if figures.empty?

      items = figures.sort_by(&:number).map do |f|
        kind = if f.spec.svg then "diagram"
               elsif @crops[f.id]&.status == :rendered then "document crop"
               else "document crop, not rendered"
               end
        caption = f.caption.to_s
        first_sentence = caption[/\A.*?[.!?](?=\s|\z)/] || caption
        href = linker.href(entry.page, generated_id("fig", f.id))
        link = Out.el("a", { href: href }, @index.figure_label(f))
        kind_label = Out.el("span", { class: "fig-kind" }, "(#{kind})")
        ["\n", Out.el("li", {}, link, " #{first_sentence} ", kind_label)]
      end
      ["\n", Out.el("h2", {}, "#{entry.label}. #{entry.title}"), "\n",
       Out.el("ul", { class: "fig-list" }, items, "\n")]
    end
    Out.el("section", { class: "figure-index" }, "\n",
           Out.el("h1", {}, "Index of figures"), "\n",
           Out.el("p", {}, "Diagrams are drawn for this book and redraw " \
                           "facts in its own style. Document crops are " \
                           "regions of historical documents, rendered from " \
                           "your own copies."),
           sections, "\n")
  end

  def print_book(linker)
    articles = @written.map { |entry| ["\n", chapter_article(entry, linker)] }
    Out.el("div", { class: "print-book" }, "\n", contents_page(linker),
           articles, "\n", glossary(linker), "\n", references(linker), "\n")
  end
end

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

Options = Struct.new(:out, :store, :overrides, :render, :strict, :root,
                     keyword_init: true)

def parse_options(argv)
  options = Options.new(out: nil, store: nil, overrides: {}, render: true,
                        strict: false, root: SCRIPT_ROOT)
  parser = OptionParser.new do |o|
    o.banner = "usage: build-book.rb [-o DIR] [--docs DIR] " \
               "[--doc KEY=PATH]... [--no-render] [--strict] [--root DIR]"
    o.on("--doc KEY=PATH", "file to use for source KEY") do |value|
      key, path = value.split("=", 2)
      unless key && path && SOURCE_KEY_RE.match?(key) && !path.empty?
        raise UsageError, "--doc needs KEY=PATH"
      end

      options.overrides[key] = path
    end
    o.on("--docs DIR", "document store for crops") { |dir| options.store = dir }
    o.on("--no-render", "do not render document crops") do
      options.render = false
    end
    o.on("-o DIR", "output directory") { |dir| options.out = dir }
    o.on("--root DIR", "read inputs from DIR") { |dir| options.root = dir }
    o.on("--strict", "treat warnings as errors") { options.strict = true }
  end
  rest = parser.parse(argv)
  unless rest.empty?
    raise UsageError,
          "unexpected argument #{rest.first.inspect}\n#{parser.banner}"
  end

  options.root = File.expand_path(options.root)
  options.out = File.expand_path(options.out ||
                                 File.join(options.root, "build", "book"))
  env_store = ENV["CM2_BOOK_DOCS"].to_s
  options.store = File.expand_path(options.store ||
                                   (env_store.empty? ? nil : env_store) ||
                                   File.join(options.root, ".chipdocs", "raw"))
  options.overrides.transform_values! { |path| File.expand_path(path) }
  options
rescue OptionParser::ParseError => e
  raise UsageError, "#{e.message}\n#{parser.banner}"
rescue ArgumentError => e # File.expand_path on "~user" with no such user
  raise UsageError, e.message
end

# Each manual's URL relative to the pages, by its cross-reference
# attribute, when the site is under the inputs' build/ directory.
# Elsewhere the link would have to name the host's directories, so there
# is none.
def manual_hrefs(root, out)
  root = canonical_path(root)
  inside = within?(out, File.join(root, "build"))
  MANUAL_DOCUMENTS.to_h do |document|
    href = Pathname.new(File.join(root, document.path))
                   .relative_path_from(Pathname.new(out)).to_s
    [document.attribute, inside ? href : nil]
  end
end

# Attach each chapter file to its outline entry; a file the outline does
# not list is an error, because nothing would link to it. Hidden files,
# such as an editor's, are skipped.
def attach_chapter_files(book, dir, root, diag)
  files = Dir.exist?(dir) ? Dir.children(dir).sort : []
  files.reject { |name| name.start_with?(".") }.each do |name|
    where = "#{shown(File.join(dir, name), root)}:1"
    entry = book.entry(name.delete_suffix(".html"))
    if !name.end_with?(".html")
      diag.warning(where, "not an .html chapter; ignored")
    elsif entry
      entry.source_path = File.join(dir, name)
    else
      diag.error(where, "the outline has no chapter with id " \
                        "#{name.delete_suffix('.html')}")
    end
  end
end

# The book's inputs, read and checked on their own: the outline with its
# chapter files, the manual's references and sections, sources.txt, the
# stylesheet, the diagrams, and the research survey's text.
Inputs = Struct.new(:book, :references, :manual_sections, :crop_sources,
                    :survey, :survey_text, :css, :diagrams, :front_path,
                    keyword_init: true)

def read_inputs(root, diag)
  input = ->(name) { File.join(root, "docs", "book", name) }
  rel = ->(path) { shown(path, root) }

  outline = input.call("OUTLINE.md")
  book = read_outline(read_text(outline, root), rel.call(outline), diag)
  attach_chapter_files(book, input.call("chapters"), root, diag)
  manual_texts = MANUAL_DOCUMENTS.to_h do |document|
    path = File.join(root, document.path)
    present = document.required || File.file?(path)
    [document.attribute, present ? read_text(path, root) : ""]
  end
  survey = File.join(root, "docs", "research-survey.md")
  sources_path = input.call("sources.txt")
  sources_text = read_source(sources_path, root, diag)
  css = read_source(input.call("book.css"), root, diag)
  check_stylesheet(css, rel.call(input.call("book.css")), diag)

  references = read_manual_references(manual_texts["data-manual"],
                                      MANUAL_DOCUMENTS.first.path, diag)
  manual_sections = manual_texts.transform_values do |text|
    read_manual_sections(text)
  end
  Inputs.new(book: book, references: references,
             manual_sections: manual_sections,
             crop_sources: read_crop_sources(sources_text,
                                             rel.call(sources_path), diag),
             survey: rel.call(survey),
             survey_text: File.file?(survey) ? read_text(survey, root) : "",
             css: css,
             diagrams: read_diagrams(input.call("figures"), root, diag),
             front_path: input.call("front.html"))
end

# A --doc copy must be for a source sources.txt lists; any other would be
# silently unused.
def check_doc_overrides(overrides, crop_sources)
  overrides.each_key do |key|
    next if crop_sources.key?(key)

    raise UsageError,
          "--doc #{key}: docs/book/sources.txt lists no source #{key}"
  end
end

# Parse and analyse every written chapter and the front matter, and index
# what they define.
def analyze_book(inputs, root, diag)
  context = FigureContext.new(diagrams: inputs.diagrams,
                              crop_sources: inputs.crop_sources,
                              references: inputs.references)
  analyze = lambda do |entry|
    text = read_source(entry.source_path, root, diag)
    analyze_fragment(entry, text, shown(entry.source_path, root), context,
                     diag)
  end
  analyses = inputs.book.entries.select(&:written?).map do |entry|
    analyze.call(entry)
  end
  front = if File.file?(inputs.front_path)
            analyze.call(front_entry(inputs.front_path))
          end
  Index.new(inputs.book, analyses, front, inputs.references,
            inputs.manual_sections)
end

# Every source in sources.txt and every diagram must be one some figure
# asks for, even a figure with errors; a crop is only as trustworthy as the
# hash it is checked against, so the research record should hold each one.
def lint_sources(index, inputs, root, diag)
  wanted = index.analyses.flat_map(&:figures).flat_map(&:refs)
  inputs.crop_sources.each_value do |source|
    if !wanted.include?(source.key)
      diag.warning(source.line, "no crop uses #{source.key}; remove it")
    elsif !inputs.survey_text.include?(source.sha256)
      diag.warning(source.line, "the SHA-256 recorded for #{source.key} is " \
                                "not in #{inputs.survey}; record it there " \
                                "or check it")
    end
  end
  inputs.diagrams.each do |name, text|
    next unless text && !wanted.include?(name)

    path = File.join(root, "docs", "book", "figures", name)
    diag.warning("#{shown(path, root)}:1", "no chapter uses this figure")
  end
end

# Render the crops and the pages into a new directory, and put it in
# place of the old site. Returns the crop results.
def write_site(index, inputs, options, out, diag)
  output = OutputDir.new(out)
  crops = {}
  begin
    CropRenderer.open(store: options.store, overrides: options.overrides,
                      output: output, render: options.render,
                      diag: diag) do |renderer|
      index.figures.each_value do |figure|
        next unless index.shown_figure?(figure) && figure.spec.crop_key

        crops[figure.id] = renderer.render(figure)
      end
    end
    hrefs = manual_hrefs(options.root, out)
    Site.new(index, crops, inputs.css, inputs.diagrams, hrefs, output).write
    output.publish
  ensure
    output.discard
  end
  crops
end

# Read, check and render the book; diag collects the problems. Returns the
# output directory and the crop results, for the summary line.
def build(options, diag)
  out = check_output_dir(options.out, options.root)
  inputs = read_inputs(options.root, diag)
  check_doc_overrides(options.overrides, inputs.crop_sources)
  index = analyze_book(inputs, options.root, diag)
  lint_book(index, diag)
  lint_sources(index, inputs, options.root, diag)
  [out, write_site(index, inputs, options, out, diag)]
end

def main(argv)
  diag = Diagnostics.new
  status = 3
  summary = nil
  begin
    options = parse_options(argv)
    out, crops = build(options, diag)
    rendered = crops.values.count { |c| c.status == :rendered }
    summary = "build-book.rb: wrote #{out}/index.html " \
              "(#{diag.count(:error)} errors, " \
              "#{diag.count(:warning)} warnings, " \
              "#{rendered} of #{crops.size} document figures rendered)"
    status = diag.failed?(options.strict) ? 1 : 0
  rescue UsageError, InputError, SystemCallError => e
    summary = "build-book.rb: #{e.message}"
    status = 2
  rescue SignalException => e # an interrupt, a hangup or a termination
    summary = "build-book.rb: stopped by SIG#{Signal.signame(e.signo)}"
    status = 128 + e.signo
  ensure
    # Whatever stopped the build, the problems found so far are shown;
    # they often explain it.
    diag.print($stderr)
    $stderr.puts printable(summary) if summary
  end
  exit status
end

if $PROGRAM_NAME == __FILE__
  begin
    main(ARGV)
  rescue SystemExit
    raise
  rescue Exception => e # rubocop:disable Lint/RescueException
    $stderr.puts printable("build-book.rb: internal error: " \
                           "#{e.class}: #{e.message}")
    $stderr.puts e.backtrace.first(8).map { |l| printable("  #{l}") }
    exit 3
  end
end

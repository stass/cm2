#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Test build-book.rb on small crafted books.
#
#   test-build-book.rb
#
# Each check writes a tiny book (an outline, one or two chapters, a manual
# with a References section, a microcode companion, a research survey, and
# the real stylesheet) into a private temporary directory that stands for
# a repository (it holds .git), runs build-book.rb on it with --root, and
# checks the exit status, the diagnostics and the pages it wrote. The
# checks cover a clean build, each lint (terms, citations, links,
# structure, figures, diagrams, the stylesheet, sources.txt), the output
# directory's rule and how a new site replaces the old one, a build that
# is stopped, and document crops: from one-page PDFs built here with
# poppler, from photographs made here with ImageMagick, through fake tools
# that misbehave, and the placeholder whenever a copy, its hash or a tool
# is missing or wrong. Poppler and ImageMagick are development tools; a
# missing one fails the test. Nothing is taken from the historical
# documents. Each run is bounded (see run_bounded in
# research/test-support.rb): a run that exceeds a bound is killed, and its
# check fails. Each check prints one line.
#
# Exit status: 0 when every check passes, 1 when one fails, 2 when the test
# cannot run.

# Fail clearly under an old Ruby, such as macOS's /usr/bin/ruby 2.6. The
# file must therefore parse under that Ruby: no endless method definitions.
if (RUBY_VERSION.split(".").map(&:to_i) <=> [3, 2]).negative?
  $stderr.puts "test-build-book.rb: needs Ruby 3.2 or later " \
               "(this is #{RUBY_VERSION})"
  exit 2
end

require "digest"
require "fileutils"
require "tmpdir"
require "zlib"
require_relative "../../research/test-support"

TOOL = File.join(__dir__, "build-book.rb")
REPO_BOOK = File.expand_path("../../docs/book", __dir__)
LINT_STATUS = 1                 # build-book.rb's status for lint errors
USAGE_STATUS = 2                # for a usage error or unusable input or output

OUTLINE = <<~MD
  # Outline

  - **Title:** A Test Book

  ## Part I. The only part

  ### Chapter 1. One {#one}

  - **Question:** What is a widget?

  ### Chapter 2. Two {#two}

  - **Question:** What is a gadget?

  ## Term introduction map

  | Term | Id | Introduced in | Also matches |
  |---|---|---|---|
  | widget | widget | one | |
  | gadget | gadget | two | |
  | accessory | accessory | two | |
  | GDG | gdg | two | great double gizmo |
MD

MANUAL = <<~MD
  # Manual

  ## 1. Introduction

  Text.

  ### 1.1 The cm_link call

  Text.

  ## References

  - **KEYA** -- A first document, 1987.
  - **KEYB** -- A second document, 1990.
MD

COMPANION = <<~MD
  # Companion

  ## 2. Hardware

  ### 2.3 Branch conditions

  Text.
MD

SURVEY = <<~MD
  # Survey

  ## 3. Sources

  | ID | Document | Where |
  |---|---|---|
  | KEYS | A survey-only document | somewhere |
MD

SVG = <<~SVG
  <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50">
  <rect x="1" y="1" width="98" height="48" fill="#dbe7f7"/></svg>
SVG

CHAPTER_TWO = <<~HTML
  <p class="lede">This chapter is about a holder.</p>
  <h2 id="gadgets">Gadgets</h2>
  <p>A <dfn data-term="gadget" data-gloss="A test term.">gadget</dfn> holds a
  <a data-term="widget">widget</a> <ref>KEYB p. 2</ref>.</p>
  <p>An <dfn data-term="accessory" data-gloss="A test term.">accessory</dfn>
  and a <dfn data-term="gdg" data-gloss="A test term.">GDG</dfn> come with it
  <ref>KEYB p. 3</ref>.</p>
  <section class="in-short"><ul><li>Gadgets hold widgets.</li></ul></section>
  <section class="sources"><p>The second document.</p></section>
HTML

WIDGET = '<dfn data-term="widget" data-gloss="A test term.">widget</dfn>'

# Chapter one with body in place of its single paragraph, and figure (any
# markup) after it.
def chapter_one(body = nil, figure: "")
  body ||= "<p>A #{WIDGET} is small <ref>KEYA p. 1</ref>.</p>"
  <<~HTML
    <p class="lede">This chapter is about a small thing.</p>
    <h2 id="widgets">Widgets</h2>
    #{body}
    #{figure}
    <section class="in-short"><ul><li>Widgets are small.</li></ul></section>
    <section class="sources"><p>The first document.</p></section>
  HTML
end

# Chapter one whose paragraph defines the widget and then says text.
def chapter_saying(text)
  chapter_one("<p>A #{WIDGET} is small <ref>KEYA p. 1</ref>. #{text}</p>")
end

def crop_figure(key = "KEYA", box: "0.1 0.1 0.9 0.9", dpi: nil)
  dpi_attribute = dpi ? %( data-dpi="#{dpi}") : ""
  <<~HTML
    <p>See <a data-fig="page-one"></a>.</p>
    <figure data-fig="page-one" data-crop="#{key}" data-page="1"
     data-box="#{box}"#{dpi_attribute} data-alt="A blue rectangle.">
    <figcaption>A page <ref>#{key} p. 1</ref>.</figcaption>
    </figure>
  HTML
end

def svg_figure(name = "box.svg", alt: "A box.", id: "box")
  <<~HTML
    <p>See <a data-fig="#{id}"></a>.</p>
    <figure data-fig="#{id}" data-svg="#{name}" data-alt="#{alt}">
    <figcaption>A box.</figcaption>
    </figure>
  HTML
end

# A one-page PDF with a correct cross-reference table, so that poppler
# reads it without repairs. content draws the page; page_extra adds keys
# to the page dictionary.
def tiny_pdf(content: "0 0 1 rg 20 20 160 60 re f\n", media: "0 0 200 100",
             page_extra: "")
  objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [#{media}]#{page_extra} " \
      "/Contents 4 0 R >>",
    "<< /Length #{content.bytesize} >>\nstream\n#{content}endstream"
  ]
  pdf = +"%PDF-1.4\n"
  offsets = objects.each_with_index.map do |body, i|
    offset = pdf.bytesize
    pdf << "#{i + 1} 0 obj\n#{body}\nendobj\n"
    offset
  end
  xref = pdf.bytesize
  pdf << "xref\n0 #{objects.size + 1}\n0000000000 65535 f \n"
  offsets.each { |o| pdf << format("%010d 00000 n \n", o) }
  pdf << "trailer\n<< /Size #{objects.size + 1} /Root 1 0 R >>\n" \
         "startxref\n#{xref}\n%%EOF\n"
  pdf
end

# The width, height and first pixel's RGB bytes of an 8-bit RGB PNG. The
# first pixel of the first row is stored unchanged by every PNG filter.
def png_facts(path)
  data = File.binread(path)
  width, height, depth, color = data[16, 10].unpack("NNCC")
  return nil unless depth == 8 && color == 2

  idat = +"".b
  offset = 8
  while offset < data.bytesize
    length, type = data[offset, 8].unpack("Na4")
    idat << data[offset + 8, length] if type == "IDAT"
    offset += 12 + length
  end
  [width, height, Zlib::Inflate.inflate(idat)[1, 3].bytes]
end

# What is wrong with the crop of figure page-one in the site at out, which
# should be width by height pixels and start with a blue pixel.
def blue_crop_problems(out, width, height)
  image = File.join(out, "doc-figures", "page-one.png")
  facts = File.file?(image) && png_facts(image)
  return ["no RGB image"] unless facts

  got_width, got_height, pixel = facts
  problems = []
  unless [got_width, got_height] == [width, height]
    problems << "size #{got_width}x#{got_height}, want #{width}x#{height}"
  end
  unless pixel[2] > 200 && pixel[0] < 50
    problems << "first pixel #{pixel.inspect} is not blue"
  end
  problems
end

# Write a book under root, which holds .git as a repository does.
# chapters maps chapter ids to their text; sources is the text of
# sources.txt; survey_extra is appended to the research survey (where
# recorded hashes live).
def write_book(root, chapters:, sources: "", survey_extra: "", svgs: {},
               outline: OUTLINE, manual: MANUAL)
  book = File.join(root, "docs", "book")
  docs = File.join(root, "docs")
  FileUtils.mkdir_p([File.join(root, ".git"), File.join(book, "chapters"),
                     File.join(book, "figures")])
  File.write(File.join(book, "OUTLINE.md"), outline)
  File.write(File.join(book, "sources.txt"), sources)
  FileUtils.cp(File.join(REPO_BOOK, "book.css"), File.join(book, "book.css"))
  chapters.each do |id, text|
    File.write(File.join(book, "chapters", "#{id}.html"), text)
  end
  svgs.each { |name, text| File.write(File.join(book, "figures", name), text) }
  File.write(File.join(docs, "cm2-manual.md"), manual)
  File.write(File.join(docs, "cm2-manual-microcode.md"), COMPANION)
  File.write(File.join(docs, "research-survey.md"), "#{SURVEY}#{survey_extra}")
end

# Every file and link under dir, with its content digest (a link's target
# for a link), except out and what lies below it.
def snapshot(dir, out)
  Dir.glob("**/*", File::FNM_DOTMATCH, base: dir).sort.filter_map do |rel|
    path = File.join(dir, rel)
    next if path == out || path.start_with?(out + "/")
    next [rel, "-> #{File.readlink(path)}"] if File.symlink?(path)
    next if File.directory?(path)

    [rel, Digest::SHA256.file(path).hexdigest]
  end
end

# Build a book in a fresh directory and hand the run, the root, the output
# directory and whether everything outside the output directory is
# unchanged to the block. args are passed to build-book.rb after --root
# and -o; out names the output directory relative to the temporary
# directory that holds the book (in repo/). prepare is called with the
# temporary directory and the root before the build.
def with_build(chapters:, args: [], sources: "", survey_extra: "", svgs: {},
               outline: OUTLINE, manual: MANUAL, out: "repo/build/book",
               prepare: nil)
  Dir.mktmpdir("test-build-book") do |dir|
    dir = File.realpath(dir)
    root = File.join(dir, "repo")
    write_book(root, chapters: chapters, sources: sources,
                     survey_extra: survey_extra, svgs: svgs, outline: outline,
                     manual: manual)
    out = File.join(dir, out)
    prepare&.call(dir, root)
    before = snapshot(dir, out)
    run = run_bounded(TOOL, ["--root", root, "-o", out, *args])
    after = snapshot(dir, out)
    yield run, root, out, before == after
  end
end

# with_build for the most common book: chapter one as text, chapter two as
# CHAPTER_TWO.
def with_chapter_one(text, **options, &block)
  with_build(chapters: { "one" => text, "two" => CHAPTER_TWO }, **options,
             &block)
end

LOCATED_RE = /\A[^\s:][^:]*:\d+: (?:error|warning|note): /

# What is wrong with how a build ended, as a list (empty when as expected).
# status is the expected exit status; each pattern in errors must match
# some line of standard error, and no pattern in absent may; only_out is
# false when the build changed a file outside its output directory. Every
# diagnostic must name its place, FILE:LINE.
def build_problems(run, status:, errors: [], absent: [], only_out: true)
  return [run.ending] if run.stop_reason

  list = []
  stderr = run.stderr[0, 400].inspect
  if run.status != status
    list << "status #{run.status}, want #{status}; stderr #{stderr}"
  end
  errors.each do |pattern|
    next if run.stderr.match?(pattern)

    list << "no stderr line matches #{pattern.inspect}; stderr #{stderr}"
  end
  absent.each do |pattern|
    list << "stderr matches #{pattern.inspect}" if run.stderr.match?(pattern)
  end
  run.stderr.each_line do |line|
    next if line.start_with?("build-book.rb: ") || line.match?(LOCATED_RE)

    list << "a diagnostic without FILE:LINE: #{line.strip[0, 120].inspect}"
  end
  list << "internal error" if run.stderr.include?("internal error")
  list << "a file outside the output directory changed" unless only_out
  if run.stderr.match?(/[^\x20-\x7e\n]/n)
    list << "non-printable byte in stderr"
  end
  unless run.stdout.empty?
    list << "unexpected stdout #{run.stdout[0, 200].inspect}"
  end
  list
end

def page(out, name)
  path = File.join(out, name)
  File.file?(path) ? File.read(path) : ""
end

# What is wrong with chapter one when its crop should be a placeholder.
def placeholder_problems(out)
  page(out, "one.html").include?("crop-missing") ? [] : ["no placeholder"]
end

def find_tool(name)
  ENV.fetch("PATH", "").split(File::PATH_SEPARATOR)
     .map { |d| File.join(d, name) }
     .find { |p| File.file?(p) && File.executable?(p) }
end

# Run block with PATH set to path, as the builds it starts will see it.
def with_path(path)
  saved = ENV["PATH"]
  ENV["PATH"] = path
  yield
ensure
  ENV["PATH"] = saved
end

# Write fake tools, POSIX shell scripts, into dir: scripts maps each name
# to its body.
def fake_tools(dir, scripts)
  FileUtils.mkdir_p(dir)
  scripts.each do |name, body|
    path = File.join(dir, name)
    File.write(path, "#!/bin/sh\n#{body}\n")
    File.chmod(0o755, path)
  end
end

# Start build-book.rb on args in the background, its output discarded
# unless err names a file for standard error. Returns its process id.
def spawn_build(args, err: File::NULL)
  Process.spawn(RbConfig.ruby, TOOL, *args, out: File::NULL, err: err)
end

# True when process pid still runs.
def process_alive?(pid)
  Process.kill(0, pid)
  true
rescue Errno::ESRCH
  false
end

# What lies beside the output directory, other than it.
def beside(out)
  parent = File.dirname(out)
  File.directory?(parent) ? Dir.children(parent) - [File.basename(out)] : []
end

checks = Checks.new
report = lambda do |what, problems|
  checks.check(what, problems.empty?, problems.join("; "))
end
book = { "one" => chapter_one, "two" => CHAPTER_TWO }
clean = [/0 errors, 0 warnings/]

# ---------------------------------------------------------------------------
# A clean book
# ---------------------------------------------------------------------------

with_chapter_one(chapter_one(nil, figure: svg_figure),
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  %w[index.html one.html two.html glossary.html references.html figures.html
     print.html book.css figures/box.svg .book-site].each do |name|
    problems << "no #{name}" unless File.file?(File.join(out, name))
  end
  if problems.empty?
    two = page(out, "two.html")
    problems << "term link missing" unless two.include?("one.html#term_widget")
    problems << "references lack KEYA" unless
      page(out, "references.html").include?("KEYA")
    problems << "glossary lacks widget" unless
      page(out, "glossary.html").include?("gloss_widget")
    problems << "figure not numbered" unless
      page(out, "one.html").include?("Figure 1.1")
    problems << "non-ASCII page" unless
      (two + page(out, "index.html")).ascii_only?
    extras = page(out, "print.html")[%r{<p class="toc-extra">.*?</p>}m].to_s
    problems << "print.html's contents link to the glossary page" unless
      extras.include?('href="#book_glossary"') &&
      !extras.include?('href="glossary.html"')
    Dir.glob(File.join(out, "*.html")).each do |path|
      off_site = %r{\s(?:src|href)="(?:[a-z][a-z0-9+.-]*:|//)}i
      problems << "#{File.basename(path)} loads or links off the site" if
        File.read(path).match?(off_site)
    end
  end
  report.call("a clean book builds", problems)
end

# A data-alt wrapped across lines reaches the page as one line of text.
wrapped_alt = svg_figure(alt: "A box\n drawn in   blue.")
with_chapter_one(chapter_one(nil, figure: wrapped_alt),
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  if problems.empty? &&
     !page(out, "one.html").include?('alt="A box drawn in blue."')
    problems << "alt text not squeezed"
  end
  report.call("a wrapped data-alt is squeezed", problems)
end

# ---------------------------------------------------------------------------
# Terms: uses, definitions and mentions
# ---------------------------------------------------------------------------

# A later chapter's term named plainly is a warning; --strict fails on it.
early = chapter_saying("It is not a gadget.")
with_chapter_one(early) do |run, *_rest, only_out|
  report.call("an early mention warns",
              build_problems(run, status: 0,
                                  errors: [/warning: "gadget" appears before/],
                                  only_out: only_out))
end
with_chapter_one(early, args: ["--strict"]) do |run, *_rest, only_out|
  report.call("--strict fails on a warning",
              build_problems(run, status: LINT_STATUS, only_out: only_out))
end

# The mention lint reads all text a reader sees, in the forms a term takes
# in a sentence, before its definition in this chapter or in a later one.
# Each case: where the mention is, chapter one's text, and the term the
# warning names.
gloss_mention = '<p>A <dfn data-term="widget" ' \
                'data-gloss="Goes in a gadget.">widget</dfn> is small ' \
                "<ref>KEYA p. 1</ref>.</p>"
{
  "in a figure's data-alt" =>
    [chapter_one(nil, figure: svg_figure(alt: "A gadget.")), /"gadget"/],
  "in a data-gloss" =>
    [chapter_one(gloss_mention), /"gadget"/],
  "in a title attribute" =>
    [chapter_saying('<span title="Not a gadget.">It</span> is.'), /"gadget"/],
  "as an -ies plural" =>
    [chapter_saying("Accessories help."), /"accessory"/],
  "inside a hyphenated word" =>
    [chapter_saying("It is gadget-shaped."), /"gadget"/],
  "as a capitalised spelled-out form" =>
    [chapter_saying("Great double gizmos exist."), /"GDG"/],
  "split by inline markup" =>
    [chapter_saying("A great <em>double</em> gizmo."), /"GDG"/],
  "split by a no-break space" =>
    [chapter_saying("Great&nbsp;double gizmos exist."), /"GDG"/],
  "earlier in its own chapter" =>
    [chapter_one("<p>Widgets come first.</p>" \
                 "<p>A #{WIDGET} is small <ref>KEYA p. 1</ref>.</p>"),
     /"widget" appears before it is explained \(later in this chapter\)/]
}.each do |what, (text, term)|
  with_chapter_one(text, svgs: { "box.svg" => SVG }) do |run, *_rest, only_out|
    report.call("a mention #{what} warns",
                build_problems(run, status: 0,
                                    errors: [/warning: #{term.source}/],
                                    only_out: only_out))
  end
end

# What is not a mention: a cross-reference's text (the reader's link), a
# <dfn> showing its term's plural, an "es" ending after a letter other
# than s, x, z, ch or sh ("gadgetes" is not "gadget"), a passage marked
# data-plain or data-forward, and headings, code and preformatted text.
# Each case: what the text is, and the two chapters.
labelled_xref = svg_figure.sub('<a data-fig="box"></a>',
                               '<a data-fig="box">the gadget box</a>')
{
  "a cross-reference's text" =>
    [chapter_one(nil, figure: labelled_xref), CHAPTER_TWO],
  "a <dfn> showing its term's plural" =>
    [chapter_one, CHAPTER_TWO.sub(">accessory</dfn>", ">accessories</dfn>")],
  "an \"es\" ending after another letter" =>
    [chapter_saying("Gadgetes are not a word."), CHAPTER_TWO],
  "a passage marked data-plain" =>
    [chapter_saying("<span data-plain>The gadget of the day.</span>"),
     CHAPTER_TWO],
  "a passage marked data-forward" =>
    [chapter_saying("<span data-forward>A gadget comes later.</span>"),
     CHAPTER_TWO],
  "a heading" =>
    [chapter_one(nil, figure: '<h2 id="ahead">Gadgets ahead</h2>'),
     CHAPTER_TWO],
  "code" =>
    [chapter_saying("<code>gadget</code>"), CHAPTER_TWO],
  "preformatted text" =>
    [chapter_one(nil, figure: "<pre>gadget</pre>"), CHAPTER_TWO]
}.each do |what, (one, two)|
  svgs = one.include?("box.svg") ? { "box.svg" => SVG } : {}
  with_build(chapters: { "one" => one, "two" => two },
             svgs: svgs) do |run, *_rest, only_out|
    report.call("#{what} is not an early mention",
                build_problems(run, status: 0, errors: clean,
                                    only_out: only_out))
  end
end

# A link to a later chapter's term without data-forward is an error; with
# data-forward it is accepted.
linked = chapter_saying('It goes in a <a data-term="gadget">gadget</a>.')
with_chapter_one(linked) do |run, _root, out, only_out|
  too_early = /error: gadget is used before Chapter 2/
  problems = build_problems(run, status: LINT_STATUS, errors: [too_early],
                                 only_out: only_out)
  problems << "site not written despite errors" unless
    File.file?(File.join(out, "one.html"))
  report.call("a use before the defining chapter is an error", problems)
end
forward_link = linked.sub('data-term="gadget"',
                          'data-term="gadget" data-forward')
with_chapter_one(forward_link) do |run, *_rest, only_out|
  report.call("data-forward allows a use ahead",
              build_problems(run, status: 0, errors: clean,
                                  only_out: only_out))
end

# A <dfn> that names no term of the map gets no glossary entry.
bad_terms = chapter_one("<p>A #{WIDGET} <ref>KEYA p. 1</ref>, a " \
                        '<dfn data-term="nothing" data-gloss="N.">nothing' \
                        '</dfn> and a <dfn data-gloss="N.">bare</dfn>.</p>')
with_chapter_one(bad_terms) do |run, _root, out, only_out|
  problems = build_problems(run, status: LINT_STATUS,
                                 errors: [/"nothing" is not there/],
                                 only_out: only_out)
  glossary = page(out, "glossary.html")
  problems << "glossary links to a missing anchor" if
    glossary.include?("term_nothing") || glossary.include?('term_"')
  report.call("a <dfn> without a term of the map is left out of the " \
              "glossary", problems)
end

# A <dfn> whose text matches none of the map's spellings is a warning.
gizmo = chapter_one('<p>A <dfn data-term="widget" data-gloss="G.">gizmo' \
                    "</dfn> <ref>KEYA p. 1</ref>.</p>")
with_chapter_one(gizmo) do |run, *_rest, only_out|
  differs = /warning: <dfn> text "gizmo" differs from the term map's "widget"/
  report.call("a <dfn> that matches no spelling of its term warns",
              build_problems(run, status: 0, errors: [differs],
                                  only_out: only_out))
end

# A problem is reported at the line it is on, not where its paragraph
# starts. The chapter's paragraph starts on line 3.
wrapped = chapter_one("<p>A #{WIDGET} is small <ref>KEYA p. 1</ref>.\n" \
                      "One line.\nTwo lines.\nIt is not a gadget.\n" \
                      "Fish &bogus; chips.</p>")
with_chapter_one(wrapped) do |run, *_rest, only_out|
  at_own_lines = [/one\.html:6: warning: "gadget" appears/,
                  /one\.html:7: error: "&bogus;/]
  report.call("problems are reported at their own lines",
              build_problems(run, status: LINT_STATUS, errors: at_own_lines,
                                  only_out: only_out))
end

# A citation's text stays in its note: the index of figures and the
# chapter's contents show captions and headings without it.
cited_figure = svg_figure.sub("<figcaption>A box.</figcaption>",
                              "<figcaption>A box <ref>KEYA p. 7</ref> " \
                              "drawn.</figcaption>")
cited_heading = chapter_one(nil, figure: '<h2 id="more">More ' \
                                         "<ref>KEYA p. 8</ref></h2>" \
                                         '<h2 id="spaced">Plain ( spaced )' \
                                         "</h2>#{cited_figure}")
with_chapter_one(cited_heading,
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  figures = page(out, "figures.html")
  problems << "the figure index shows the citation" if
    figures.include?("KEYA p.")
  problems << "the figure index lost the caption" unless
    figures.include?("A box drawn.")
  toc = page(out, "one.html")[%r{<nav class="mini-toc".*?</nav>}m].to_s
  problems << "the chapter's contents show the citation" if toc.include?("KEYA")
  problems << "a heading's own spacing changed" unless
    toc.include?("Plain ( spaced )")
  report.call("captions and headings are listed without their citations",
              problems)
end

# ---------------------------------------------------------------------------
# Lint errors in chapters
# ---------------------------------------------------------------------------

# Each case: what is wrong, chapter one showing it, and the error it gives.
no_sources_last = chapter_one
                  .sub(%r{(<section class="sources">.*?</section>)}m, "")
                  .sub('<section class="in-short">',
                       '<section class="sources"><p>X.</p></section>' \
                       '<section class="in-short">')
cited = ->(paragraph) { chapter_one("<p>#{paragraph}</p>") }
two_definitions = "#{WIDGET} #{WIDGET.sub('A test term.', 'B.')} " \
                  "<ref>KEYA p. 1</ref>."
[
  # Terms and citations.
  ["an unknown source key",
   cited.call("A #{WIDGET} <ref>KEYZ p. 1</ref>."),
   /unknown source key "KEYZ"/],
  ["a source only the survey lists",
   cited.call("A #{WIDGET} <ref>KEYS p. 1</ref>."),
   /unknown source key "KEYS"/],
  ["an empty citation",
   chapter_saying("<ref> </ref>"),
   /empty <ref>/],
  ["a citation that starts with no key",
   chapter_saying("<ref>p. 4</ref>"),
   /"p\." does not start with a source key/],
  ["a link to an undefined term",
   chapter_saying('<a data-term="nothing">x</a>'),
   /link to undefined term "nothing"/],
  ["a term defined twice",
   cited.call(two_definitions),
   /widget is defined twice/],
  ["a missing term definition",
   cited.call("Nothing here <ref>KEYA p. 1</ref>."),
   /is written but does not define widget/],
  ["a term defined in another chapter than the map says",
   chapter_saying('<dfn data-term="gadget" data-gloss="G.">gadget</dfn>'),
   /introduces it in Chapter 2/],
  ["a <dfn> without a gloss",
   cited.call('A <dfn data-term="widget">widget</dfn> <ref>KEYA p. 1</ref>.'),
   /needs a data-gloss/],
  ["a term link before the term's definition in its own chapter",
   chapter_one('<p>A <a data-term="widget">widget</a> first.</p>' \
               "<p>A #{WIDGET} <ref>KEYA p. 1</ref>.</p>"),
   /widget is used before its definition/],

  # Links and cross-references.
  ["a link to a missing anchor",
   chapter_saying('<a href="two.html#nowhere">there</a>'),
   /no anchor "nowhere"/],
  ["a link to another page's anchor without its page",
   chapter_saying('<a href="#gadgets">there</a>'),
   /no anchor "gadgets" on this page/],
  ["a link to a missing page",
   chapter_saying('<a href="three.html">there</a>'),
   /no page three\.html/],
  ["a link to an id the build replaces",
   chapter_one('<p>A <dfn id="wdef" data-term="widget" data-gloss="G.">' \
               "widget</dfn> <ref>KEYA p. 1</ref>.</p>" \
               '<p>See <a href="#wdef">it</a>.</p>'),
   /no anchor "wdef"/],
  ["a reference to a missing figure",
   chapter_saying('<a data-fig="nofig"></a>'),
   /no figure "nofig"/],
  ["a reference to a missing chapter",
   chapter_saying('<a data-chapter="nine"></a>'),
   /no chapter "nine"/],
  ["a reference to a missing anchor in a chapter",
   chapter_saying('<a data-chapter="two#nowhere"></a>'),
   /no anchor "nowhere" in Chapter 2/],
  ["a reference to a missing manual section",
   chapter_saying('<a data-manual="9.9"></a>'),
   /the manual has no section "9\.9"/],
  ["\"section\" before a link that names its section",
   chapter_saying('See section <a data-manual="1.1"></a>.'),
   /already names the section/],
  ["&sect; before a link that names its section",
   chapter_saying('See &sect;<a data-microcode="2.3"></a>.'),
   /already names the section/],

  # Structure and markup.
  ["a chapter without its opening line",
   chapter_one.sub('<p class="lede">', "<p>"),
   /one\.html:1: error: the chapter must open with <p class="lede">/],
  ["a chapter without its summary",
   chapter_one.sub(%r{<section class="in-short">.*?</section>}m, ""),
   /one\.html:\d+: error: no <section class="in-short">/],
  ["a chapter whose summary follows its sources",
   no_sources_last,
   /must come before "Where this comes from"/],
  ["content after \"Where this comes from\"",
   "#{chapter_one}<p>After.</p>\n",
   /one\.html:7: error: "Where this comes from" must end the chapter/],
  ["a repeated closing section",
   chapter_one.sub('<section class="sources">',
                   '<section class="in-short"><p>Again.</p></section>' \
                   '<section class="sources">'),
   /more than one in-short section/],
  ["a closing section inside another element",
   chapter_saying('</p><div><section class="sources"><p>X.</p></section>' \
                  "</div><p>"),
   /<section class="sources"> must be at the top of the chapter/],
  ["a heading without an id",
   chapter_saying("</p><h2>Untitled</h2><p>"),
   /every <h2> needs an id/],
  ["text outside any element",
   chapter_one.sub('<h2 id="widgets">', 'Loose text. <h2 id="widgets">'),
   /text outside any element/],
  ["text directly in a list",
   chapter_saying("</p><ul>loose<li>x</li></ul><p>"),
   /text directly inside <ul>/],
  ["an unclosed element",
   chapter_saying("<em>open"),
   %r{</p> does not match \(expected </em>\)}],
  ["a non-ASCII byte",
   chapter_saying("caf\u00e9"),
   /non-ASCII/],
  ["an attribute the book does not use",
   chapter_saying('<span style="color: red">x</span>'),
   /style= is not an attribute the book uses/],
  ["a block inside a paragraph",
   chapter_saying("<div>block</div>"),
   /<p> cannot hold <div>/],
  ["a list item outside a list",
   chapter_one("<p>A #{WIDGET} <ref>KEYA p. 1</ref>.</p>" \
               "<div><li>x</li></div>"),
   %r{<li> belongs in <ul> or <ol>}],
  ["a citation inside a link",
   chapter_saying('<a href="two.html">see <ref>KEYB p. 2</ref></a>'),
   /<a> cannot hold <ref>/],
  ["a citation inside emphasis inside a link",
   chapter_saying('<a href="two.html">see <em><ref>KEYB p. 2</ref></em></a>'),
   /<a> cannot hold <ref>/],
  ["a link inside a link",
   chapter_saying('<a href="two.html">see <a data-term="widget">w</a></a>'),
   /<a> cannot hold <a>/],

  # Figures.
  ["a missing figure file",
   chapter_one(nil, figure: svg_figure("absent.svg")),
   /no figure file/],
  ["a figure with two captions",
   chapter_one(nil, figure: svg_figure.sub(
     "</figcaption>", "</figcaption><figcaption>Again.</figcaption>"
   )),
   /needs one <figcaption>/],
  ["a caption that is only a citation",
   chapter_one(nil, figure: svg_figure.sub(
     "A box.</figcaption>", "<ref>KEYA p. 2</ref></figcaption>"
   )),
   /needs a caption with words besides its citation/],
  ["a crop box that is not four fractions",
   chapter_one(nil, figure: crop_figure(box: "0.5 0.5 0.4 0.9")),
   /data-box must be LEFT TOP RIGHT BOTTOM/],
  ["a crop from a source sources.txt does not list",
   chapter_one(nil, figure: crop_figure),
   /no source KEYA \(a PDF\) or KEYA:1/]
].each do |what, text, pattern|
  with_chapter_one(text) do |run, *_rest, only_out|
    report.call("#{what} is an error",
                build_problems(run, status: LINT_STATUS, errors: [pattern],
                                    only_out: only_out))
  end
end

# A link to a section of a chapter not yet written cannot be checked, so
# it is an error; a link to the chapter itself is fine.
three_outline = OUTLINE.sub("## Term introduction map",
                            "### Chapter 3. Three {#three}\n\n" \
                            "- **Question:** Q?\n\n## Term introduction map")
with_chapter_one(chapter_saying('See <a data-chapter="three#later"></a>.'),
                 outline: three_outline) do |run, *_rest, only_out|
  report.call("a reference into an unwritten chapter is an error",
              build_problems(run, status: LINT_STATUS,
                                  errors: [/Chapter 3 is not written yet/],
                                  only_out: only_out))
end

# The contents page says how many chapters are written, and speaks of the
# others only when there are some.
{
  OUTLINE => "All 2 chapters and appendices are written.",
  three_outline => "2 of 3 chapters and appendices are written; the " \
                   "others are listed with the question they will answer."
}.each do |outline, want|
  with_build(chapters: book, outline: outline) do |run, _root, out, only_out|
    problems = build_problems(run, status: 0, errors: clean,
                                   only_out: only_out)
    status = page(out, "index.html")[%r{<p class="toc-status">(.*?)</p>}m, 1]
    problems << "status line #{status.inspect}" unless status == want
    report.call("the contents page says #{want.inspect}", problems)
  end
end

# A chapter file the outline does not list is an error.
with_build(chapters: book.merge("three" => CHAPTER_TWO)) do |run, *_rest,
                                                            only_out|
  unlisted = /three\.html:1: error: .*no chapter with id three/
  report.call("an unlisted chapter file is an error",
              build_problems(run, status: LINT_STATUS, errors: [unlisted],
                                  only_out: only_out))
end

# The front matter explains no terms and has no notes.
with_build(chapters: book, prepare: lambda do |_dir, root|
  File.write(File.join(root, "docs", "book", "front.html"),
             "<p>About widgets <ref>KEYA p. 1</ref>.</p>\n")
end) do |run, _root, out, only_out|
  no_notes = /front\.html:1: error: the front matter has no notes/
  problems = build_problems(run, status: LINT_STATUS, errors: [no_notes],
                                 only_out: only_out)
  problems << "the front matter is not on the contents page" unless
    page(out, "index.html").include?("About widgets")
  report.call("a citation in the front matter is an error", problems)
end

# ---------------------------------------------------------------------------
# Markup that must not reach a page, and ids that must
# ---------------------------------------------------------------------------

# Each case: the markup, the error it gives, and text the page must not
# hold.
{
  "a single-quoted attribute" =>
    ["<p class='x'>Quoted.</p>", /malformed tag/, "class='x'"],
  "a script element" =>
    ["<script>alert(1)</script>", /<script> is not an element/, "<script"],
  "a self-closing element" =>
    ["<p>An <em/> here.</p>", /malformed tag/, "<em/>"],
  "an unknown entity" =>
    ["<p>Fish &bogus; chips.</p>", /"&bogus;.*not a character reference/,
     "&bogus;"],
  "an outside link" =>
    ['<p><a href="http://example.com/">out</a></p>', /href must link/,
     "example.com/\""]
}.each do |what, (markup, pattern, absent)|
  with_chapter_one(chapter_one(nil, figure: markup)) do |run, _root, out,
                                                         only_out|
    problems = build_problems(run, status: LINT_STATUS, errors: [pattern],
                                   only_out: only_out)
    problems << "page holds #{absent.inspect}" if
      page(out, "one.html").include?(absent)
    report.call("#{what} is reported and not emitted", problems)
  end
end

# A numeric reference must stand for a character a page may hold: not a
# control character other than tab and newline (the build marks places in
# text with control characters), not a noncharacter, and not a surrogate
# or a number beyond Unicode.
bad_references = %w[&#0; &#1; &#x1F; &#13; &#127; &#150; &#xFDD0; &#xFFFE;
                    &#x10FFFF; &#55296; &#x110000;]
with_chapter_one(chapter_saying(bad_references.join(" "))) do |run, _root, out,
                                                               only_out|
  errors = bad_references.map do |reference|
    /"#{Regexp.escape(reference)}" is not a character a page may hold/
  end
  problems = build_problems(run, status: LINT_STATUS, errors: errors,
                                 only_out: only_out)
  problems << "a control character reached the page" if
    page(out, "one.html").match?(/&#(?:0|1|31|13|127|150);/)
  report.call("a reference to a control character or a noncharacter is " \
              "an error", problems)
end
with_chapter_one(chapter_saying("Tab&#9;and&#10;newline.")) do |run, *_rest,
                                                                only_out|
  report.call("a reference to a tab or a newline is accepted",
              build_problems(run, status: 0, errors: clean,
                                  only_out: only_out))
end

# Inside a citation only text is allowed; no tag in it reaches the notes.
{
  "a script" => "<script>alert(1)</script>",
  "a remote image" => '<img src="http://example.com/a.png">',
  "a remote link" => '<a href="http://example.com/">x</a>'
}.each do |what, markup|
  text = chapter_one("<p>A #{WIDGET} is small " \
                     "<ref>KEYA p. 1 #{markup}</ref>.</p>")
  with_chapter_one(text) do |run, _root, out, only_out|
    problems = build_problems(run, status: LINT_STATUS,
                                   errors: [/a <ref> holds only text/],
                                   only_out: only_out)
    one = page(out, "one.html")
    problems << "the tag reached the page" if
      one.match?(/<script|<img|example\.com/)
    problems << "the note is missing" unless one.include?("KEYA</a> p. 1")
    report.call("#{what} inside <ref> never reaches the page", problems)
  end
end

# A comma may separate the key from the location, as the manual writes
# "[rev-4-uwdefs, CM-OP-SF]"; the note keeps it.
comma = chapter_one("<p>A #{WIDGET} is small <ref>KEYA, BR CNTL</ref>.</p>")
with_chapter_one(comma) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  problems << "the note is not 'KEYA, BR CNTL'" unless
    page(out, "one.html").include?("KEYA</a>, BR CNTL")
  report.call("a comma after the source key is accepted", problems)
end

# A chapter that is not well nested is replaced by a notice.
with_chapter_one(chapter_saying("</em>")) do |run, _root, out, only_out|
  problems = build_problems(run, status: LINT_STATUS,
                                 errors: [%r{</em> does not match}],
                                 only_out: only_out)
  problems << "no notice" unless page(out, "one.html").include?("markup errors")
  report.call("a stray end tag is an error, not a crash", problems)
end

# Every id a link may reach is on the page: a figure's caption keeps its
# own, and a link into a section of another chapter leads there, on its
# page and in print.html.
captioned = svg_figure.sub("<figcaption>", '<figcaption id="cap">') +
            '<p>See <a href="#cap">the caption</a>.</p>'
with_chapter_one(chapter_one(nil, figure: captioned),
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  problems << "the caption lost its id" unless
    page(out, "one.html").include?('<figcaption id="cap">')
  report.call("a figure caption's id is on the page", problems)
end
into_two = chapter_saying('See <a data-chapter="two#gadgets"></a>.')
with_chapter_one(into_two) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  problems << "no link into chapter two's section" unless
    page(out, "one.html").include?('href="two.html#gadgets"')
  problems << "print.html's link leaves the page" unless
    page(out, "print.html").include?('href="#gadgets"')
  report.call("a chapter reference with an anchor leads to that section",
              problems)
end

# ---------------------------------------------------------------------------
# The outline and the manual
# ---------------------------------------------------------------------------

# Each case: what is wrong, the outline showing it, the exit status and
# the diagnostic it gives.
term_map = "## Term introduction map"
appendix = "## Appendices\n\n### Appendix B. Extra {#extra}\n\n" \
           "- **Question:** Q?"
appendix_first = "#{appendix.sub('Appendix B', 'Appendix A')}\n\n" \
                 "## Part I. The only part"
[
  ["a missing title",
   OUTLINE.sub(/^- \*\*Title:\*\*.*\n/, ""),
   LINT_STATUS, /no \*\*Title:\*\* line/],
  ["a chapter id that names a site page",
   OUTLINE.sub("{#two}", "{#print}").gsub("| two |", "| print |"),
   LINT_STATUS, /print is reserved/],
  ["chapters out of order",
   OUTLINE.sub("Chapter 2. Two", "Chapter 3. Two"),
   LINT_STATUS, /should be Chapter 2/],
  ["an appendix out of order",
   OUTLINE.sub(term_map, "#{appendix}\n\n#{term_map}"),
   LINT_STATUS, /Appendix B should be Appendix A/],
  ["appendices before a chapter",
   OUTLINE.sub("## Part I. The only part", appendix_first),
   LINT_STATUS, /appendices must follow every chapter/],
  ["a term map without its header",
   OUTLINE.sub("| Term | Id | Introduced in | Also matches |\n", ""),
   LINT_STATUS, /the term map must be a table headed/],
  ["a term introduced in no chapter",
   OUTLINE.sub("| widget | widget | one |", "| widget | widget | nine |"),
   LINT_STATUS, /no chapter "nine" in the outline/],
  ["a chapter without its question",
   OUTLINE.sub("- **Question:** What is a gadget?\n", ""),
   0, /warning: Chapter 2 has no \*\*Question:\*\* line/],
  ["a chapter heading outside a part",
   OUTLINE.sub(term_map, "## Notes\n\n### Chapter 3. Three {#three}\n\n" \
                         "#{term_map}"),
   LINT_STATUS, /OUTLINE\.md:\d+: error: .*outside a part/]
].each do |what, outline, status, pattern|
  chapters = if what.include?("site page")
               { "one" => chapter_one, "print" => CHAPTER_TWO }
             else
               book
             end
  with_build(chapters: chapters, outline: outline) do |run, *_rest, only_out|
    report.call("#{what} is reported",
                build_problems(run, status: status, errors: [pattern],
                                    only_out: only_out))
  end
end

# A question continues on lines indented by two spaces, up to a list item;
# a "### " heading in a section of prose is not a chapter.
long_question = OUTLINE.sub("- **Question:** What is a widget?",
                            "- **Question:** What is\n  a widget?\n" \
                            "  - **Needs:** nothing")
                       .sub("## Part I.",
                            "## How\n\n### Why this order\n\nText.\n\n" \
                            "## Part I.")
with_build(chapters: book, outline: long_question) do |run, _root, out,
                                                       only_out|
  problems = build_problems(run, status: 0, errors: clean,
                                 only_out: only_out)
  contents = page(out, "index.html")
  problems << "the question is not whole" unless
    contents.include?('<span class="toc-question">What is a widget?</span>')
  problems << "a list item continued the question" if
    contents.include?("Needs")
  report.call("a question continues on its indented lines", problems)
end

# A repeated reference key is reported at the repeat.
repeated = "#{MANUAL}- **KEYA** -- The first document again.\n"
with_build(chapters: book, manual: repeated) do |run, *_rest, only_out|
  line = MANUAL.lines.size + 1
  twice = /cm2-manual\.md:#{line}: warning: reference key KEYA/
  report.call("a repeated reference key is reported at its line",
              build_problems(run, status: 0, errors: [twice],
                                  only_out: only_out))
end

# An outline that is missing or not text is refused with one diagnostic.
{
  "a missing outline" => nil, "a binary outline" => "\xff\xfe\x00junk".b
}.each do |what, bytes|
  with_build(chapters: book) do |_run, root, _out, _only|
    outline = File.join(root, "docs", "book", "OUTLINE.md")
    bytes ? File.binwrite(outline, bytes) : File.delete(outline)
    bad = run_bounded(TOOL, ["--root", root])
    problems = build_problems(bad, status: USAGE_STATUS,
                                   errors: [/\Abuild-book\.rb: .*OUTLINE\.md/])
    problems << "more than one line on stderr" unless
      bad.stderr.count("\n") == 1
    report.call("#{what} is refused", problems)
  end
end

# ---------------------------------------------------------------------------
# Figures
# ---------------------------------------------------------------------------

# A figure's attributes are checked; a figure with a problem is shown as a
# broken figure, and nothing is read or written outside the book. Each
# case: a figure's attributes, and the error they give.
caption_a = "<figcaption>A.</figcaption>"
[
  ['data-fig="../../../escape" data-svg="box.svg" data-alt="A."',
   /data-fig must be/],
  ['data-fig="up" data-svg="../../../OUTLINE.md" data-alt="A."',
   /data-svg must name a file/],
  ['data-fig="up" data-crop="KEYA" data-page="1" ' \
   'data-box="0.1 0.1 0.9 0.9" data-dpi="9999" data-alt="A."',
   /data-dpi must be/]
].each_with_index do |(attributes, pattern), i|
  markup = "<figure #{attributes}>#{caption_a}</figure>"
  with_chapter_one(chapter_one(nil, figure: markup),
                   svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
    problems = build_problems(run, status: LINT_STATUS, errors: [pattern],
                                   only_out: only_out)
    problems << "no broken-figure box" unless
      page(out, "one.html").include?("figure broken")
    problems << "the outline was copied" if
      File.exist?(File.join(out, "OUTLINE.md"))
    report.call("a figure's attributes are checked (#{i + 1})", problems)
  end
end

# A figure with an error does not also make its diagram or its source look
# unused.
crop_sha = "0" * 64
two_broken = svg_figure(alt: "") + crop_figure(box: "2 2 3 3")
with_chapter_one(chapter_one(nil, figure: two_broken),
                 svgs: { "box.svg" => SVG },
                 sources: "KEYA #{crop_sha} a/tiny.pdf\n",
                 survey_extra: crop_sha,
                 args: ["--no-render"]) do |run, *_rest, only_out|
  report.call("a broken figure's diagram and source are not reported unused",
              build_problems(run, status: LINT_STATUS,
                                  errors: [/needs a data-alt/,
                                           /data-box must be/],
                                  absent: [/no chapter uses this figure/,
                                           /no crop uses/],
                                  only_out: only_out))
end

# A broken figure's caption gets no number, even after a figure that left
# its own number unused.
uncaptioned = '<figure data-fig="a" data-svg="box.svg" data-alt="A."></figure>'
broken = '<figure data-fig="b" data-svg="../x.svg" data-alt="B.">' \
         "<figcaption>Broken one.</figcaption></figure>"
with_chapter_one(chapter_one(nil, figure: uncaptioned + broken),
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: LINT_STATUS,
                                 errors: [/needs one <figcaption>/],
                                 only_out: only_out)
  problems << "the broken caption is numbered" if
    page(out, "one.html").match?(%r{Figure 1\.\d\.</span>\s*Broken})
  report.call("a broken figure's caption is not numbered", problems)
end

# Two figures with one id: an error, and the second is shown as broken.
twice = svg_figure +
        svg_figure.sub('<p>See <a data-fig="box"></a>.</p>', "")
with_chapter_one(chapter_one(nil, figure: twice),
                 svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  problems = build_problems(run, status: LINT_STATUS,
                                 errors: [/figure id box is already used/],
                                 only_out: only_out)
  one = page(out, "one.html")
  problems << "first figure missing" unless one.include?('id="fig_box"')
  problems << "no broken-figure box" unless one.include?("figure broken")
  report.call("a repeated figure id is an error", problems)
end

# An author's id is unique in the book, and cannot take a generated one.
again = chapter_one(nil, figure: '<p id="widgets">Again.</p>')
with_chapter_one(again) do |run, *_rest, only_out|
  report.call("a repeated id is an error",
              build_problems(run, status: LINT_STATUS,
                                  errors: [/id "widgets" is already used/],
                                  only_out: only_out))
end
clash = chapter_one(nil, figure: '<p id="term_widget">Clash.</p>')
with_chapter_one(clash) do |run, *_rest, only_out|
  generated_form = /id "term_widget" must be lower case/
  report.call("an id in the build's form is an error",
              build_problems(run, status: LINT_STATUS, errors: [generated_form],
                                  only_out: only_out))
end

# ---------------------------------------------------------------------------
# Diagrams and the stylesheet
# ---------------------------------------------------------------------------

# A diagram whose root has the SVG namespace, a viewBox, root_attributes
# and content.
diagram = lambda do |content, root_attributes = ""|
  '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1 1"' \
    "#{root_attributes}>#{content}</svg>"
end

# A diagram is one <svg> root in the SVG namespace with a viewBox, and may
# not run code or load anything from outside itself; one that breaks a
# rule is reported and not copied.
{
  "a script" => diagram.call("<script>x()</script>"),
  "an event attribute" => diagram.call("", ' onload="x()"'),
  "an outside image" =>
    diagram.call('<image href="http://example.com/a.png"/>'),
  "an outside link" => diagram.call('<use xlink:href="other.svg#a"/>'),
  "an outside paint" =>
    diagram.call('<rect width="1" height="1" ' \
                 'fill="url(https://example.com/p.svg#a)"/>'),
  "an outside stylesheet" =>
    '<?xml-stylesheet href="https://example.com/x.css"?>' + diagram.call(""),
  "a document type" =>
    '<!DOCTYPE svg [<!ENTITY x "y">]>' + diagram.call(""),
  "no SVG namespace" =>
    '<svg viewBox="0 0 1 1"><rect width="1" height="1"/></svg>',
  "no viewBox" =>
    '<svg xmlns="http://www.w3.org/2000/svg" width="1" height="1"></svg>',
  "content after its root" => "#{diagram.call('')}<rect/>",
  "two roots" => diagram.call("") * 2
}.each do |what, svg|
  with_chapter_one(chapter_one(nil, figure: svg_figure),
                   svgs: { "box.svg" => svg }) do |run, _root, out, only_out|
    error = %r{docs/book/figures/box\.svg:\d+: error:}
    problems = build_problems(run, status: LINT_STATUS, errors: [error],
                                   only_out: only_out)
    problems << "the diagram was copied" if
      File.exist?(File.join(out, "figures", "box.svg"))
    report.call("a diagram with #{what} is refused", problems)
  end
end

# The attribute check reads tags as XML does, so no spelling gets an event
# attribute, a style or a reference outside the file past it. Each case is
# a diagram and the error it gives.
xlink = ' xmlns:xl="http://www.w3.org/1999/xlink"'
{
  "an event attribute after a > in a value" =>
    [diagram.call('<text font-family="a>b" onclick="x()">t</text>'),
     /onclick=/],
  "a link in an aliased xlink namespace" =>
    [diagram.call('<pattern id="p" xl:href="https://example.com/p.svg#q"/>',
                  xlink),
     /xl:href=/],
  "an unquoted href" =>
    [diagram.call('<pattern id="p" href=https://example.com/p.svg#q />'),
     /not well formed/],
  "a CSS escape in url()" =>
    [diagram.call('<rect width="1" height="1" ' \
                  'fill="u\72l(https://example.com/p.svg#a)"/>'),
     /fill=/],
  "a character reference in url()" =>
    [diagram.call('<rect width="1" height="1" ' \
                  'fill="&#117;rl(https://example.com/p.svg#a)"/>'),
     /fill=/],
  "a style attribute" =>
    [diagram.call('<rect width="1" height="1" style="fill:red"/>'),
     /style=/],
  "a style element" =>
    [diagram.call("<style>rect { fill: red; }</style>"), /element <style>/],
  "an end tag that closes the wrong element" =>
    [diagram.call("<g><text>t</g></text>"), %r{</g>}],

  # What XML does not allow, so that a diagram that passes is well formed.
  "a bare & in text" =>
    [diagram.call("<text>a & b</text>"), /"&" in text/],
  "an entity XML does not define" =>
    [diagram.call("<text>a&nbsp;b</text>"), /"&nbsp;" in text/],
  "a reference to a control character" =>
    [diagram.call("<text>&#1;</text>"), /"&#1;" in text/],
  "a ]]> in text" =>
    [diagram.call("<text>a ]]> b</text>"), /\]\]> in text/],
  "a control character in the file" =>
    [diagram.call("<text>a\fb</text>"), /control character/],
  "a vertical tab between attributes" =>
    [diagram.call("<rect\vwidth=\"1\" height=\"1\"/>"), /not well formed/],
  "a -- inside a comment" =>
    [diagram.call("<!-- a -- b -->"), /a comment holding --/],
  "a comment that ends in --->" =>
    [diagram.call("<!-- a --->"), /a comment holding --/],
  "a pseudo-attribute XML does not define in the XML declaration" =>
    ['<?xml version="1.0" onload="x()"?>' + diagram.call(""),
     /XML declaration/],
  "an encoding the file does not have" =>
    ['<?xml version="1.0" encoding="UTF-16"?>' + diagram.call(""),
     /XML declaration/],
  "a DEL character in the file" =>
    [diagram.call("<text>a\x7fb</text>"), /control character/],

  # A comment an HTML parser closes early, at "<!-->" or "<!--->", where
  # XML reads one comment; what follows would be markup to the browser.
  "a comment that starts with >" =>
    [diagram.call("<!--><text onclick=\"x()\">t</text>-->"),
     /a comment that starts with > or ->/],
  "a comment that starts with ->" =>
    [diagram.call("<!---><text onclick=\"x()\">t</text>-->"),
     /a comment that starts with > or ->/]
}.each do |what, (svg, pattern)|
  with_chapter_one(chapter_one(nil, figure: svg_figure),
                   svgs: { "box.svg" => svg }) do |run, _root, out, only_out|
    error = %r{docs/book/figures/box\.svg:\d+: error: .*#{pattern.source}}
    problems = build_problems(run, status: LINT_STATUS, errors: [error],
                                   only_out: only_out)
    problems << "the diagram was copied" if
      File.exist?(File.join(out, "figures", "box.svg"))
    report.call("a diagram with #{what} is refused", problems)
  end
end

# Only diagrams live in docs/book/figures: any other file or directory,
# such as a crop of a page, is an error, so no picture of a document is
# committed by mistake. A hidden file, such as a file manager's, is
# skipped.
with_chapter_one(chapter_one(nil, figure: svg_figure),
                 svgs: { "box.svg" => SVG,
                         "page-5.png" => "\x89PNG\r\n\x1a\n",
                         ".DS_Store" => "x" },
                 prepare: lambda do |_dir, root|
                   FileUtils.mkdir_p(File.join(root, "docs", "book",
                                               "figures", "crops"))
                 end) do |run, *_rest, only_out|
  figures = %r{docs/book/figures/}
  report.call("a file in docs/book/figures that is not a diagram is an error",
              build_problems(run, status: LINT_STATUS,
                                  errors: [/#{figures}page-5\.png:1: error: /,
                                           /#{figures}crops:1: error: /],
                                  absent: [/DS_Store/], only_out: only_out))
end

# A diagram is copied as written. One with " on", "=", ">", XML's own
# entities and numeric references in its text, comments, an XML
# declaration, and paints from inside the file, quoted or not, is fine.
commented = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n" \
            "<!-- drawn - by hand -->\n" +
            diagram.call('<defs><pattern id="p"/></defs>' \
                         '<text x="1" y="20">turn one = two &amp; &lt; ' \
                         "&gt; &quot; &apos; &#215; &#x2019; > ]]\t\n</text>" \
                         '<rect width="1" height="1" fill="url(#p)"/>' \
                         '<rect width="1" height="1" ' \
                         "fill=\"url('#p')\"/>")
with_chapter_one(chapter_one(nil, figure: svg_figure),
                 svgs: { "box.svg" => commented }) do |run, _root, out,
                                                       only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  problems << "the copy differs from the diagram" unless
    page(out, "figures/box.svg") == commented
  report.call("a diagram is copied as written", problems)
end

# A diagram no chapter shows is a warning.
with_build(chapters: book,
           svgs: { "box.svg" => SVG }) do |run, _root, out, only_out|
  unused = %r{box\.svg:1: warning: no chapter uses this figure}
  problems = build_problems(run, status: 0, errors: [unused],
                                 only_out: only_out)
  problems << "an unused diagram was copied" if
    File.exist?(File.join(out, "figures", "box.svg"))
  report.call("an unused diagram is a warning", problems)
end

# The stylesheet loads nothing from elsewhere. Each problem is reported
# at its line, which follows the real stylesheet's last.
css_lines = File.read(File.join(REPO_BOOK, "book.css")).lines.size
{
  "an import" => "@import \"a.css\";",
  "a url()" => "p { background: url(a.png); }",
  "an image-set() with a remote string" =>
    "p { background-image: image-set(\"https://example.com/a.png\" 1x); }"
}.each do |what, rule|
  with_build(chapters: book, prepare: lambda do |_dir, root|
    path = File.join(root, "docs", "book", "book.css")
    File.write(path, "#{File.read(path).chomp}\n#{rule}\n")
  end) do |run, *_rest, only_out|
    error = /book\.css:#{css_lines + 1}: error: the stylesheet uses/
    report.call("a stylesheet with #{what} is an error",
                build_problems(run, status: LINT_STATUS, errors: [error],
                                    only_out: only_out))
  end
end

# ---------------------------------------------------------------------------
# Links into the manual and the companion
# ---------------------------------------------------------------------------

# A link into the manual is relative inside the repository's build
# directory and lands on GitHub's anchor for the heading; outside build/,
# the label stays and no host path is written.
manual_links = '<p>See <a data-manual="1.1"></a> and ' \
               '<a data-microcode="2.3"></a>.</p>'
with_chapter_one(chapter_one(nil, figure: manual_links)) do |run, _root, out,
                                                             only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  one = page(out, "one.html")
  problems << "no manual link with GitHub's anchor" unless
    one.include?('href="../../docs/cm2-manual.md#11-the-cm_link-call"')
  problems << "no companion link" unless
    one.include?('href="../../docs/cm2-manual-microcode.md' \
                 '#23-branch-conditions"')
  report.call("manual and companion links are relative inside build/",
              problems)
end
with_chapter_one(chapter_one(nil, figure: manual_links),
                 out: "elsewhere/site") do |run, root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  pages = Dir.glob(File.join(out, "*.html")).map { |p| File.read(p) }.join
  problems << "no manual label" unless pages.include?("manual &#167;1.1")
  problems << "a page names the host directory" if
    pages.include?(File.dirname(root)) || pages.include?("cm2-manual.md#")
  report.call("no host path is written when the site is outside the " \
              "repository", problems)
end

# ---------------------------------------------------------------------------
# The output directory
# ---------------------------------------------------------------------------

# An earlier site holds the stamp file the build writes.
earlier_site = lambda do |path, files = {}|
  FileUtils.mkdir_p(path)
  File.write(File.join(path, ".book-site"), "an earlier build\n")
  files.each { |name, text| File.write(File.join(path, name), text) }
end

# Inside a repository the output goes in a directory under its build/, so
# a build cannot replace a source; no directory that holds the inputs is
# ever used.
{
  "among the sources" =>
    ->(root) { File.join(root, "docs", "book", "figures") },
  "that holds the repository" => ->(root) { File.dirname(root) },
  "that is the repository's build/ itself" =>
    ->(root) { File.join(root, "build") },
  "beside build/ in the repository" => ->(root) { File.join(root, "site") }
}.each do |what, place|
  with_build(chapters: book) do |_run, root, _out, _only|
    target = place.call(root)
    before = snapshot(File.dirname(root), "/nonexistent")
    bad = run_bounded(TOOL, ["--root", root, "-o", target])
    refused = /\Abuild-book\.rb: refusing to write the site/
    problems = build_problems(bad, status: USAGE_STATUS, errors: [refused])
    problems << "something changed" unless
      snapshot(File.dirname(root), "/nonexistent") == before
    report.call("an output directory #{what} is refused", problems)
  end
end

# Inside any other checkout too, a site goes only under its build/, so no
# image of a document lands among its files.
other_checkout = lambda do |dir, _root|
  FileUtils.mkdir_p(File.join(dir, "other", ".git"))
end
with_build(chapters: book, out: "other/site",
           prepare: other_checkout) do |run, *_rest, only_out|
  outside_build = %r{inside .*/other it must go in a directory under}
  report.call("an output directory in another checkout, outside its " \
              "build/, is refused",
              build_problems(run, status: USAGE_STATUS,
                                  errors: [outside_build],
                                  only_out: only_out))
end
with_build(chapters: book, out: "other/build/site",
           prepare: other_checkout) do |run, *_rest, only_out|
  report.call("an output directory under another checkout's build/ is used",
              build_problems(run, status: 0, errors: clean,
                                  only_out: only_out))
end

# The output directory may not be a link: the build would replace what it
# leads to, here an earlier site somewhere else. A link above it is
# followed, and the rule applies where it leads.
with_build(chapters: book, prepare: lambda do |dir, root|
  earlier_site.call(File.join(dir, "victim-site"), "index.html" => "keep")
  FileUtils.mkdir_p(File.join(root, "build"))
  File.symlink(File.join(dir, "victim-site"), File.join(root, "build", "book"))
end) do |run, _root, out, only_out|
  link_refused = /refusing to write the site .*: it is a symbolic link/
  problems = build_problems(run, status: USAGE_STATUS, errors: [link_refused],
                                 only_out: only_out)
  problems << "the link was replaced" unless File.symlink?(out)
  report.call("an output directory that is a link is refused", problems)
end
link_to_docs = lambda do |dir, root|
  File.symlink(File.join(root, "docs"), File.join(dir, "link"))
end
with_build(chapters: book, prepare: link_to_docs,
           out: "link/site") do |run, *_rest, only_out|
  report.call("an output directory reached through a link is judged where " \
              "the link leads",
              build_problems(run, status: USAGE_STATUS,
                                  errors: [/refusing to write the site/],
                                  only_out: only_out))
end
Dir.mktmpdir("test-build-book-case") do |probe|
  if File.directory?(probe.swapcase)
    with_build(chapters: book,
               out: "REPO/docs/site") do |run, *_rest, only_out|
      report.call("an output directory spelled in other letter case is " \
                  "refused",
                  build_problems(run, status: USAGE_STATUS,
                                      errors: [/refusing to write the site/],
                                      only_out: only_out))
    end
  else
    puts "skip the letter-case check: this file system tells letter case " \
         "apart"
  end
end

# Only a directory that holds the stamp, an earlier site, is replaced; a
# directory with any other content is refused and kept, even one that
# looks like a site.
{
  "notes" => { "notes.txt" => "mine" },
  "a web site" => { "index.html" => "<p>mine</p>", "book.css" => "p {}",
                    "blog/post.md" => "mine" }
}.each do |what, files|
  with_build(chapters: book, out: "elsewhere/site",
             prepare: lambda do |dir, _root|
               files.each do |name, text|
                 path = File.join(dir, "elsewhere", "site", name)
                 FileUtils.mkdir_p(File.dirname(path))
                 File.write(path, text)
               end
             end) do |run, _root, out, only_out|
    not_a_site = /refusing to replace .*: it holds no \.book-site/
    problems = build_problems(run, status: USAGE_STATUS, errors: [not_a_site],
                                   only_out: only_out)
    kept = files.all? do |name, text|
      path = File.join(out, name)
      File.file?(path) && File.read(path) == text
    end
    problems << "the directory was changed" unless
      kept && !File.exist?(File.join(out, ".book-site"))
    report.call("a directory holding #{what} is not replaced", problems)
  end
end
with_build(chapters: book, out: "elsewhere/site") do |run, root, out,
                                                      only_out|
  problems = build_problems(run, status: 0, only_out: only_out)
  problems << "no stamp in the site" unless
    File.file?(File.join(out, ".book-site"))
  File.write(File.join(out, "extra.txt"), "left by hand")
  again = run_bounded(TOOL, ["--root", root, "-o", out])
  problems += build_problems(again, status: 0)
  problems << "the earlier site was not replaced" if
    File.exist?(File.join(out, "extra.txt"))
  report.call("an earlier site outside the repository is replaced", problems)
end

# A build writes a new site and puts it in place of the old one, so no
# file of the old site is written through or left behind, even a link
# that leads out of it, and what the link leads to is kept.
linked_site = lambda do |dir, root|
  earlier_site.call(File.join(root, "build", "book"))
  FileUtils.mkdir_p(File.join(dir, "outside"))
  File.write(File.join(dir, "outside", "keep.txt"), "keep")
  File.symlink(File.join(dir, "outside"),
               File.join(root, "build", "book", "figures"))
end
with_chapter_one(chapter_one(nil, figure: svg_figure),
                 svgs: { "box.svg" => SVG },
                 prepare: linked_site) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  figures = File.join(out, "figures")
  problems << "figures/ is not the build's own directory" if
    File.symlink?(figures) || !File.directory?(figures)
  report.call("a link in the old site leads no write or delete outside it",
              problems)
end
with_build(chapters: book) do |run, root, out, _only|
  problems = build_problems(run, status: 0)
  File.delete(File.join(root, "docs", "book", "chapters", "two.html"))
  File.write(File.join(out, "mine.txt"), "not the build's")
  again = run_bounded(TOOL, ["--root", root, "-o", out])
  problems += build_problems(again, status: 0)
  problems << "stale page kept" if File.exist?(File.join(out, "two.html"))
  problems << "stale file kept" if File.exist?(File.join(out, "mine.txt"))
  problems << "current page missing" unless
    File.exist?(File.join(out, "one.html"))
  problems << "left behind #{beside(out).inspect}" unless beside(out).empty?
  report.call("a rebuild leaves no file of the old site", problems)
end

# A killed build leaves its new directory behind, or the old site renamed
# beside the output directory. The next build deletes such a directory
# once it is an hour old, and only one that has the name a build gives it
# and holds the stamp: a reader's directory named like one is kept, here
# outside any repository, where nothing else limits what the build may
# touch. Each directory beside the site: whether it holds the stamp,
# whether it is old, and whether the build keeps it.
killed = "site.new-0123456789abcdef"
StaleCase = Data.define(:stamped, :old, :kept)
stale_cases = {
  killed => StaleCase.new(stamped: true, old: true, kept: false),
  "#{killed}.old" => StaleCase.new(stamped: true, old: true, kept: false),
  "site.new-00112233445566ff" =>
    StaleCase.new(stamped: true, old: false, kept: true),
  "site.new-fedcba9876543210" =>
    StaleCase.new(stamped: false, old: true, kept: true),
  "site.new-mine" => StaleCase.new(stamped: false, old: true, kept: true),
  "site.new-mine-0123456789abcdef" =>
    StaleCase.new(stamped: true, old: true, kept: true),
  "my-site.new-0123456789abcdef" =>
    StaleCase.new(stamped: true, old: true, kept: true),
  "#{killed}.mine" => StaleCase.new(stamped: true, old: true, kept: true),
  "#{killed}.old.mine" =>
    StaleCase.new(stamped: true, old: true, kept: true),
  "site.new-0123456789abcde" =>
    StaleCase.new(stamped: true, old: true, kept: true),
  "#{killed}0" => StaleCase.new(stamped: true, old: true, kept: true),
  "notes" => StaleCase.new(stamped: true, old: true, kept: true)
}
with_build(chapters: book, out: "elsewhere/site",
           prepare: lambda do |dir, _root|
             hours_ago = Time.now - 7200
             stale_cases.each do |name, c|
               path = File.join(dir, "elsewhere", name)
               FileUtils.mkdir_p(path)
               File.write(File.join(path, "notes.txt"), "mine")
               File.write(File.join(path, ".book-site"), "x") if c.stamped
               File.utime(hours_ago, hours_ago, path) if c.old
             end
           end) do |run, _root, out, _only|
  problems = build_problems(run, status: 0, errors: clean)
  left = beside(out).sort
  kept = stale_cases.select { |_name, c| c.kept }.keys.sort
  problems << "beside the site: #{left.inspect}, want #{kept.inspect}" unless
    left == kept
  report.call("only stamped directories killed builds left are swept, " \
              "once old", problems)
end

# A directory beside the site that vanishes while the build looks at it,
# as when another build sweeps it first, is taken as gone. A small driver
# loads build-book.rb and makes the listing of the output directory's
# parent name a directory that does not exist.
SWEEP_DRIVER = <<~'RUBY'
  # Usage: driver.rb TOOL OUT. Makes a new site beside OUT with OutputDir
  # while a directory named like a killed build's vanishes between being
  # listed and being read, and prints how it ended.
  load ARGV[0]
  OUT = ARGV[1]
  VANISHED = "#{File.basename(OUT)}.new-0123456789abcdef"

  # Listing OUT's parent names VANISHED, which does not exist.
  module VanishingEntry
    def children(dir, *rest, **options)
      names = super
      dir == File.dirname(OUT) ? names + [VANISHED] : names
    end
  end

  Dir.singleton_class.prepend(VanishingEntry)
  begin
    OutputDir.new(OUT).discard
    puts "made"
  rescue StandardError => e
    puts "stopped by #{e.class}"
  end
RUBY
Dir.mktmpdir("test-build-book-sweep") do |dir|
  driver = File.join(dir, "driver.rb")
  File.write(driver, SWEEP_DRIVER)
  run = run_bounded(driver, [TOOL, File.join(dir, "site")])
  problems = []
  problems << "#{run.ending}, stdout #{run.stdout.inspect}, " \
              "stderr #{run.stderr[0, 300].inspect}" unless
    run.status&.zero? && run.stdout == "made\n"
  report.call("a directory that vanishes during the sweep is taken as gone",
              problems)
end

# A reader sees no site, or a complete one: never pages without their
# stylesheet, never a stylesheet half written. Three builds run one after
# another, starting from no site, while the directory is read as often as
# possible.
with_build(chapters: book) do |run, root, out, _only|
  problems = build_problems(run, status: 0)
  expected = Dir.children(out).sort
  css = page(out, "book.css")
  FileUtils.rm_rf(out)
  seen = Hash.new(0)
  3.times do
    pid = spawn_build(["--root", root, "-o", out])
    deadline = monotonic_now + time_bound(TIMEOUT)
    loop do
      names = begin
        Dir.children(out).sort
      rescue SystemCallError
        []
      end
      unless names.empty?
        seen[:partial] += 1 unless names == expected
        text = begin
          File.read(File.join(out, "book.css"))
        rescue SystemCallError
          nil
        end
        seen[:css] += 1 if text && text != css
      end
      break if Process.wait(pid, Process::WNOHANG)

      next unless monotonic_now > deadline

      stop(pid)
      problems << "a build did not finish"
      break
    end
  end
  if seen[:partial].positive?
    problems << "#{seen[:partial]} views of a half-written site"
  end
  if seen[:css].positive?
    problems << "#{seen[:css]} reads of a half-written book.css"
  end
  problems << "the site is not complete" unless
    File.directory?(out) && Dir.children(out).sort == expected
  problems << "left behind #{beside(out).inspect}" unless beside(out).empty?
  report.call("a reader never sees a site half written", problems)
end

# Two builds that finish together race to put their sites in place; one
# complete site is left, and nothing beside it.
with_build(chapters: book) do |run, root, out, _only|
  problems = build_problems(run, status: 0)
  expected = Dir.children(out).sort
  pids = Array.new(2) { spawn_build(["--root", root, "-o", out]) }
  statuses = pids.map { |pid| Process.wait2(pid)[1] }
  problems << "a build failed" unless statuses.all?(&:success?)
  problems << "the site is not complete" unless
    File.directory?(out) && Dir.children(out).sort == expected
  problems << "left behind #{beside(out).inspect}" unless beside(out).empty?
  report.call("two builds at once leave one complete site", problems)
end

# When putting the new site in place fails, or the build is stopped while
# it does, the old site is back in place and nothing is left beside it.
# A small driver loads build-book.rb and makes one step of publish fail.
PUBLISH_DRIVER = <<~'RUBY'
  # Usage: driver.rb TOOL OUT MODE. Puts a new site in place of the one at
  # OUT with OutputDir, one step of publish failing as MODE says, and
  # prints how publish ended.
  load ARGV[0]
  OUT = ARGV[1]
  MODE = ARGV[2]
  FAILURE = MODE == "error" ? Errno::EXDEV : Interrupt

  # The rename that puts the new site in place fails.
  module FailRename
    def rename(from, to)
      raise FAILURE if to == OUT && !from.end_with?(".old")

      super
    end
  end

  # Deleting the old site, once the new one is in place, fails once.
  module FailCleanup
    def rm_rf(path, **options)
      if path.to_s.end_with?(".old") && !@failed
        @failed = true
        raise FAILURE
      end
      super
    end
  end

  if MODE == "late-interrupt"
    FileUtils.singleton_class.prepend(FailCleanup)
  else
    File.singleton_class.prepend(FailRename)
  end
  site = OutputDir.new(OUT)
  begin
    site.write("index.html", "new")
    site.publish
    puts "published"
  rescue Exception => e # rubocop:disable Lint/RescueException
    puts "stopped by #{e.class}"
  ensure
    site.discard
  end
RUBY
Dir.mktmpdir("test-build-book-publish") do |dir|
  driver = File.join(dir, "driver.rb")
  File.write(driver, PUBLISH_DRIVER)
  {
    "error" => ["Errno::EXDEV", "old"],
    "interrupt" => ["Interrupt", "old"],
    "late-interrupt" => ["Interrupt", "new"]
  }.each do |mode, (ending, kept)|
    out = File.join(dir, mode, "site")
    earlier_site.call(out, "index.html" => "old")
    run = run_bounded(driver, [TOOL, out, mode])
    problems = []
    problems << "#{run.ending}, stdout #{run.stdout.inspect}, " \
                "stderr #{run.stderr[0, 300].inspect}" unless
      run.status&.zero? && run.stdout == "stopped by #{ending}\n"
    problems << "the #{kept} site is not in place" unless
      page(out, "index.html") == kept
    problems << "left behind #{beside(out).inspect}" unless beside(out).empty?
    report.call("publish stopped (#{mode}) leaves the #{kept} site and " \
                "nothing beside it", problems)
  end
end

# A driver that runs build-book.rb with its TOOL_TIMEOUT, the seconds
# an external tool may run, set to another whole number of seconds.
TIMEOUT_DRIVER = <<~'RUBY'
  # Usage: driver.rb TOOL SECONDS ARGS... Runs build-book.rb on ARGS with
  # TOOL_TIMEOUT set to SECONDS.
  load ARGV.shift
  seconds = Integer(ARGV.shift)
  Object.send(:remove_const, :TOOL_TIMEOUT)
  TOOL_TIMEOUT = seconds
  main(ARGV)
RUBY

# A build stopped by a signal kills the tool it is waiting for (here one
# that would run three times as long as the build is given to stop), so
# it stops at once; it deletes its new directory, keeps the old site,
# and exits with 128 plus the signal's number. The build runs through
# TIMEOUT_DRIVER with a TOOL_TIMEOUT longer than the tool's run, so only
# the signal can end the build quickly: one that acted on it only once
# the tool had been cut off would outlast STOP_LIMIT_S.
STOP_LIMIT_S = time_bound(10)
Dir.mktmpdir("test-build-book-signal") do |tools_dir|
  driver = File.join(tools_dir, "driver.rb")
  File.write(driver, TIMEOUT_DRIVER)
  tool_timeout_s = (4 * STOP_LIMIT_S).ceil
  started = File.join(tools_dir, "started")
  fake_tools(File.join(tools_dir, "bin"),
             "pdfinfo" => "echo $$ > '#{started}.tmp'; " \
                          "mv '#{started}.tmp' '#{started}'; " \
                          "exec sleep #{3 * STOP_LIMIT_S}",
             "pdftoppm" => "exit 1")
  store = File.join(tools_dir, "store")
  FileUtils.mkdir_p(File.join(store, "a"))
  File.binwrite(File.join(store, "a", "tiny.pdf"), tiny_pdf)
  pdf_sha = Digest::SHA256.hexdigest(tiny_pdf)
  { "INT" => 130, "TERM" => 143 }.each do |signal, status|
    File.delete(started) if File.exist?(started)
    with_chapter_one(chapter_one(nil, figure: crop_figure),
                     sources: "KEYA #{pdf_sha} a/tiny.pdf\n",
                     survey_extra: pdf_sha,
                     args: ["--no-render"]) do |run, root, out, _only|
      problems = build_problems(run, status: 0)
      old_index = page(out, "index.html")
      err = File.join(tools_dir, "stderr")
      pid = with_path("#{File.join(tools_dir, 'bin')}:/usr/bin:/bin") do
        Process.spawn(RbConfig.ruby, driver, TOOL, tool_timeout_s.to_s,
                      "--root", root, "-o", out, "--docs", store,
                      out: File::NULL, err: err)
      end
      deadline = monotonic_now + time_bound(TIMEOUT)
      sleep POLL until File.exist?(started) || monotonic_now > deadline
      tool_pid = File.exist?(started) ? File.read(started).to_i : nil
      problems << "the tool never started" unless tool_pid
      Process.kill(signal, pid)
      waited = nil
      stop_by = monotonic_now + STOP_LIMIT_S
      until waited || monotonic_now > stop_by
        waited = Process.wait2(pid, Process::WNOHANG)
        sleep POLL unless waited
      end
      if !waited
        stop(pid)
        problems << "the build did not stop within #{STOP_LIMIT_S} s"
      elsif waited[1].exitstatus != status
        problems << "status #{waited[1].exitstatus.inspect}, want #{status}"
      end
      message = File.read(err)
      problems << "stderr #{message[0, 300].inspect}" unless
        message.include?("build-book.rb: stopped by SIG#{signal}")
      problems << "the old site changed" unless
        page(out, "index.html") == old_index
      problems << "left behind #{beside(out).inspect}" unless beside(out).empty?
      alive = tool_pid && process_alive?(tool_pid)
      problems << "the tool still runs" if alive
      Process.kill("KILL", tool_pid) if alive
      report.call("a build stopped by SIG#{signal} cleans up and exits " \
                  "#{status}", problems)
    end
  end
end

# A tool that runs past TOOL_TIMEOUT is killed, and its crop is a
# placeholder. A small driver loads build-book.rb, lowers TOOL_TIMEOUT to
# one second and runs the build; the fake pdfinfo would sleep twice as
# long as the build is given.
BUILD_LIMIT_S = time_bound(15)
Dir.mktmpdir("test-build-book-timeout") do |tools_dir|
  driver = File.join(tools_dir, "driver.rb")
  File.write(driver, TIMEOUT_DRIVER)
  pid_file = File.join(tools_dir, "pid")
  fake_tools(File.join(tools_dir, "bin"),
             "pdfinfo" => "echo $$ > '#{pid_file}'; " \
                          "exec sleep #{2 * BUILD_LIMIT_S}",
             "pdftoppm" => "exit 1")
  store = File.join(tools_dir, "store")
  FileUtils.mkdir_p(File.join(store, "a"))
  File.binwrite(File.join(store, "a", "tiny.pdf"), tiny_pdf)
  pdf_sha = Digest::SHA256.hexdigest(tiny_pdf)
  with_chapter_one(chapter_one(nil, figure: crop_figure),
                   sources: "KEYA #{pdf_sha} a/tiny.pdf\n",
                   survey_extra: pdf_sha,
                   args: ["--no-render"]) do |_run, root, out, _only|
    started = monotonic_now
    run = with_path("#{File.join(tools_dir, 'bin')}:/usr/bin:/bin") do
      run_bounded(driver, [TOOL, "1", "--root", root, "-o", out,
                           "--docs", store])
    end
    elapsed = monotonic_now - started
    killed = Regexp.new("warning: crop page-one: the tools could not " \
                        'render the region \(pdfinfo: killed after 1 s\)')
    problems = build_problems(run, status: 0, errors: [killed])
    problems << "the build took #{elapsed.round(1)} s" if
      elapsed > BUILD_LIMIT_S
    tool_pid = File.exist?(pid_file) ? File.read(pid_file).to_i : nil
    alive = tool_pid && process_alive?(tool_pid)
    problems << "the tool never started" unless tool_pid
    problems << "the tool still runs" if alive
    Process.kill("KILL", tool_pid) if alive
    problems += placeholder_problems(out)
    report.call("a tool that runs past TOOL_TIMEOUT is killed", problems)
  end
end

# ---------------------------------------------------------------------------
# Document crops
# ---------------------------------------------------------------------------

pdf = tiny_pdf
sha = Digest::SHA256.hexdigest(pdf)
crop_book = { "one" => chapter_one(nil, figure: crop_figure),
              "two" => CHAPTER_TWO }
registered = "KEYA #{sha} a/tiny.pdf\n"
rendered = [/0 errors, 0 warnings, 1 of 1 document figures rendered/]
could_not_render = /warning: crop page-one: the tools could not render/
# A file name with what a shell, an option parser or ImageMagick (a frame
# "[0]", a pattern "%d") could read as something other than a name.
odd_name = "-odd \"quote\" 'apostrophe' frame[0] pattern%d new\nline"

# sources.txt is checked: its lines, and that each file is used and its
# hash recorded in the research survey. Each case: what is wrong,
# sources.txt, the exit status and the diagnostic.
[
  ["a malformed line",
   "KEYA #{sha}\n",
   LINT_STATUS, /sources\.txt:1: error: expected KEY SHA256 PATH/],
  ["a photograph without .jpg",
   "KEYA:1 #{sha} a/photo.png\n",
   LINT_STATUS, /must end in \.jpg or \.jpeg/],
  ["a file no crop uses",
   "#{registered}KEYB #{sha} a/other.pdf\n",
   0, /sources\.txt:2: warning: no crop uses KEYB/],
  ["a hash the survey does not record",
   registered,
   0, /warning: the SHA-256 recorded for KEYA is not in/]
].each do |what, sources, status, pattern|
  survey = what.include?("survey") ? "" : sha
  with_build(chapters: crop_book, sources: sources, survey_extra: survey,
             args: ["--no-render"]) do |run, *_rest, only_out|
    report.call("#{what} in sources.txt is reported",
                build_problems(run, status: status, errors: [pattern],
                                    only_out: only_out))
  end
end

with_build(chapters: crop_book, sources: registered, survey_extra: sha,
           args: ["--docs", "/nonexistent-store"]) do |run, _root, out,
                                                       only_out|
  problems = build_problems(run, status: 0,
                                 errors: [/note: crop page-one: no copy/],
                                 only_out: only_out)
  report.call("a missing copy gives a placeholder",
              problems + placeholder_problems(out))
end

with_build(chapters: crop_book, sources: registered, survey_extra: sha,
           args: ["--no-render"]) do |run, _root, out, only_out|
  none_rendered = /0 errors, 0 warnings, 0 of 1 document figures rendered/
  problems = build_problems(run, status: 0, errors: [none_rendered],
                                 only_out: only_out)
  report.call("--no-render gives a placeholder",
              problems + placeholder_problems(out))
end

# Only a "#" that starts a line begins a comment in sources.txt.
with_build(chapters: crop_book,
           sources: "# the documents\nKEYA #{sha} a/b#c.pdf\n",
           survey_extra: sha,
           args: ["--no-render"]) do |run, _root, out, only_out|
  problems = build_problems(run, status: 0, errors: clean, only_out: only_out)
  problems << "the path lost its #" unless
    page(out, "one.html").include?("a/b#c.pdf")
  report.call("a # inside a path is part of the path", problems)
end

# A --doc copy for a source sources.txt does not list would go unused, so
# it is refused.
with_build(chapters: crop_book, sources: registered, survey_extra: sha,
           args: ["--no-render", "--doc",
                  "KEYZ=/nonexistent.pdf"]) do |run, *_rest, only_out|
  unlisted = /\Abuild-book\.rb: --doc KEYZ: .*lists no source KEYZ/
  report.call("--doc for an unlisted source is refused",
              build_problems(run, status: USAGE_STATUS, errors: [unlisted],
                                  only_out: only_out))
end

# A copy larger than the build reads is reported as too large, not as
# unreadable, and is not read past the bound.
Dir.mktmpdir("test-build-book-large") do |store_dir|
  FileUtils.mkdir_p(File.join(store_dir, "a"))
  File.open(File.join(store_dir, "a", "photo.jpg"), "wb") do |f|
    f.truncate((64 << 20) + 1)
  end
  with_chapter_one(chapter_one(nil, figure: crop_figure(box: "0 0 0.5 0.5")),
                   sources: "KEYA:1 #{sha} a/photo.jpg\n", survey_extra: sha,
                   args: ["--docs", store_dir]) do |run, _root, out, only_out|
    too_large = /warning: crop page-one: the copy found is larger than/
    problems = build_problems(run, status: 0, errors: [too_large],
                                   only_out: only_out)
    report.call("a copy over the size bound gives a placeholder",
                problems + placeholder_problems(out))
  end
end

# The rendering tools are development tools; a missing one fails the test.
pdftoppm = find_tool("pdftoppm")
pdfinfo = find_tool("pdfinfo")
report.call("poppler (pdfinfo, pdftoppm) is installed",
            pdftoppm && pdfinfo ? [] : ["not found in PATH; install poppler"])
if pdftoppm && pdfinfo
  Dir.mktmpdir("test-build-book-store") do |store_dir|
    FileUtils.mkdir_p(File.join(store_dir, "a"))
    store_pdf = File.join(store_dir, "a", "tiny.pdf")

    # A damaged PDF whose hash is recorded: the tools fail, the build does
    # not.
    damaged = "%PDF-1.4\n#{'garbage ' * 64}\n"
    damaged_sha = Digest::SHA256.hexdigest(damaged)
    File.write(store_pdf, damaged)
    with_build(chapters: crop_book,
               sources: "KEYA #{damaged_sha} a/tiny.pdf\n",
               survey_extra: damaged_sha,
               args: ["--docs", store_dir]) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: [could_not_render],
                                     only_out: only_out)
      report.call("a damaged PDF gives a placeholder",
                  problems + placeholder_problems(out))
    end

    # A good PDF of the recorded edition is rendered into the output only.
    File.write(store_pdf, pdf)
    with_build(chapters: crop_book, sources: registered, survey_extra: sha,
               args: ["--docs", store_dir]) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: rendered,
                                     only_out: only_out)
      image = File.join(out, "doc-figures", "page-one.png")
      if !File.file?(image)
        problems << "no image #{image}"
      elsif File.binread(image, 8) != "\x89PNG\r\n\x1a\n".b
        problems << "not a PNG"
      end
      problems << "page does not show the image" unless
        page(out, "one.html").include?("doc-figures/page-one.png")
      report.call("a recorded edition is rendered", problems)
    end

    # A --doc copy of the recorded edition is used whatever its name.
    Dir.mktmpdir("test-build-book-odd") do |odd_dir|
      path = File.join(odd_dir, "#{odd_name}.pdf")
      File.write(path, pdf)
      with_build(chapters: crop_book, sources: registered, survey_extra: sha,
                 args: ["--doc", "KEYA=#{path}"]) do |run, *_rest, only_out|
        report.call("a --doc copy with an odd name is rendered",
                    build_problems(run, status: 0, errors: rendered,
                                        only_out: only_out))
      end
    end

    # The box is a fraction of the page as a reader sees it, the CropBox:
    # here the blue lower right quarter of a white MediaBox.
    cropped = tiny_pdf(content: "0 0 1 rg 100 0 100 50 re f\n",
                       page_extra: " /CropBox [100 0 200 50]")
    cropped_sha = Digest::SHA256.hexdigest(cropped)
    File.write(store_pdf, cropped)
    whole_page = crop_figure(box: "0 0 1 1", dpi: 72)
    with_chapter_one(chapter_one(nil, figure: whole_page),
                     sources: "KEYA #{cropped_sha} a/tiny.pdf\n",
                     survey_extra: cropped_sha,
                     args: ["--docs", store_dir]) do |run, _root, out,
                                                      only_out|
      problems = build_problems(run, status: 0, errors: rendered,
                                     only_out: only_out)
      report.call("a crop box is a fraction of the CropBox",
                  problems + blue_crop_problems(out, 100, 50))
    end

    # The box is a fraction of the page as a reader sees it, rotation
    # applied: the left half of this 200 x 100 page is blue, and /Rotate
    # 90 turns the page a quarter turn clockwise, so the reader sees a
    # page 100 wide and 200 high whose top half is blue.
    turned = tiny_pdf(content: "0 0 1 rg 0 0 100 100 re f\n",
                      page_extra: " /Rotate 90")
    turned_sha = Digest::SHA256.hexdigest(turned)
    File.write(store_pdf, turned)
    top_half = crop_figure(box: "0 0 1 0.5", dpi: 72)
    with_chapter_one(chapter_one(nil, figure: top_half),
                     sources: "KEYA #{turned_sha} a/tiny.pdf\n",
                     survey_extra: turned_sha,
                     args: ["--docs", store_dir]) do |run, _root, out,
                                                      only_out|
      problems = build_problems(run, status: 0, errors: rendered,
                                     only_out: only_out)
      report.call("a crop box is a fraction of the page as rotated",
                  problems + blue_crop_problems(out, 100, 100))
    end

    # A page too small to give one pixel at the chosen resolution is a
    # placeholder, not a crash.
    speck = tiny_pdf(media: "0 0 1.2 1.2",
                     content: "0 0 1 rg 0 0 1 1 re f\n")
    speck_sha = Digest::SHA256.hexdigest(speck)
    File.write(store_pdf, speck)
    with_chapter_one(chapter_one(nil, figure: crop_figure(dpi: 50)),
                     sources: "KEYA #{speck_sha} a/tiny.pdf\n",
                     survey_extra: speck_sha,
                     args: ["--docs", store_dir]) do |run, _root, out,
                                                      only_out|
      too_small = /warning: crop page-one: .*too small/
      problems = build_problems(run, status: 0, errors: [too_small],
                                     only_out: only_out)
      report.call("a page smaller than a pixel gives a placeholder",
                  problems + placeholder_problems(out))
    end
  end
end

# ---------------------------------------------------------------------------
# Crops from photographs
# ---------------------------------------------------------------------------

# A crop from photograph 1 of KEYA, at its own resolution.
PHOTO_CHAPTER = chapter_one(nil, figure: crop_figure(box: "0 0 0.5 0.5"))
photo_book = {
  "one" => PHOTO_CHAPTER,
  "two" => CHAPTER_TWO
}

# with_build for photo_book, with photograph 1 of KEYA at a/file in the
# store and recorded with SHA-256 sha.
def with_photo(file, sha, args:, &block)
  with_chapter_one(PHOTO_CHAPTER, sources: "KEYA:1 #{sha} a/#{file}\n",
                                  survey_extra: sha, args: args, &block)
end

# A photograph's dpi is its own; asking for another is an error.
with_chapter_one(chapter_one(nil, figure: crop_figure(dpi: 100)),
                 sources: "KEYA:1 #{'0' * 64} a/photo.jpg\n",
                 args: ["--no-render"]) do |run, *_rest, only_out|
  photo_dpi = /data-dpi applies only to a PDF page/
  report.call("a data-dpi on a photograph is an error",
              build_problems(run, status: LINT_STATUS, errors: [photo_dpi],
                                  only_out: only_out))
end

# Without ImageMagick a photograph's crop is a placeholder and a warning.
fake_jpeg = "\xFF\xD8\xFF\xE0 not decoded without the tool".b
fake_sha = Digest::SHA256.hexdigest(fake_jpeg)
no_magick = /warning: crop page-one: magick \(ImageMagick\) is not installed/
Dir.mktmpdir("test-build-book-store") do |store_dir|
  FileUtils.mkdir_p(File.join(store_dir, "a"))
  File.binwrite(File.join(store_dir, "a", "photo.jpg"), fake_jpeg)
  with_path("/usr/bin:/bin") do
    with_photo("photo.jpg", fake_sha,
               args: ["--docs", store_dir]) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: [no_magick],
                                     only_out: only_out)
      report.call("a photograph without magick gives a placeholder and a " \
                  "warning", problems + placeholder_problems(out))
    end
  end
end

# The tools are found only in absolute PATH directories, their output is
# kept only up to a bound, what they make is used only if it is a PNG, and
# a photograph reaches ImageMagick only as a JPEG. Fake tools, POSIX shell
# scripts, stand in for poppler and ImageMagick.
Dir.mktmpdir("test-build-book-tools") do |tools_dir|
  # A magick in a relative PATH directory is not run, even from the
  # directory that holds it.
  marker = File.join(tools_dir, "ran")
  fake_tools(File.join(tools_dir, "bin"), "magick" => "touch '#{marker}'")
  FileUtils.mkdir_p(File.join(tools_dir, "store", "a"))
  File.binwrite(File.join(tools_dir, "store", "a", "photo.jpg"), fake_jpeg)
  store = File.join(tools_dir, "store")
  Dir.chdir(tools_dir) do
    with_path("bin:/usr/bin:/bin") do
      with_photo("photo.jpg", fake_sha,
                 args: ["--docs", store]) do |run, *_rest, only_out|
        problems = build_problems(run, status: 0, errors: [no_magick],
                                       only_out: only_out)
        problems << "the tool in a relative directory ran" if
          File.exist?(marker)
        report.call("a tool in a relative PATH directory is never run",
                    problems)
      end
    end
  end

  # A pdfinfo that writes more than the test runner lets a build hold in
  # memory (1 GB) and fails, and a pdftoppm that makes something other
  # than a PNG: each crop is a placeholder. The first passes only if the
  # build keeps a bounded part of a tool's output.
  File.binwrite(File.join(store, "a", "tiny.pdf"), pdf)
  page_info = "printf 'Pages:          1\\nPage    1 size: 200 x 100 pts\\n'"
  {
    "a tool that floods its output and fails" =>
      { "pdfinfo" => "yes flood | head -c 1200000000\nexit 1",
        "pdftoppm" => "exit 1" },
    "a tool that makes something other than a PNG" =>
      { "pdfinfo" => page_info,
        "pdftoppm" => "for last; do :; done\n" \
                      "printf 'not a png' > \"$last.png\"" }
  }.each_with_index do |(what, scripts), i|
    fake_dir = File.join(tools_dir, "fake-#{i}")
    fake_tools(fake_dir, scripts)
    with_path("#{fake_dir}:/usr/bin:/bin") do
      with_build(chapters: crop_book, sources: registered, survey_extra: sha,
                 args: ["--docs", store]) do |run, _root, out, only_out|
        problems = build_problems(run, status: 0, errors: [could_not_render],
                                       only_out: only_out)
        problems << "an image was written" if
          File.exist?(File.join(out, "doc-figures", "page-one.png"))
        report.call("#{what} gives a placeholder",
                    problems + placeholder_problems(out))
      end
    end
  end

  # A crop of more than MAX_CROP_PIXELS pixels is not rendered: the fake
  # tools report a page or photograph so large that the crop passes the
  # bound, and log each run, so the test sees that the tool that would
  # render the crop never runs. Each case: what is cropped, its book, its
  # sources.txt, and the one tool that should run, which measures it.
  runs_log = File.join(tools_dir, "runs.log")
  log_run = "echo \"$0\" >> '#{runs_log}'\n"
  huge_dir = File.join(tools_dir, "fake-huge")
  fake_tools(huge_dir,
             "pdfinfo" => "#{log_run}printf 'Pages:          1\\n" \
                          "Page    1 size: 20000 x 20000 pts\\n'",
             "pdftoppm" => "#{log_run}exit 1",
             "magick" => "#{log_run}printf 'JPEG 20000 20000\\n'")
  too_large = /#{could_not_render.source} the region \(crop too large\)/
  {
    "a PDF page" => [crop_book, registered, "pdfinfo"],
    "a photograph" =>
      [photo_book, "KEYA:1 #{fake_sha} a/photo.jpg\n", "magick"]
  }.each do |what, (chapters, sources, measuring_tool)|
    File.delete(runs_log) if File.exist?(runs_log)
    with_path("#{huge_dir}:/usr/bin:/bin") do
      with_build(chapters: chapters, sources: sources,
                 survey_extra: "#{sha} #{fake_sha}",
                 args: ["--docs", store]) do |run, _root, out, only_out|
        problems = build_problems(run, status: 0, errors: [too_large],
                                       only_out: only_out)
        runs = File.file?(runs_log) ? File.readlines(runs_log, chomp: true) : []
        tools = runs.map { |path| File.basename(path) }
        problems << "the tools ran #{tools.inspect}" unless
          tools == [measuring_tool]
        report.call("a crop of #{what} over MAX_CROP_PIXELS gives a " \
                    "placeholder", problems + placeholder_problems(out))
      end
    end
  end

  # What reaches the tools: the copy of a document, under a name the build
  # chose, never the reader's file or its name; and a photograph only as
  # a JPEG, so no other ImageMagick decoder sees it. Fakes log their
  # arguments, one per line. Each case: what is cropped, its book, its
  # sources.txt, its key, its bytes, and the form of the copy's name.
  log = File.join(tools_dir, "tools.log")
  logging = "for a; do printf '%s\\n' \"$a\" >> '#{log}'; done\n"
  fake_dir = File.join(tools_dir, "fake-logging")
  fake_tools(fake_dir, "pdfinfo" => "#{logging}#{page_info}",
                       "pdftoppm" => "#{logging}exit 1",
                       "magick" => "#{logging}printf 'JPEG 200 100\\n'")
  odd_copy = File.join(tools_dir, odd_name)
  {
    "a PDF" =>
      [crop_book, "KEYA #{sha} a/tiny.pdf\n", "KEYA", pdf, /\.pdf\z/],
    "a photograph" =>
      [photo_book, "KEYA:1 #{fake_sha} a/photo.jpg\n", "KEYA:1", fake_jpeg,
       /\.jpg\z/]
  }.each do |what, (chapters, sources, key, bytes, document)|
    File.delete(log) if File.exist?(log)
    File.binwrite(odd_copy, bytes)
    with_path("#{fake_dir}:/usr/bin:/bin") do
      with_build(chapters: chapters, sources: sources,
                 survey_extra: Digest::SHA256.hexdigest(bytes),
                 args: ["--doc",
                        "#{key}=#{odd_copy}"]) do |run, *_rest, only_out|
        problems = build_problems(run, status: 0, errors: [could_not_render],
                                       only_out: only_out)
        arguments = File.file?(log) ? File.readlines(log, chomp: true) : []
        named = arguments.grep(document)
        problems << "no tool was given the document" if named.empty?
        problems << "a tool was given the reader's file" if
          arguments.any? { |a| a.include?("pattern%d") }
        if what == "a photograph"
          problems << "magick ran #{named.size} times on the photograph, " \
                      "want 2" unless named.size == 2
          named.reject { |a| a.start_with?("jpeg:") }.each do |a|
            problems << "#{a.inspect} lacks jpeg:"
          end
        end
        report.call("only the build's copy of #{what} reaches the tools",
                    problems)
      end
    end
  end
end

magick = find_tool("magick")
report.call("ImageMagick (magick) is installed",
            magick ? [] : ["not found in PATH; install imagemagick"])
if magick
  Dir.mktmpdir("test-build-book-store") do |store_dir|
    FileUtils.mkdir_p(File.join(store_dir, "a"))
    photo = File.join(store_dir, "a", "photo.jpg")
    made = system(magick, "-size", "200x100", "xc:blue", "jpeg:#{photo}")
    jpeg = made ? File.binread(photo) : ""
    jpeg_sha = Digest::SHA256.hexdigest(jpeg)
    from_store = ["--docs", store_dir]

    # A photograph of the recorded edition is cropped at its own pixels.
    with_photo("photo.jpg", jpeg_sha,
               args: from_store) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: rendered,
                                     only_out: only_out)
      problems << "could not make the test photograph" unless made
      report.call("a photograph of the recorded edition is cropped",
                  problems + blue_crop_problems(out, 100, 50))
    end

    # A --doc copy of one photograph, KEY:N, is used whatever its name.
    Dir.mktmpdir("test-build-book-odd") do |odd_dir|
      path = File.join(odd_dir, "#{odd_name}.jpg")
      File.binwrite(path, jpeg)
      with_photo("elsewhere.jpg", jpeg_sha,
                 args: ["--doc", "KEYA:1=#{path}"]) do |run, _root, out,
                                                        only_out|
        problems = build_problems(run, status: 0, errors: rendered,
                                       only_out: only_out)
        report.call("a --doc KEY:N copy with an odd name is cropped",
                    problems + blue_crop_problems(out, 100, 50))
      end
    end

    # Another edition is not used.
    other_sha = Digest::SHA256.hexdigest("another photograph")
    with_photo("photo.jpg", other_sha,
               args: from_store) do |run, _root, out, only_out|
      not_recorded = /crop page-one: the copy found is not the recorded/
      problems = build_problems(run, status: 0, errors: [not_recorded],
                                     only_out: only_out)
      report.call("a photograph of another edition gives a placeholder",
                  problems + placeholder_problems(out))
    end

    # A file named .jpg that does not start like a JPEG is not given to
    # ImageMagick.
    png_photo = File.join(store_dir, "a", "photo-png.jpg")
    made = system(magick, "-size", "20x10", "xc:red", "png:#{png_photo}")
    png_bytes = made ? File.binread(png_photo) : ""
    png_sha = Digest::SHA256.hexdigest(png_bytes)
    with_photo("photo-png.jpg", png_sha,
               args: from_store) do |run, _root, out, only_out|
      not_jpeg = /warning: crop page-one: the copy is not a JPEG image/
      problems = build_problems(run, status: 0, errors: [not_jpeg],
                                     only_out: only_out)
      problems << "could not make the test file" unless made
      report.call("a non-JPEG file named .jpg gives a placeholder",
                  problems + placeholder_problems(out))
    end

    # A file that starts like a JPEG but does not decode as one fails in
    # the tools and gives a placeholder.
    broken = "\xFF\xD8\xFF\xE0".b + ("\x89PNG\r\n\x1A\n".b * 8)
    File.binwrite(File.join(store_dir, "a", "broken.jpg"), broken)
    broken_sha = Digest::SHA256.hexdigest(broken)
    with_photo("broken.jpg", broken_sha,
               args: from_store) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: [could_not_render],
                                     only_out: only_out)
      report.call("a file that starts like a JPEG but does not decode " \
                  "gives a placeholder", problems + placeholder_problems(out))
    end

    # The box is measured on the photograph as a viewer shows it: a
    # 200 x 100 picture whose orientation tag turns it a quarter turn is
    # 100 x 200, so the top left quarter is 50 x 100.
    exif = "MM".b + [42, 8, 1].pack("nNn") +
           [0x0112, 3, 1, 6, 0, 0].pack("nnNnnN")
    app1 = "Exif\0\0".b + exif
    turned = jpeg[0, 2] + "\xFF\xE1".b + [app1.bytesize + 2].pack("n") +
             app1 + jpeg[2..].to_s
    File.binwrite(File.join(store_dir, "a", "turned.jpg"), turned)
    turned_sha = Digest::SHA256.hexdigest(turned)
    with_photo("turned.jpg", turned_sha,
               args: from_store) do |run, _root, out, only_out|
      problems = build_problems(run, status: 0, errors: rendered,
                                     only_out: only_out)
      report.call("a photograph's box follows its orientation tag",
                  problems + blue_crop_problems(out, 50, 100))
    end
  end
end

exit checks.finish

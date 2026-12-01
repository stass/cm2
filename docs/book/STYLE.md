# How the book is written

This is the style guide for *Inside the Connection Machine CM-2*, the book in
`docs/book/`. It covers the voice, the rules that keep the book readable by
someone who has never met the machine, the chapter template, the markup the
build understands, and how to add a term, a figure or a document picture.
[OUTLINE.md](OUTLINE.md) holds the plan: parts, chapters, the question each
chapter answers, the term introduction map and the planned figures. A
writer new to the book can start at section 12, which walks through
writing a chapter and points back to the rules it uses. The chapters
`chapters/big-idea.html` and `chapters/one-bit-processor.html` are the
models for voice, depth and markup.

## 1. Who the book is for

A reader who uses computers but has never studied how one is built. They
should be able to read the book from the first page and never meet a word
they have not been given. A specialist should still find every statement
sourced and every guess marked.

## 2. The book follows the manual

The reference manual, [docs/cm2-manual.md](../cm2-manual.md), is the
reference; the book explains the same facts for a newcomer.

- Every statement about the machine has a source, cited with the manual's
  reference keys (`TS90`, `BETA`, `HA88`, ...) and page conventions. The
  manual's References section says how each document's pages are counted.
- A fact the book and the manual state differently is a bug in one of them.
  Do not quietly pick one: check the source, and fix the wrong document or
  raise the difference.
- Inferences and unknowns are marked as such (section 6), exactly where the
  manual marks them. A guess never becomes a fact because it reads well.
- When the manual or its microcode companion has more detail, link to it
  with `data-manual` or `data-microcode` (section 7.4) instead of
  repeating it.

## 3. Own words only

- Write every sentence yourself. Nothing is copied from a Thinking Machines
  or vendor document; the most allowed is a short quoted phrase, in
  quotation marks, with a citation.
- No listings of real microcode, no decompiled code, no header text.
- Worked examples are made up to show a mechanism. Label each one with
  `<span class="synthetic">Synthetic example</span>`, and say in the text
  what is invented (addresses, values, field lengths).
- Pictures of historical documents are never committed to cm2's tree. They
  are rendered into the local build from the reader's own copies (section 9).

## 4. Voice and plain words

- **Short sentences, common words.** Prefer "uses" to "utilises", "about"
  to "approximately", "part" to "component". One idea per sentence where
  possible.
- **Explain before naming.** Describe the thing in plain words first, then
  give it its name: "one-bit holding places that keep a value from one
  cycle to the next. These are latches."
- **One term, one meaning.** Once a term is chosen, use it every time. Do
  not alternate "node", "section" and "SPRINT section" for the same thing;
  name the alternatives once, where the term is defined.
- **Analogies** are welcome where they carry the idea (the hall of clerks in
  Chapter 1). Say where the analogy stops being true.
- **Tense.** The present tense for how the machine works ("the sequencer
  sends ..."); the past tense for history ("Thinking Machines sold ...").
- **Numbers.** Write numbers with digits and commas (65,536). Write powers
  of two in full the first time (8K, that is 8,192). Units are spelled out
  in prose (microseconds), abbreviated in tables.
- **No temporal or campaign marks.** The book describes what is known, not
  when it was found or which pass of work added it.
- **"We"** means the reader and the author working through an example
  together ("we follow one processor"). It never claims a discovery.

## 5. Chapter template

Each chapter is one HTML fragment, `docs/book/chapters/ID.html`, where `ID`
is the chapter's id in the outline. A fragment has no `<html>`, `<head>`,
`<body>` or `<h1>`: the build adds the page, the chapter title, the
navigation and the numbering. The parts, in order:

1. **Opening.** `<p class="lede">` first: what question the chapter answers
   and why it matters, in two to four sentences. The build places a small
   table of contents after it.
2. **Body.** Sections that each start with `<h2 id="...">`. Keep sections
   short; a section that runs past a few screens wants splitting. Every
   `h2` needs an `id` (lower case, words joined by hyphens) that is unique
   in the whole book. The ids the build makes all contain an underscore,
   which an author's id cannot, so the two never collide.
3. **In short.** `<section class="in-short">` with a `<ul>` of three to
   seven sentences a reader could remember. The build adds the heading.
4. **Where this comes from.** `<section class="sources">` last: a paragraph
   naming the main sources in words, and links into the manual. The build
   adds the heading and the numbered notes for every citation in the
   chapter.

The build checks this order.

## 6. How sure we are

Mirror the manual's *Inference:* and *Unknown:* labels with a class on a
paragraph or a span:

| Class | Use for | Shown as |
|---|---|---|
| `established` | a fact a source states directly, where a reader might otherwise doubt it | label "Established" |
| `inference` | a conclusion drawn from sources but stated by none; give the reasoning | label "Inference" |
| `unknown` | what is not known, and what would settle it | label "Unknown" |

Most text is established and carries no class. Use `<p class="inference">`
for a whole paragraph and `<span class="certainty inference">` inside a
sentence. The label is a word, so the colour is never the only cue.

```html
<p class="inference">The conclusion, in plain words <ref>KEY p. N</ref>.
The reasoning: what the sources show, and the step none of them takes.</p>

<p class="unknown">What is not known. What would settle it, where the
manual's open questions (<a data-manual="22"></a>) name a lead.</p>
```

- An inference names its sources and its reasoning, so a reader can judge
  the step. An unknown says what is missing and, where possible, what
  would settle it.
- Mark what the manual marks. Where the manual calls a statement an
  inference, so does the book; where the manual lists an open question,
  the book does not answer it. A new inference, or a fact the manual lacks,
  is raised for the manual as well (section 2), so the two stay in step.
- Hedging words ("probably", "seems") belong only inside a marked
  passage; an unmarked sentence is read as a sourced fact.

## 7. Markup reference

The build accepts ordinary HTML for text: paragraphs and headings below
the chapter title (`p`, `h2`, `h3`, `h4`), lists (`ul`, `ol`, `li`, `dl`,
`dt`, `dd`), tables (`table`, `caption`, `thead`, `tbody`, `tfoot`, `tr`,
`th`, `td`), blocks (`div`, `section`, `blockquote`, `pre`, `figure`,
`figcaption`) and inline elements (`strong`, `em`, `b`, `i`, `code`,
`var`, `sup`, `sub`, `small`, `span`, `br`, `a`, `dfn`, `ref`), with the
attributes `id`, `class`, `href`, `colspan`, `rowspan`, `title` and the
`data-` attributes this guide describes. The lists are `AUTHOR_ELEMENTS`,
`OUTPUT_ATTRIBUTES` and `BUILD_ATTRIBUTES` in the build script; anything
else is an error. Use the classes this guide names; `book.css` styles
them.

Write ASCII only: use entities such as `&rsquo;`, `&ldquo;`, `&rdquo;`,
`&ndash;`, `&times;`, `&minus;` and `&nbsp;`. The build knows the named
entities in `NAMED_ENTITIES` in the build script (also `&mdash;`,
`&hellip;`, `&sect;`, `&micro;`, `&le;`, `&ge;`, `&rarr;` and a few
more); write any other character as a numeric reference, such as
`&#8730;`. A numeric reference must name a character a page may hold: not
a control character (tab and newline aside), a noncharacter, a surrogate
or a number beyond Unicode.

Elements go where HTML expects them: a paragraph or heading holds only
text and inline elements (no `div`, list or figure inside a `p`), a list
holds only `li`, a table only its rows and caption, and a figure only its
one `figcaption`. A link holds no other link and no citation. "In short"
and "Where this comes from" sit at the top level of the chapter, not
inside another element. Every element is closed and attribute values are
in double quotes.

An `href` goes on an `a` and names a page of the book (`page.html#anchor`).
The build makes some elements itself: a `dfn`, a `ref`, a `figure`, a
term link, a cross-reference and the two closing sections. Do not give
these an `id`, `class`, `title` or `href`; the build gives them their own,
and a link to an `id` written on one is reported as leading nowhere. A
figure's `figcaption` is yours: an `id` on it reaches the page. A caption
needs words besides its citation, since the index of figures shows it
without the citation.

### 7.1 Terms

- **Define** a term once, where it is explained:
  `<dfn data-term="ID" data-gloss="One-sentence explanation.">text</dfn>`.
  The `ID` and the chapter must match the term introduction map in the
  outline. The gloss becomes the glossary entry and the hover text on
  every later link; write it as a complete, plain sentence.
- **Link** a later use: `<a data-term="ID">text</a>`. Linking is optional;
  the build checks plain mentions too. A term whose chapter is not
  written is shown as plain text, and becomes a link once that chapter
  defines it, so link earlier chapters' terms whether or not they exist.
- **Point ahead** knowingly: add `data-forward` to the element (a link, a
  span, a list item, a table row). Use it sparingly, where the text says
  that a later chapter explains.
- **Ordinary word, not the term**: add `data-plain` to the element when a
  word that is also a term is used in its everyday sense.
- Headings, `code`, `pre`, citations, term links and cross-references are
  not checked for mentions. Figure descriptions (`data-alt`), glosses
  (`data-gloss`) and tooltips (`title`) are: a reader meets them too.

The build reports a term used before its defining chapter, a term used
earlier in its own chapter than its definition, a link to an undefined
term, a term defined twice, and a written chapter that does not define a
term the map assigns to it. A mention is found as a word or as part of a
hyphenated word ("ECC-protected"), with its plural ("s"; "es" after s, x,
z, ch or sh; "carries" for "carry"), in any of the spellings in the map's
"Also matches" column, and
across inline markup (`great <em>double</em> gizmo`). A spelling with two
or more capital letters is matched only as written; any other in any
case, as at the start of a sentence. A plain mention too early is a
warning, as is a `<dfn>` whose text is none of the map's spellings; a term
link too early, a `<dfn>` in a chapter the map does not name, or a
missing definition is an error.

**Working with the term map.** The map in the outline decides what the
reader knows at each point of the book.

- Before writing, read the rows for your chapter (the terms you must
  define, each with a `<dfn>` before its first use in the chapter) and the
  rows for every earlier chapter (what the reader already knows, whether
  or not that chapter is written yet). A term whose row names a later
  chapter is unknown to your reader.
- When you need a later term, choose one of three ways. Say it in plain
  words instead. Or explain it here, move its row to your chapter, and
  make sure its old chapter, if written, links to your definition instead
  of defining it again. Or point ahead knowingly, saying where it is
  explained:

  ```html
  laid out in a pattern called a
  <span data-forward>hypercube</span>, which <a data-chapter="hypercube"></a>
  builds up from scratch
  ```

  `<a data-term="carry" data-forward>carries</a>` does the same with a
  link to the definition. Pointing ahead is for a word the reader can
  pass over; if the paragraph cannot be understood without the term,
  explain it here.
- A term you introduce that has no row gets one: the term as it reads in
  the text, an id (lower case letters, digits and hyphens), your chapter's
  id, and any other spellings to check for. Plurals are matched without
  being listed.
- Choose "Also matches" spellings with care. A spelling that is also an
  everyday word ("register", "field", "cycle", "page", "slice") makes the
  build warn wherever an earlier chapter uses that word in its ordinary
  sense; mark each such use `data-plain`, or reword it.
- Adding or moving a row can raise warnings in chapters other than yours.
  Build the whole book after every change to the map, and fix those
  warnings with the writer of that chapter; a row belongs to the chapter
  in its "Introduced in" column, and moving a term out of a chapter is
  agreed with whoever writes it.

### 7.2 Citations

`<ref>KEY p. N</ref>`, or several sources separated by semicolons:
`<ref>TS90 p. 91; HA88 p. 8</ref>`. The key comes first, the location
follows in any form the source needs (`p. 5`, `pp. 4-5`, `sheet 21`, a file
path), after a space or a comma. Keys come from the manual's References
section; a key that is not there is an error. A citation holds only text,
never a tag, so a file path is written plainly, not in `<code>`. Each
citation becomes a raised note number; the notes are listed under "Where
this comes from" and link to the references page.

- **Which page.** A PDF is cited by its PDF page: the page's position in
  the file, counting its first page as 1, not the number printed on the
  page. The two differ in most documents (CMIS PDF page 13 is printed
  page 8). Tools that read the documents may report both; the chipdocs
  tools call the PDF page `page` or `page_start` and the printed one
  `page_label`, and the book cites the first. A few sources are counted
  another way, stated in their entry in the manual's References: the
  sequencer schematics (`SEQSCH sheet 21`), the chip data sheets (pages of
  an extract), the board photographs (`VMEPH photo 1`) and the patents. A
  patent is cited by figure for what a drawing shows (`P105 figs. 3-6B`),
  by the numbered column of its printed text for what the text says
  (`P818 col. 11`, `P818 cols. 2, 11-12`), and by its front page for its
  title, inventors and dates (`P547, front page`).
- **Recovered software** is cited by its path in the archive the key
  names, as the manual does: `<ref>ARC611 sys/cmreg.h</ref>`; the
  microword definitions file has its own key and is cited by field,
  `<ref>rev-4-uwdefs, BR CNTL</ref>`.
- **Where.** Put the citation at the end of the sentence or clause it
  supports, before the full stop. A paragraph that follows one source
  through several steps may cite it once, at the point where the reader
  would check it.
- **Check the source, not just the manual.** A citation may be copied from
  the manual, but open the cited page and confirm that it says what your
  sentence says. If it does not, raise it (section 2).
- **Not sources.** The manual, its microcode companion, the research
  survey and the other files of this repository are not cited with
  `<ref>`; cite what they cite. Link the two manuals with `data-manual`
  and `data-microcode` (section 7.4), and name any other file in words.

### 7.3 Asides, examples, tables

- An aside, such as a refresher a reader may skip:
  `<div class="aside"><p class="aside-title">...</p> ... </div>`.
- A table of bits: `<table class="bits">`; mark the row label cells
  `class="label"`. Right-align numbers in other tables with
  `class="num"`. Every table has a `<caption>`.

### 7.4 Cross-references

Write an empty link and the build fills in the label:

- `<a data-fig="ID"></a>` gives "Figure 2.3";
- `<a data-chapter="ID"></a>` gives "Chapter 9" (a planned chapter links to
  its line in the contents), and `<a data-chapter="ID#ANCHOR"></a>` gives
  the same label and leads to an `id` written in that chapter, which
  must therefore be written;
- `<a data-manual="4.3"></a>` gives "manual &sect;4.3" and links to that
  section of the reference manual;
- `<a data-microcode="3.13"></a>` gives "microcode companion &sect;3.13" and
  links to that section of `docs/cm2-manual-microcode.md`.

The label names the section, so write no "section" or `&sect;` just before
such a link: `as <a data-manual="4.3"></a> shows`, not
`as section <a data-manual="4.3"></a> shows`. The build reports the
doubled word as an error.

Links into the manuals point at the markdown files, at the anchor GitHub
gives the section's heading. They are written only when the site is built
inside the repository's `build/` directory; elsewhere the label is shown
without a link, so no page spells out the host's directories.

A plain link, `<a href="glossary.html">` or `<a href="memory.html#ecc">`,
may only lead to a page of the site, and its anchor must be an `id`
written on that page; the build checks both.

### 7.5 Figures

Every figure is numbered by the build per chapter, has alternative text
that describes what it shows, and has a caption.

An own diagram:

```html
<figure data-fig="three-steps" data-svg="three-steps.svg"
 data-alt="What the diagram shows, for a reader who cannot see it.">
<figcaption>One sentence saying what to notice.</figcaption>
</figure>
```

A picture from a historical document (section 9):

```html
<figure data-fig="beta-table1" data-crop="BETA" data-page="5"
 data-box="0.10 0.078 0.66 0.23"
 data-alt="What the picture shows.">
<figcaption>What it is <ref>BETA p. 5</ref>.</figcaption>
</figure>
```

`data-page` is the PDF page, counted as in citations (section 7.2), or,
for a document whose pages are photographs, the photo number.
`data-box` is the crop as fractions of the page width and height: left,
top, right, bottom, measured from the top left corner. `data-dpi` (50 to
600, default 150) sets the resolution of a PDF crop; a photograph keeps
its own pixels and takes no `data-dpi`. A document caption ends with its
citation.

- `data-fig` is an id (lower case letters, digits and hyphens) unique in
  the whole book; refer to the figure with `<a data-fig="ID"></a>`.
- Write `data-alt` for a reader who cannot see the picture: what it shows
  and what to notice, in words the reader has met (the mention check reads
  it). The caption is one or two sentences; the alternative text may be
  longer.
- A figure is a block of its own, between paragraphs, never inside one.

## 8. Diagrams

Own diagrams are SVG files in `docs/book/figures/`, committed with the
book. They are the book's main illustrations. The directory holds only
`.svg` files; anything else in it (a picture, a subdirectory) is an error,
because pictures of documents are never committed to cm2's tree. Hidden
files, such as `.DS_Store`, are ignored.

- ASCII only; use numeric entities (`&#8217;`, `&#215;`) for typographic
  characters. Every file has one `<svg>` root, with no other `<svg>`
  inside it, a `viewBox` and `xmlns="http://www.w3.org/2000/svg"`.
- The build reads each diagram as XML reads it, accepts only well-formed
  XML, and accepts only a short list, taken from what the book's diagrams
  use:
  - elements: those in the build's `SVG_ELEMENTS` (shapes, text,
    markers and patterns);
  - attributes: those in `SVG_ATTRIBUTES` (geometry and plain
    presentation attributes), each value in the form the table gives it,
    in double quotes;
  - besides the one element tree, only comments and an XML declaration at
    the start (`version`, then optionally `encoding`, which must be UTF-8
    or US-ASCII, and `standalone`);
  - in text, references only to XML's own five entities (`&amp;`,
    `&lt;`, `&gt;`, `&quot;`, `&apos;`) or numeric ones, under the same
    rule as a chapter's (section 7); write a literal `&` as `&amp;`. The
    book's other named entities, such as `&nbsp;`, are HTML's, not XML's;
  - no control character other than tab, carriage return and newline,
    and no DEL.

  A comment may not hold `--`, or so end in `--->` (as XML requires),
  or start with `>` or
  `->`, which a browser reading the file as HTML would take as the end
  of the comment.

  So there are no scripts, `style` elements or attributes, event
  attributes, links (`href` in any spelling), images, gradients, document
  types, processing instructions or CDATA sections. A paint is `#rgb`,
  `#rrggbb`, `none` or `url(#id)`, and `url(#id)` is the only reference
  a diagram can make, to an element of the same file. No value form
  admits `&`, `\` or `"`, so an entity or a CSS escape cannot spell
  anything else. A diagram that passes can therefore run no script, use
  no style sheet and load nothing. The build copies each diagram as
  written, and does not copy one with a problem. A diagram that needs an
  element or attribute outside the lists needs the lists extended in the
  build script first.
- Width 780 units; height as needed. Font `Helvetica, Arial, sans-serif`,
  14 units for labels, 11 to 12 for notes; monospace for bit values.
- One visual vocabulary across the book:

  | Colour | Fill | Stroke | Used for |
  |---|---|---|---|
  | blue | `#dbe7f7` | `#2b6cb0` | the sequencer and what it sends |
  | orange | `#fff4e5` | `#c05621` | processors, ALUs, latches, results |
  | green | `#e6f4ea` | `#2f855a` | data in memory |
  | purple | `#e9e3f5` | `#6b4fa0` | flags; the Nexus |
  | grey | `#f1f4f8` | `#4a5568` | other chips and computers; arrows |

  Text is `#1f2933`, secondary text `#4a5260`. Colour is never the only
  cue: label what matters.
- A diagram's labels use only terms the reader has met at the point where
  the figure appears, or plain words.
- A diagram that shows numbers uses the same numbers as the text beside it,
  and is labelled synthetic in the text if the text is.
- Diagrams with many repeated cells may be produced by a small script; the
  committed SVG is what counts, and it must be readable as text.

## 9. Pictures from historical documents

Images of historical documents, patent drawings included, are rendered only
into the local build from the reader's own copies, and are never committed
to cm2's tree.

- `docs/book/sources.txt` names each file a figure may crop: its key, the
  SHA-256 of the copy the crop boxes were measured on, and its path in the
  local document store. A PDF is listed under its reference key (`TS90`).
  A document whose pages are separate photographs is listed one photograph
  per line, under the key, a colon and the photo number (`VMEPH:1`), with
  a path ending in `.jpg` or `.jpeg`. The build renders a crop only from a
  copy with the recorded hash, because another edition's pages may differ.
- The hash must also be the one the research survey records for that
  file; the build warns when the survey has none, and warns about a line
  no figure uses. A file is listed only while some figure crops it.
- The store's root is `.chipdocs/raw` in the repository by default; set
  `CM2_BOOK_DOCS` or pass `--docs DIR` to use another, or `--doc KEY=PATH`
  (`--doc VMEPH:1=PATH` for a photograph) to name a single copy. A
  separate checkout of the repository, such as a git worktree, has no
  `.chipdocs/`: pass `--docs` with the path of the main checkout's store.
- The build passes a PDF only to `pdfinfo` and `pdftoppm` (poppler), and a
  photograph only to `magick` (ImageMagick), each found in a directory on
  `PATH` (with Homebrew, its `bin` directory). It writes the image to
  `build/book/doc-figures/ID.png`. A photograph must be a plain JPEG file;
  anything else is refused, whatever its name.
- Without the copy, a matching hash or the tools, the figure is shown as a
  box that names the document, page and box and says how to render it;
  the rest of the book is unaffected. A missing copy is only a note, so
  `--strict` still passes: check the build's last line, "N of M document
  figures rendered".
- The box is a fraction of the page as a reader sees it: for a PDF, the
  page's crop box, which is what `pdftoppm -cropbox` renders; for a
  photograph, the picture after the camera's orientation is applied.

**Measuring a box.** The outline gives a first box for each planned crop;
one marked "tighten" or "full page" is a guess to refine.

1. Set `data-box="0 0 1 1"` and build. The whole page (or photograph) is
   now `build/book/doc-figures/ID.png`.
2. Open that image and read the pixel positions of the region's corners.
   Divide each x by the image's width and each y by its height, and round
   outward to two or three decimals.
3. Put the four fractions in `data-box`, build again, and look at the
   crop. It should hold the whole region with a small margin and cut no
   line of text in half. Repeat until it does.
4. Record the final box in the outline's figure list as well.

## 10. Adding things

**A term.** Add a row to the term introduction map in the outline: the term
as it reads in the text, its id, the chapter that explains it, and any
other spellings to check for. Then write the `<dfn>` in that chapter, before
the term's first use there. If the term is needed earlier, either explain
it earlier (and move its row) or reword the earlier passage (section 7.1).

**A figure.** Add it to the chapter's figure list in the outline. Draw the
SVG (section 8) or declare the crop and, if its file is not listed yet,
add the file to `sources.txt` (section 9). Then reference it with
`<a data-fig>` before or near where it appears.

**A source.** Cite only keys in the manual's References. A new document is
added to the manual's References first, with how its pages are counted,
and its SHA-256 to the research survey; if a figure crops it, add a line
to `sources.txt`. Both documents are maintained outside the book: raise
the addition rather than citing a key that is not there.

**A chapter.** Create `chapters/ID.html` for a chapter in the outline. The
build picks it up, numbers it and lists it in the contents as written; it
then requires that the chapter define every term the map assigns to it.
Appendices are written the same way and follow the same template.

## 11. Building and checking

Run the build from the repository root with Ruby 3.2 or later (macOS's
own `/usr/bin/ruby` is too old; the build says so and stops):

```sh
ruby tools/book/build-book.rb            # build into build/book/
ruby tools/book/build-book.rb --strict   # also fail on warnings
ruby tools/book/build-book.rb --no-render
ruby tools/book/build-book.rb --docs /path/to/.chipdocs/raw
```

The build checks the whole book every time. Each problem is a line
`FILE:LINE: error: ...`, `warning: ...` or `note: ...` (line 1 for a
problem with a whole file), and the last line counts the errors, the
warnings and the document figures rendered. An
error makes the exit status 1, as does a warning with `--strict`; the site
is written anyway, so the problem can be seen in place. A chapter whose
elements are not well nested is replaced by a page that says so until it
is fixed.

Open `build/book/index.html` in a browser; the site works from disk and
needs no network and no JavaScript. Without a browser at hand, a headless
one can take a picture of a page, for example:

```sh
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless \
  --window-size=1100,1600 --screenshot=/tmp/page.png \
  "file://$PWD/build/book/one-bit-processor.html"
```

`print.html` is the whole book on one page, for printing. Each build
writes the whole site into a new directory beside `build/book/` and then
puts it in place of the old one, so a page is never seen half written and
nothing of an earlier build, such as the page of a renamed chapter, is
left over. A build that fails or is stopped leaves the old site as it
was. The directory a killed build leaves behind (named after the output
directory, with `.new-` and 16 hex digits, and holding `.book-site`) is
deleted by a later build once it is an hour old; no other directory beside
the output directory is ever deleted.

Because the output directory is replaced whole, `-o` is strict: inside a
git checkout the site goes in a directory under that checkout's `build/`;
an existing directory is replaced only if an earlier build wrote it (it
holds the file `.book-site`); and the directory may not be a symbolic
link.

The page frame (head, navigation bar, footer) is made by the build;
`book.css` is the only styling input, and may not use `url()`, `@import`
or any URL (nothing with `//`), so the site loads nothing from elsewhere.
The script's header lists every option, input, output and exit status.
`ruby tools/book/test-build-book.rb` tests the build itself; run it after
changing the script.

Before handing a chapter over:

- the build shows no error, and no warning from your chapter or from the
  map rows you changed; report any other warning rather than working
  around it;
- every page and figure you touched has been looked at, the crops in
  `build/book/doc-figures/` included;
- every citation has been checked against the source page it names.

## 12. Writing a chapter, step by step

1. **Read** this guide, the chapter's entry in the outline (its question,
   what it needs, its sections, figures and main sources) and the rows of
   the term map up to and including your chapter. Read the two model
   chapters, `big-idea.html` and `one-bit-processor.html`, for voice and
   depth.
2. **Read the sources.** The outline's main sources say where to look,
   often by section; the manual sections on the same topic give the facts
   with their citations. Open each cited page yourself: the book cites
   pages, not sections (section 7.2).
3. **Plan the terms.** List the terms the chapter defines and the ones it
   only uses. Settle every term the chapter needs that the map gives to a
   later chapter: plain words, a moved row, or a look-ahead (section
   7.1).
4. **Write** `chapters/ID.html` in the template's order (section 5): the
   opening, the sections, "In short", "Where this comes from". Define each
   term with `<dfn>` where it is explained, cite as you go, and mark every
   inference and unknown (section 6). Make worked examples synthetic and
   label them (section 3).
5. **Add the figures** the outline plans, or better ones: own diagrams as
   SVG (section 8), document pictures as crops with measured boxes (section
   9). Update the outline's figure list to match what the chapter shows.
6. **Link** into the manual and its microcode companion for detail
   (`data-manual`, `data-microcode`) and to other chapters
   (`data-chapter`), especially where you point ahead.
7. **Build** with `--strict`, fix what it reports, look at the pages, and
   go through the checklist in section 11.
8. **Report** anything the sources and the manual state differently,
   any new inference or fact the manual lacks, and any change you made to
   the outline outside your chapter's entry and rows.

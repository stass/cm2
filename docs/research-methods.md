# Research methods

How cm2 examines the recovered Thinking Machines material: the rules that
apply to all of it, and the procedures for each kind of artifact. The facts
these procedures produced are in [cm2-manual.md](cm2-manual.md) and the
dated records in [research-survey.md](research-survey.md), and the
[evidence map](evidence-map.md) grades each fact by its sources. The research
helpers live in `research/`; they are tools for this work, not part of the
emulator build. The scripts among them are POSIX `sh` and Ruby, the Ruby
ones using only its standard library; the Ghidra scripts are Java, and
`febi-echo` and the guest test program are C. The Ruby scripts need Ruby 3.2
or later and refuse to run under an older one; Homebrew's Ruby comes first
on `PATH`, while macOS's `/usr/bin/ruby` (2.6) is too old. In the
commands below, `$CM2` is the cm2 checkout and `$HIST` the checkout of the
private historical repository beside it.

## 1. Rules

- **Recovered files are untrusted data.** Each download or extracted
  archive goes in its own new directory under `historical/`, the private
  repository that holds all historical material. Scripts live in
  `research/` or `historical/scripts/`, never inside a data directory, and
  take data paths as arguments. Ruby loads code only from its own load
  path, never from the script's or the current directory, and nothing adds a data directory to that path (no `-I`, and
  no `RUBYLIB` or `RUBYOPT` naming one), so nothing in the data directory
  can be loaded or executed.
- **Historical binaries never run on the host.** They are read as data
  (headers, symbol tables, strings) or analyzed statically. SPARC programs,
  SunOS itself and Sun boot PROMs run only inside an emulator: cm2, or QEMU
  for the full-system front end (design §10.3). Compiled Lisp (fasl) files
  are SPARC code too: never loaded on the host, and loaded into a Lisp only
  inside an emulator (a SunOS guest under QEMU, §4.2).
- **Derived artifacts stay in `historical/`.** OCR text, decompiler output,
  Ghidra outputs, disassembly listings and symbol dumps are kept there, and
  never elsewhere in cm2's tree (design §2.3). Each names its inputs and
  the tool that made it, in a header or a note beside it. Scratch work,
  Ghidra projects included, goes under `$TMPDIR` and is not kept.
- **Facts are written in our own words, with a citation.** A finding from
  static analysis is cited as `[ARC611 <path>, static analysis]`; identifiers
  and short phrases may be quoted. Decompiled code is read, not copied.
- **The symbol file stays the user's.** Nothing in cm2's tree pairs a Paris
  or macroinstruction dispatch code with the routine it runs (the dispatch
  cycle's codes 51 to 56 excepted); code and tests look codes up in the
  user's symbol file at run time. A dated research record may give a
  control-store word address beside a routine name where a finding is about
  that word, so a reader can check it with the disassembler. No record
  tabulates names against addresses, and code, tests, the manual and the
  book name routines without their addresses.
- **A research build that changes the cost model says so in its
  version.** A build made for a research run that changes a cost-model
  profile, a parameter, a tick or a rule switch, gives the changed
  profile a version number of 1000 or above and a name that differs
  from every ordinary version's, so the recordings it makes never name
  a version whose results they do not have (`design-timing.md` §6.11).
  The research record names the build, the cm2 commit it was made from
  and the change applied to it, and only that build replays the
  recordings: cm2's tree never holds a research version, so its builds
  refuse them as naming a version they lack. A run at another front-end
  instruction time changes no profile: it changes the launcher's
  machine entry, and its recordings hold the rate they were made at
  (`design-frontend.md` §§5.3, 5.7).

## 2. Documents

Scanned manuals are converted with Apple Vision's `RecognizeDocumentsRequest`
(image-only scans) or PDFKit (scans with a text layer). The comparison of
OCR methods that led to this choice is in research survey §1.1. A local chipdocs
index, where one is set up, gives section-level search over the same PDFs; its text
comes from Docling's OCR, so statements are checked against the
`RecognizeDocumentsRequest` text or the page image before they are cited.

Document-mode OCR garbled the letter-spaced program listing read in
research survey §24, and the scan's own text layer and the Internet
Archive's text read its handwritten pages poorly; the source-hunt record
(`historical/notes/source-hunt-2026-10-21.md`, section 9) chose line mode
for listings and schematic labels. Such scans are read with Vision's
line-mode `VNRecognizeTextRequest` instead, at the accurate level with
language correction off, on pages rendered in grey at 3 pixels per PDF
point; each recognised line keeps its position, and the
lines are ordered top to bottom and left to right. The tool is
`historical/scripts/ocrlines.swift`, run with paths given as arguments.
With the position prefix stripped, its output becomes the per-page text
layer that `chipdocs ingest --text-layer` substitutes for Docling's words
where they align. Each layer sits beside its PDF in `historical/sources/`
with a header that names the PDF, its SHA-256, the script's SHA-256 and
the command. A layer is used only where it reads better than the PDF's own
text, and a statement is still checked on the page image before it is
cited, since line-mode OCR also drops and alters characters (research
survey §24).

Page citations use PDF page numbers, not printed ones (manual, "Citation
conventions").

## 3. Archives

The Bitsavers ZIP archives are large; their central directories are read
with HTTP range requests, and individual members are fetched the same way,
without downloading whole archives. The listings and fetched members live in
`historical/zipdirs/` and `historical/archive/`.

## 4. The microcode image

The microcode image, the assembler that built it and the microword layout
are examined with these helpers in `research/`. Each reads its inputs as
untrusted data and ends a refused input with a one-line diagnostic and
exit status 2; status 3 is an internal error, which is a bug. The tests build their crafted inputs
at run time in a private temporary directory, from the format notes in
the tools' headers and the tracked field table, and bound every run in
time, output and memory. Run them after any change to the tools or the
table:

```sh
$CM2/research/test-lfasl.rb
$CM2/research/test-ucdecode.rb
$CM2/research/test-register-uses.rb
$CM2/research/test-iocensus.rb
```

The tools:

| Tool | Role |
|---|---|
| `csimage.rb` | measures the structure of a `paris-ucode.cs` image and relates it to its `.mis` symbol file |
| `iocensus.rb` | counts the I/O controls of one layout, the opcodes beside them, the loads of the I/O select and the READ words, from `ucdecode.rb show` over the whole layout; refuses a listing that does not cover each address once |
| `lfasl.rb` | reads Lucid Common Lisp 4.0.1 SPARC fasl files (`.sbin4`) as data: their objects, the calls their load-time forms make, and the microword field definitions |
| `register-uses.rb` | lists the routines of one layout that write a 2901 register, mask a FIFO word with it or read it otherwise, from a `cm2-dis -s` listing of the whole layout |
| `microword-fields.txt` | the microword field table: every field's position, width and codes in our own words, each with its source, plus the assembler's cycle-length rule and the entry points (data, read by `ucdecode.rb`) |
| `ucdecode.rb` | decodes microwords with a field table, checks plan gate G1's criteria on an image, and runs the wrong-layout controls |
| `test-lfasl.rb` | tests `lfasl.rb` on crafted fasl files: refusals, bounds on size, nesting, object counts and printed lines, the numbering prefixes and references, each object kind, and output that stays printable |
| `test-ucdecode.rb` | tests `ucdecode.rb` on crafted field tables, images and symbol files |
| `test-register-uses.rb` | tests `register-uses.rb` on synthetic listing lines: each kind of use, omitted fields, entry comments and the refusals |
| `test-iocensus.rb` | tests `iocensus.rb` on synthetic listings: each count, omitted fields, explanation lines kept out of the counts, and the refusals of misformed lines and incomplete listings |
| `test-support.rb` | the bounded runner the tests share (loaded by them, not run) |

### 4.1 Structure of the image

`csimage.rb` measures a `paris-ucode.cs` image and, given the matching
`.mis` symbol file, relates the two:

```sh
$CM2/research/csimage.rb IMAGE.cs SYMBOLS.mis
```

It reports the three parts of the image, the parity of the microword pool
under each grouping of halfwords and every phase, the two address maps and
the ranges where they differ, and from the symbol file the dispatch codes,
how many entries give the same addresses in both layouts, and the routines
that start in the differing ranges. Research survey §6 records its results
for the CMOST 6.1.1 image.

### 4.2 Lucid fasl files

The microcode assembler and its definitions survive as compiled Lucid
Common Lisp files. **A fasl is never loaded on the host.** Loading one
runs its load-time code, so, like any other historical SPARC code, a fasl
may be loaded into a Lisp only inside an emulator (a SunOS guest under
QEMU), on a throwaway disk overlay. `lfasl.rb` parses fasls as data and
runs nothing from them: it decodes the object stream with bounded,
checked reads. To recover the arguments of the calls a load-time form
makes, it follows the form's SPARC code over a straight-line subset
(register moves, constant loads, the calling sequence) and refuses any
form with branches or other transfers it does not model. Its header
documents the format from Lucid's own fasl loader, which survives in the
Lisp images of Sun Common Lisp 4.0.1 that TMC saved in `bands.sun4` on
CMSS 6.1 tape 2. The loader was read statically, never run: the header
cites the images by SHA-256 and each opcode by the loader's handler for
it, and marks the few points the loader does not settle as inferred from
the files. Lucid's source for the loader and the compiler's writer, from
the HP PA release of Lucid 4.0 (`historical/sources/lucid-fasl-src/`,
proprietary like the images), corroborates the formats; the images remain
the evidence, since the two machines' code vectors may differ.

```sh
$CM2/research/lfasl.rb objects FILE [-d]  # top-level items and constants
$CM2/research/lfasl.rb calls   FILE       # calls made by each form
$CM2/research/lfasl.rb fields  FILE [-d]  # microword field definitions
$CM2/research/lfasl.rb check   FILE...    # the reference numbering
```

`check` tests the reference numbering against the definitions. A
function's first header item is its name (the layout of a procedure in
the saved images), and a definition reads the symbol it defines first
and names it again in the function by a reference, so a numbering error
shows as a definition whose function names another object. `check`
prints a line for each file (ok, refused with the reader's diagnostic,
or the count of such definitions and the offset of the first) and a
summary line. It exits 1 if any definition fails, else 2 if the reader
refused a file. Its output holds no text from the files, only file
paths, counts and the reader's diagnostics. Run it over the whole
archive after any change to the reader, from the archive root so that
the paths are relative to it and name no host directory; the output can
then be recorded in tracked documents:

```sh
cd $HIST/archive &&
  find . -name '*.sbin4' -type f -print0 | LC_ALL=C sort -z |
  xargs -0 $CM2/research/lfasl.rb check
```

The latest corpus check record in the research survey holds the
results. Refused files make `check` exit 2 on the archive whatever else
happens, so its exit status alone cannot show a regression there:
compare its summary line, and the lines of the files, with that record,
which is the baseline. Through `xargs`
the status is not even `check`'s: macOS `xargs` exits 1 for any nonzero
status of the command it runs.

`fields` applies to `rev-4-uwdefs-ram`: it lists each field's name, first
bit, width, default and value list, and validates them. Every form that
names `DEFUC-FIELD-1` must make exactly one traced call to it, so no
definition is skipped silently; the last line gives the count of fields
and of the forms naming the function. The output of `objects` and `calls`
carries the file's strings, truncated to 60 characters, and `fields -d`
the documentation strings in full: all three are proprietary text, so keep
them under `historical/` (§1). Every printed value passes through one
function that replaces any byte outside printable ASCII and stops the
output at 64 MB. A file can refer to a shared list many times, so each
line has a budget of 64 KB that every character it prints is charged
against. A line passes the budget by at most its last atom and the
brackets left to close. Without `-d` that atom is short, as strings are
cut to 60 characters and names to 256; with `-d`, which prints strings
in full, a line can be as long as the budget and the longest string in
the file together. The reader also caps the objects of a file at 2^20
(about a million), counting numbering prefixes and references, and the
elements of a list it takes apart, such as a field's value list, at 64.
The loader demands that a top-level form give its code inline, never shared
or by a reference, so the code the tracer follows is never more than the
file. A form that Lucid evaluates at load time has no code to trace;
`calls` reports it as not traced. The reader refuses, with a diagnostic
naming the opcode, the few kinds the loader reads but no recovered fasl
uses (0x16, 0x48, 0x49, 0x4a and 0x4d), the opcodes the loader rejects,
and the few objects whose decoding the loader leaves unsettled, listed
in the header. It also refuses a file with a second group of objects
after the first group's trailer, which the loader would read but no
recovered fasl has, and a file with no group at all, which the loader
would load as nothing.

### 4.3 The field table and the decoder

`microword-fields.txt` restates the field definitions in our own words.
Its header describes the format: one `field` line per field with its
position, followed by its kind, meaning, citation and codes, and
directives for the documented reserved bits, constraints between fields,
the cycle-length rule, the root addresses and the dispatch entries. Each
field cites the fasl offset of its definition, so `lfasl.rb fields`
reproduces it. The table holds field names, bit positions and our own
descriptions, never documentation strings.

`ucdecode.rb` applies a table to an image:

```sh
$CM2/research/ucdecode.rb check    TABLE IMAGE.cs SYMBOLS.mis
$CM2/research/ucdecode.rb controls TABLE IMAGE.cs SYMBOLS.mis
$CM2/research/ucdecode.rb show     TABLE IMAGE.cs LAYOUT ADDR[-ADDR]...
```

`check` evaluates the five criteria of plan gate G1 on both control-store
layouts, each over the reachable words and over every mapped word, and
prints the measures and controls that show how much each criterion rules
out. `controls` repeats criteria 1-3 on seven bit-permuted wrong layouts
and says whether each is rejected, that is, fails at least one of them.
Both exit with status 1 when a criterion fails or a wrong layout is not
rejected. `show` decodes single addresses of one layout (`primary` or
`alternate`). The reader refuses a table in which any field or directive
lacks a citation of a declared source. On an Apple M3 Max with Ruby 4.0.7,
on the 1.8 MB 6.1.04 image, a run of `check` takes about 14 s and
`controls` about 22 s.
The tool states in its header the readings it makes that are inferences.
Research survey §13 records the results for the CMOST 6.1.04 image and the
CMSS 6.1 tape 2 build.

### 4.4 TMC's assembler as an oracle

TMC's microcode assembler, linker and image writers survive loaded in the
`lisp-paris` image of `bands.sun4`, so the questions "does this source
give this image?" and "does the assembler encode this field the way our
table says?" can be put to TMC's own tools. They run only as §4.2 allows,
inside the SunOS guest of §6 on a throwaway disk overlay, with the network
off. Archive files go into the guest on a CD image made on the host, and
results come back on a second raw disk that the guest writes with `tar`;
the host reads them as data.

Two kinds of question are asked this way:

- **Rebuilds.** The microcode file sets of a build description are loaded
  in its order, from source where it survives and from TMC's fasls where
  it does not, then patch files, then the image is linked and written.
  The result is compared byte for byte with a shipped image and module by
  module with the modules already in the Lisp image.
- **Round trips.** Words are decoded with `microword-fields.txt` into the
  assembler's per-word form, assembled in the guest and compared bit for
  bit with the words they came from. Because the table's fields cite TMC's
  own field definitions, agreement validates the transcription and the
  decoder, not the hardware meaning of any field.

The guest scripts, the host-side generators and comparers, and every
guest output stay in `historical/`: they carry TMC microcode and names.
Research survey §18 records the results, and
[microcode-provenance.md](microcode-provenance.md) tells, as one story,
where the microcode comes from and how the rebuild accounts for it.

## 5. Executables

The Thinking Machines tools are SunOS SPARC ZMAGIC a.out executables.

### 5.1 Reading them as data

`research/aout.rb` reads the header and symbol table without executing
anything:

```sh
$CM2/research/aout.rb header  FILE    # segments and entry point
$CM2/research/aout.rb stabs   FILE    # debugging-entry counts
$CM2/research/aout.rb symbols FILE OUT.syms
$CM2/research/aout.rb pic     FILE OUT.pic  # PIC fixups, see 5.3
$CM2/research/aout.rb got     FILE    # GOT range, see 5.3
strings -a FILE                        # string table
```

Output files are created exclusively; the script refuses to overwrite an
existing file. The symbol list and the PIC fixups begin with the input's
SHA-256, and the Ghidra scripts refuse a file written for a different
program.

### 5.2 Why Ghidra needs help

Ghidra (12.1.4 from Homebrew, running on Temurin OpenJDK 26) recognizes these files with
its "UNIX A.out" loader and the `sparc:BE:32:default` language, but its
output is unusable for two reasons:

1. **The load address is off by the header.** The loader maps the text
   segment from file offset 32. In SunOS ZMAGIC files the 32-byte header is
   part of the text segment: file offset 0 is address 0x2000. Every symbol
   therefore lands eight instructions into its function. The symptom is
   decompiled code full of `unaff_l7` and `unaff_fp`, with the function's
   own prologue missing.
2. **Position-independent code splits functions.** The tools are linked
   from code compiled with `-pic` (GOT offsets as 13-bit immediates) and
   `-PIC` (offsets built in a register with `sethi`/`or`, reaching beyond
   ±4 KiB). Each function computes its global offset table (GOT) pointer
   with `call .+8` followed by `sethi`, `or` and `add %o7`. Ghidra treats
   the `call` as a call to a new function at the next instruction,
   splitting the function, and cannot fold loads through `%l7` to the
   symbols they reference.

### 5.3 Recipe

The scripts are in `research/ghidra/`. They change only Ghidra's analysis
database, never the file being analyzed.

1. Write the symbol list and the PIC fixups:

   ```sh
   O=$HIST/ghidra
   mkdir -p $O
   $CM2/research/aout.rb symbols FILE $O/NAME.syms
   $CM2/research/aout.rb pic FILE $O/NAME.pic
   ```

   `pic` writes the GOT range and every PIC sequence. `aout.rb` is the only
   place that decides what a PIC sequence is: a `call .+8`, a `sethi` in its
   delay slot, then an `or` with a `%lo()` operand and the closing
   `add rd, %o7, rd`. Nothing in between may write the register or `%o7` or
   transfer control, except a non-annulled branch with the `add` in its
   delay slot. Most such sequences are GOT prologues; a few are switch
   statements computing the address of their jump table the same way, and
   are rewritten the same way.

   The GOT range comes from the linker's own record. Even these statically
   linked programs begin their data segment with the SunOS version-3
   dynamic-linking structures, the layout NetBSD's `link_aout.h` reproduces
   as `struct _dynamic` and `struct section_dispatch_table`. The dispatch
   table holds the GOT pointer (`sdt_got`, the address
   `__GLOBAL_OFFSET_TABLE_` names) and the start of the procedure linkage
   table (`sdt_plt`), which directly follows the GOT. The pointer need not
   be the GOT's start: code may also load entries below it (as in
   `coldboot-paris`), and those begin right after the dispatch table. That start is an inference, so `aout.rb`
   checks that every entry except GOT[0] (the address of `__DYNAMIC`, 0 in
   a static link) holds an address in the image. The script also checks the
   pointer against the symbol and against the value the prologues compute.
   `aout.rb got FILE` prints the range alone. Research survey §8 records
   the ranges of the three tools.

2. Import the file as a raw image at 0x2000 and run the two pre-analysis
   scripts:

   ```sh
   G=$(brew --prefix)/opt/ghidra/libexec/support/analyzeHeadless
   S=$CM2/research/ghidra
   P=$TMPDIR/cm2-research/ghidra
   mkdir -p $P
   $G $P NAME -import FILE -overwrite \
       -loader BinaryLoader -loader-baseAddr 0x2000 \
       -processor sparc:BE:32:default -cspec default \
       -scriptPath $S \
       -preScript SetupSunAout.java $O/NAME.syms \
       -preScript PatchSunPic.java $O/NAME.pic
   ```

   - `SetupSunAout.java` splits the raw image into text and data, drops the
     symbol table that follows the data in the file, adds the bss segment,
     sets permissions, and creates functions and labels from the symbol
     list.
   - `PatchSunPic.java` applies the fixups. It rewrites each PIC sequence
     into a constant load of the value it computes (`sethi`/`or`, with the
     later `or` and `add` replaced by `nop`), and makes the GOT a read-only
     block, so the decompiler folds GOT loads to the symbols the entries
     point at. It first checks that each site still holds the instructions
     `aout.rb` matched, and skips any that does not.

   The project lives under the per-user `$TMPDIR` and is not kept. Ghidra
   rejects project paths with an element that starts with a dot, so the
   project never goes under `.research` or another dot directory. The
   outputs of every step go under `historical/ghidra/` (`$O`).

3. Export decompiled functions from the analyzed project:

   ```sh
   $G $P NAME -process -noanalysis -readOnly -scriptPath $S \
       -postScript DecompileNamed.java $O/NAME-out.c FUNC...
   $G $P NAME -process -noanalysis -readOnly -scriptPath $S \
       -postScript CallersOf.java $O/NAME-callers.c FUNC...
   ```

   `DecompileNamed.java` writes the named functions (all functions when no
   name is given; leading underscores are ignored). `CallersOf.java` writes
   every function that calls each named one. Both refuse to overwrite an
   existing file. Decompiling every function of a tool into one file,
   kept under `historical/`, is convenient for searching.

The symbol tables also contain small jump stubs near the end of the text
segment that share their target's name; the decompiler shows them as
one-line functions that call the real one.

Two things stay imperfect. First, most switch statements in PIC code read
their jump table through `%o7` directly
(`call .+8; sethi 0, %g1; or %g1, ...; ld [%o7 + ...]`). That form is not a
PIC sequence `aout.rb` rewrites, so it still splits its function; a few
other `call .+8` sites only read their own address. Research survey §8
counts both. Second, Ghidra disassembles some literal data in the text
segment, which shows up as "Pcode error ... does not contain referenced
instruction" lines during import; these are harmless.

## 6. SunOS under QEMU

How to run SunOS 4.1.4 with the Thinking Machines driver in QEMU, and the
FEBI round-trip test on it; research survey §10 records what this found.
SunOS, Sun's PROM and every SPARC program run only inside QEMU (§1); the
host only reads and writes disk images and the console. The helpers are in
`research/qemu/`:

| Tool | Role |
|---|---|
| `run-sun4m.sh` | starts a sun4m guest in the background (the console as a telnet-mode Unix socket, the monitor on a private socket) or with `-i` on the terminal; a console log, no network, a fixed start date |
| `console.rb` | types into the console and waits for a pattern in the log |
| `monitor.rb` | sends monitor commands, or types text as key events |
| `prom-ttya.sh` | moves the SS-5 PROM's console from the emulated keyboard to the serial line |
| `install-sunos414.sh` | installs SunOS 4.1.4 on the SS-5 model unattended |
| `guest/install-cm.sh` | runs in the guest and builds the driver into a sun4m kernel |
| `guest/cmopen.c`, `guest/autotest.sh` | the guest side of the FEBI round-trip test |
| `febi-responder.rb` | the cm2 stand-in that answers forwarded FEBI accesses and logs them; with `-r`, a register model that lets a cold boot run until it waits for the sequencer |
| `test-febi-responder.rb` | checks `febi-responder.rb`'s replies in both modes against a stand-in for QEMU |
| `febi-echo.c` | a minimal C peer for the FEBI channel, for measuring the round trip without the Ruby responder |
| `nvramrc-600mp.sh` | the firmware NVRAM script that lets SunOS boot on the 600MP model |
| `run-febi-test.sh` | one hands-off run of the test on the 600MP model |
| `run-600mp.sh` | an interactive session on the 600MP model, on a persistent overlay |
| `febi-compare.rb` | compares the FEBI logs of two runs |

The 600MP model needs the `cm2-qemu` fork of QEMU, branch `master`
(GPL-2.0-or-later, kept apart from cm2 as design §10.3 requires). Its
`cm2/build.sh BUILDDIR PREFIX` configures the tree, builds
`qemu-system-sparc` and `qemu-img`, and installs them with the
firmware in a new directory, the cm2-qemu installation of
`design-frontend.md` §7.4; `run-sun4m.sh` uses that QEMU when `QEMU` names
the installation's `bin/qemu-system-sparc`.

The FEBI round-trip tools need the socket-channel build: QEMU built from
the patch set of commit a69cf87 of the archived patch-set repository,
cm2-qemu-patches (1008103 changed only its README). Research survey §11 and §12, and runs `ic6` and `nofebi` of §10,
used that build.

`febi-responder.rb` and `febi-echo.c` speak that build's FEBI channel:
QEMU listens on the socket chardev that the VME interface's `febi`
property names and sends one request per access. The `cm2-qemu` fork
has had no such property since commit dc0b458 of cm2-qemu-patches. Its `vme-remote` device forwards
the FEBI window in the vme-remote protocol (`design-frontend.md` §5.2)
over a socket character device, and the protocol's server is cm2
itself.

`run-febi-test.sh`, and `run-600mp.sh` with `-f` or `-r`, therefore check
for the property and stop with a message when `QEMU` lacks it;
`run-600mp.sh` without either option works with any build of the fork,
the installation's included. Both scripts use Homebrew's `qemu-img` unless
`QEMU_IMG` names another, such as the installation's `bin/qemu-img`. The
socket-channel build's `build.sh` takes no installation directory and
leaves QEMU in its build tree:

```sh
git -C CM2-QEMU-PATCHES worktree add SOCKETDIR a69cf87
SOCKETDIR/build.sh qemu-11.1.2.tar.xz BUILDDIR
export QEMU=BUILDDIR/build/qemu-system-sparc
```

### 6.1 Installing SunOS 4.1.4

Use the Internet Archive dump of the 4.1.4 CD; the WinWorld image is
damaged (research survey §10). With the SS-5 PROM image from research
survey §9:

```sh
research/qemu/install-sunos414.sh WORKDIR CDROM PROM
```

The script creates `WORKDIR/sd3.qcow2`, starts the SS-5 model and types,
in order (Return after each answer unless noted):

1. at the PROM, `boot cdrom`; at the CD's two menus, `1` and `1`, which
   start `format`;
2. in `format`: `type`, `13` (the `SUN2.1G` entry), `label`, `y`, `quit`;
   the installer then copies the miniroot to swap, and at the menu that
   follows, `1` reboots into it;
3. at the miniroot shell, `suninstall`, then `1`, `4`, `vt100` and `n`;
   two Returns move the cursor to `Full_install` and `x` (no Return)
   selects it; `y` confirms, and `y` reboots when the extraction is done;
4. at the PROM, `boot disk`; at the first-boot questions, `2`, Return, the
   host name `cmfe`, seven Returns to move the cursor to Greenwich Mean
   Time, `x` twice (no Return), `1` to accept the current time, `2` (not on
   a network), `y` and Return to confirm, Return for an empty root
   password, `n` and Return for no user account;
5. at `login:`, `root`, then `sync; sync; halt`.

The PROM reads the emulated keyboard, not the serial console, until
`prom-ttya.sh` sets `input-device` to `ttya`. Two more console details
matter (research survey §10): after `suninstall` exits, the tty no longer
maps carriage return to newline, so lines go out with `CONSOLE_LF=1`; and
the tty accepts at most 256 characters per line.

### 6.2 Moving files in and building the kernel

A guest has no network. Files go in on a CD image: put them in a tar
archive in an empty directory, make an ISO 9660 image of it on the host
(`hdiutil makehybrid -iso -iso-volume-name NAME -o IMAGE DIR`), attach it
as `CDROM` to `run-sun4m.sh`, or swap it into a running guest that was
started with a CD (`monitor.rb SOCK "change cdrom IMAGE raw read-only"`,
one quoted monitor command), and in the guest
`mount -t hsfs -o ro /dev/sr0 /mnt`. For
the driver the archive holds the files `guest/install-cm.sh` lists; the
merged `conf.c` is derived from Sun's and the driver's `conf.c` and stays
in `historical/`. In the unpacked directory, as root, run
`sh ./install-cm.sh`; the kernel is `/sys/sun4m/CMFE/vmunix`. Install it as
`/vmunix`, keeping the stock kernel under another name, and run
`cd /dev; sh MAKEDEV.cm cm0`.

For the round-trip test, bring `guest/cmopen.c` and `guest/autotest.sh` in
the same way, build the program with `cc -o /etc/cmopen cmopen.c`, install
the script as `/etc/cmfe-autotest`, and append the three lines quoted in
its header to `/etc/rc.local`. Every boot of that disk then runs the test
and powers off.

### 6.3 Booting the 600MP model

The 600MP model boots the same disk through a qcow2 overlay
(`qemu-img create -f qcow2 -b BASE -F qcow2 OVERLAY`; the backing path is
stored as given, so give it absolute). QEMU's OpenBIOS has neither the
`vme` node SunOS needs nor a `disk` alias. The NVRAM script in
`nvramrc-600mp.sh` adds both, so the machine boots by itself.
`run-febi-test.sh` runs the test once, hands-off, on the socket-channel
build (`SOCKET-QEMU`, its `qemu-system-sparc`; see §6):

```sh
QEMU=SOCKET-QEMU research/qemu/run-febi-test.sh WORKDIR RUNDIR \
    -icount shift=4,sleep=off,align=off
research/qemu/febi-compare.rb RUNDIR1/febi.log RUNDIR2/febi.log
```

To measure the round trip without the Ruby responder, build the C peer
(`clang -std=c17 -O2 -o febi-echo research/qemu/febi-echo.c`) and name it
in `FEBI_PEER`.

`run-600mp.sh` starts an interactive session with the console on the
terminal. The session directory keeps an overlay on the base disk from one
session to the next, so the base disk stays unchanged. `INSTALL` is the
cm2-qemu installation:

```sh
QEMU=INSTALL/bin/qemu-system-sparc \
    research/qemu/run-600mp.sh -s WORKDIR SESSIONDIR   # single-user root shell
export QEMU=SOCKET-QEMU
research/qemu/run-600mp.sh -f WORKDIR SESSIONDIR   # multi-user, FEBI attached
research/qemu/run-600mp.sh -r WORKDIR SESSIONDIR   # as -f, registers modeled
```

On the test disk `rc.local` runs the test and powers off at the end of a
multi-user boot. Turn that off once per session: boot it with `-s`, type
`mv /etc/cmfe-autotest /etc/cmfe-autotest.off; sync; halt`, then start it
again with `-f` and log in as root, with no password. Without `-f` every
FEBI access times out and the driver attaches no unit (research survey
§10). That is enough for work that does not touch the device, but do not
run `/etc/cmopen` in such a session: its `mmap` then panics the kernel.
With `-r` the responder keeps the registers' values and a control store
(its header gives the rules), so a guest with the CM runtime installed can
run `cmattach` through the microcode download until the cold boot waits
for the sequencer (research survey §11). `halt` powers the machine off and
ends the session; Ctrl-A x quits QEMU at once. Further QEMU arguments
follow `--`.

To work at the firmware prompt, stop auto-boot (a later `-prom-env`
overrides the script's):

```sh
research/qemu/run-600mp.sh -f WORKDIR SESSIONDIR -- -prom-env 'auto-boot?=false'
```

and type at OpenBIOS's `0 >` prompt, for example `boot disk`, or `boot
disk` followed by the name of another kernel (the firmware cuts lines at
about 80 characters). A kernel other than `vmunix` asks for the root file
system type and device and the swap type and device: answer `4.2`, `sd0a`,
`spec`, `sd0b`.

### 6.4 Working at the guest console

- The console shell is `csh`. Start `exec sh` before typing loops or
  here-documents.
- `/usr/bin/awk` is the old awk, without `-v`. `nawk` exists but also
  lacks `-v` (assign `name=value` after the program) and wants `;` between
  pattern-action pairs on one line. `sh` has no `printf`; use `echo` or a
  subshell of `echo`s.
- To name a kernel address, `nm -n /vmunix` and pick the last text symbol
  at or below it; `echo "_func,40?ia" | adb /vmunix` disassembles.
- `halt` powers the 600MP model off, and QEMU exits. Wait for it before
  touching the disk; quitting QEMU earlier leaves the file systems
  unclean, and the next boot's `fsck` repairs and reboots.
- Do not send a BREAK (`console.rb break`) to the 600MP console; research
  survey §10 records what it did.

# Microword design

The CM-2 sequencer executes 128-bit microwords. This document specifies
how cm2 reads them and what it makes of them:

- the field table that describes the format, and a C generator that turns
  the table into the decoder, the field metadata and the cycle bundle's
  types;
- the decoded form the control store keeps beside each raw word, and what
  happens when a word holds something the sources do not define;
- how each sequencer forms its section's part of the bundle from its
  microword and its datapath;
- the parsers for the two recovered files that carry microcode, the `.cs`
  control-store image and the `.mis` symbol file;
- the microcode listing of `cm2-dis`.

The key idea is that the format exists in one place,
`research/microword-fields.txt`, which cites every field to its evidence.
Two readers take it: the research tool that checked it against the
recovered images, and the generator, which emits every piece of C that
depends on a bit position, a width, an overlay condition or a code value.
Hand-written code reaches fields and codes only through generated names. A
change to the table therefore either regenerates every dependent piece
consistently or fails the build or `make check`.

Decisions every reader must know:

- **One table, two readers.** `research/microword-fields.txt` is the
  format. `research/ucdecode.rb` reads it to check images;
  `tools/gen/microword-gen` reads it to generate C. No hand-written C
  states a field's position, width, overlay condition or code value
  (section 5.2, invariant I1).
- **A field is present where the hardware gives its bits that meaning.** A
  field's `when` condition names the literal formats (LIT-VERT values) in
  which the hardware uses its bits for that purpose. The branch-address
  bus, the sequencer's counter and INSTR<11:4> take their literal bits in
  every format, so NA-SF, COUNT-SF and ALU-SF have no condition; these are
  labelled inferences with evidence. The cube and I/O controls keep their
  documented formats: the documentation makes them NOP where other fields
  use their bits, and a format-6 word that sets those bits is undefined.
  The FP and D-bus literal fields keep their formats too (section 5.2).
- **Decoding is total.** Every 128-bit word decodes. A field absent under
  the word's LIT-VERT decodes to zero. An undefined code, a set reserved
  bit or a broken constraint marks the word, which raises a modeled stop
  if it is executed; even parity marks it for the sequencer's parity-error
  condition (sections 6.2, 6.3). The research tool prints the same faults
  in the same words, so the differential test compares them (section
  11.4).
- **Generated C is committed and checked.** `make generate` rewrites the
  generated files; `make check` fails when they differ from a fresh
  generation (section 7.1; decision D23 in design §15).
- **The bundle has the shape `design-array.md` §5.1 fixes.** `member` lines
  in the table generate `cm2_cycle_fields_t` with its fourteen members,
  `cm2_section_record_t` with the cycle fields, the chip select and the
  three masks only the inference recorders read,
  `cm2_cycle_fields_equal()`, which compares member by member, and
  `cm2_cycle_fields_hash()`, which mixes every member into a 32-bit
  hash for the array's decode memo (`design-array.md` §6.18). A timing
  record per section carries the fields only the cost model reads
  (section 5.5).
- **Formation is generated from the member list.** One generated function
  forms a section's record from that sequencer's decoded word and
  datapath view. Members copied from a field come from the decoded word,
  so a literal field absent under the word's LIT-VERT is zero by
  construction; members copied from the view come from the sequencer,
  which computes them for its own next state; every other member comes
  from one hand-written hook, which the compiler and the linker hold to
  the member list (section 6.5, invariant I6).
- **The producer marks; the executor records.** Formation records no
  inference. Every inference a record rests on travels in it, outside
  the cycle fields, and is recorded when the array executes the bundle,
  so a bundle a stop discards records nothing and run-ahead gives the
  record lockstep gives. A reading of the word that a reader can tell
  apart travels with the value as a *provenance* bit, for MADDR, chip
  select, the I/O select and the odd flip-flop that the word itself
  loads and for an ALU
  byte taken from the literal in LIT-32 or FP-NULL. The reader of each
  value records the inference when its result uses the value: on the
  array side the step driver, from declarations it already relies on,
  and for chip select the one function that records the selection's
  outcome. An inference whose use the word itself implies travels as a
  mark the step driver records with the bundle: an *inferred* bit, which
  formation sets where its own condition already marks a dependent
  result, or a bit of `seq_marks`, which the sequencer sets where its
  execution of the word applies a reading (`design-sequencer.md` §6.13).
  A mark says what the word did, not who reads the value, so no list of
  consumers enters formation (section 6.5; decision D7 in design §15).
- **Zero is idle.** Every member's sense makes 0 its idle value; STALL,
  asserted in every format but one, is carried as its complement
  `fp_dynamic`, and each mark bit names a contested reading or an
  applied inference, so 0 marks none. Zeroed bundle entries and a test
  program's unnamed fields are idle by construction (section 5.5).
- **A record holds what the output registers capture.** Each member that
  carries a machine value is the value the sequencer's output registers
  capture at the end of the word's cycle: MADDR, chip select and the I/O
  select after the word's own loads, INSTR from the word's fields with
  the word's own Y
  bus and the odd flip-flop as it stands during the word. The three
  masks carry no machine value: they say what the word did (section
  6.5).
- **Assembler rules are not machine rules.** The decoder applies neither
  the cycle-length rule nor the assembler's forcing of BOUND-CHK and
  REF-CNTL; the linker-built dispatch-table words decode like any other
  word (section 5.2).
- **Names and codes meet only at run time.** The symbol file supplies
  routine names and dispatch codes when it is read. Nothing in cm2's tree
  pairs a routine name with a dispatch or macroinstruction code, and
  listings of recovered microcode are kept in `historical/` (sections 7.7,
  10.4).

## 1. Context

### 1.1 The problem

The sequencer's control store holds 65,536 microwords of 128 bits
(companion §2.4). Each word drives the 2910-compatible sequencer chip, the
two 2901-style ALU slices, the D and Y buses, MADDR and the bounds
checkers, the scratch RAM, the FIFOs, and the lines toward the array: the
nanoinstruction, the CM and SPRINT opcodes, the FP instruction and its
strobes, the write enables, the cube and I/O controls (companion §2.12).
The format is recovered (plan gate G1; research survey §13), TMC's own
assembler encodes every field of it the way the table does (research
survey §18.4), and it is written down as `research/microword-fields.txt`.
cm2 needs the format in C: to execute words, to form the bundle the array
consumes, to explain words the sources do not define, and to list
recovered microcode for study.

Three things make this more than a transcription:

- The literal field, bits 32-63, is divided by the three-bit selector
  LIT-VERT into overlays. Which bits mean what under which selector is a
  question about the hardware that the assembler's documentation answers
  only for the assembler (section 5.2).
- The bundle is not the microword. Some array-facing values are formed
  from the sequencer's datapath (INSTR XORed with the Y bus, MADDR, chip
  select), and the sequencers of a ganged partition form different values
  in the same word (`design-array.md` §5.1).
- The inputs are untrusted. Images and symbol files come from user paths,
  and guests write control-store words through the FEBI (design §2.4).

### 1.2 Where it sits

```text
                 research/microword-fields.txt
                  |                         |
       research/ucdecode.rb        tools/gen/microword-gen
       (image checks, show)                 |
                                            v
                         generated C: decoder, metadata, bundle types,
                         formation skeleton
                                            |
   paris-ucode.cs -> image parser -> control store (design-sequencer.md):
                                     raw word + decoded word
                                            |
                         sequencer executes; datapath view per section
                                            |
                         formation -> cm2_bundle_t -> array side
                                      (design-array.md), cost model
                                      (design-timing.md)
   paris-ucode.mis -> symbol parser -> cm2-dis, tests, stop messages
```

| design.md | Refined here |
|---|---|
| §2.1 generated C | sections 5.8, 7.1 |
| §1.3 machine identity | section 7.6 |
| §2.4 untrusted input and guest actions | section 10 |
| §4.1 the bundle, generated from the field table | sections 5.5, 6.5, 7.4 |
| §8.2 control store and decoding | sections 5.2, 5.3, 6.2 to 6.4 |
| §12.1 the predecoded control store as a fast path | section 6.4 |

The neighbors: `design-array.md` consumes the section records and states
the obligations of their producer (§5.1, §7.3); `design-sequencer.md` owns
the control store's storage and write funnel, the interpreter, the
datapath, traps and run-ahead, and calls the decoder and the formation;
`design-timing.md` reads the timing records; `design-febi.md` owns the
registers through which the host writes control-store words.

### 1.3 Terms

- **Microword, raw word.** The 128 bits of one control-store word, held as
  four 32-bit words; bit b is bit (b mod 32) of word (b div 32) [S-ASM,
  S-WRITER in the table; manual §15.2].
- **Field.** A named bit range of the microword, with a kind (enum,
  number, spare or parity), a meaning and its sources. A **subfield** lies
  inside another field, as INSTR-0 lies inside FLAG.
- **Literal format.** The value of LIT-VERT, bits 64-66, which divides the
  literal into **overlays**: 0 LIT-32, 1 LIT-20, 2 LIT-16, 3 NA, 4
  FP-STATIC, 5 FP-DYNAMIC, 6 FP-NULL; 7 is undefined (companion §3.6). A
  field whose presence depends on a field's value names that field as its
  **selector**; LIT-VERT is the only one.
- **Present, absent.** A field is present in a word when its condition
  holds, or always when it has none; otherwise it is absent.
- **Decoded word.** `microword_t`: one member per field, each zero-extended
  from its bits, zero for an absent field, and the word's faults.
- **Fault.** Something in a word that the sources do not define: an
  **undefined code** (an enum field holding a value with no code), a
  **reserved bit** set (a bit a `zero` rule of the table names: one the
  documentation reserves, or one it gives no meaning in that format), a
  **broken constraint** (a `requires` rule), or **even parity**.
- **Layout, map, pool, image.** A `.cs` image holds a **pool** of
  microwords and two **maps** from the 65,536 addresses to pool words: the
  **primary layout**, built for the WTL3132 and loaded on machines without
  a WTL3164, and the **alternate layout**, built for the WTL3164 (manual
  §15.2).
- **Symbol file.** The `.mis` file: one entry per routine, with its
  dispatch code and its addresses in each layout (manual §15.3).
- **Bundle, section record, cycle fields, timing record.** The cycle
  bundle carries, for each section the bundle clocks, a **section
  record** (the array-facing values: the **cycle fields**, the chip
  select, and the three masks `provenance`, `inferred` and `seq_marks`
  that only the inference recorders read) and a **timing record** (the
  values only the cost model reads), and the mask **`clocked`** of the
  sections it clocks (`design-partitions.md` §5.5).
- **Member.** One value of a section record or a timing record, declared
  by a `member` line of the table. A **copied** member is one field's
  value; a **view** member is the datapath view's value of the same name;
  a **formed** member is computed by a hand-written **hook** from the
  fields and the view members its `member` line names.
- **Formation.** Computing a section record and a timing record from one
  sequencer's decoded word and **datapath view** (`microword_datapath_t`).
- **Contested reading, provenance, inferred, sequencer marks.** A value
  of a record rests on a *contested reading* when a labelled inference
  decides it and the competing reading would give another value: MADDR
  after the word's own load rather than before it, for example. A
  section record's **provenance** marks, one bit each, the values that
  can rest on one, those the issuing word loaded and an ALU byte it took
  from the literal in LIT-32 or FP-NULL, so that a value's reader can
  record the inference when its result uses the value. The record's
  **inferred** mask names, one bit each, the inferences whose use the
  word itself implies, as formation finds them, and its **`seq_marks`**
  mask the readings the sequencer's execution of the word rests on
  (`design-sequencer.md` §6.13); the array records both when it
  executes the bundle (section 6.5). No mask is a hardware value, so
  none is a cycle field.
- **Generator, generated files.** `tools/gen/microword-gen` and the five
  files it writes from the table (section 5.8).

### 1.4 What it builds on

- The field table and its research reader: `research/microword-fields.txt`
  and `research/ucdecode.rb` (its reader, `TableReader`, at
  `research/ucdecode.rb:365`; the description and fault comment of a word,
  `:1068-1161`; and its `show` command, `:1997-2016`), with
  `research/test-ucdecode.rb`.
- `cm2_input_load()`, which reads a file once, identifies those bytes by
  SHA-256 against the known-file table and hands the same bytes to the
  caller, marking a file the table does not hold as unknown
  (`include/cm2/assets.h:96-121`); `cm2_input_unknown_warning()`
  (`:126-135`) and `cm2_input_check_config()` (`:137-145`); the table's
  entries for the two CM-2
  images and their symbol files (`src/core/assets.c:43-116`).
- The status and error interface and `cm2_quote()` for untrusted text in
  diagnostics (`include/cm2/error.h:27-38`, `:88`).
- The resource budget, to which the sequencer charges the control store
  and its decoded copy (`include/cm2/budget.h:52-65`).
- The fast-path registry and the harness that runs every test under every
  fast-path set (`include/cm2/fastpath.h:37-76`).
- The inference registry (`design-array.md` §7.4).
- SHA-256 (`include/cm2/sha256.h:27-33`).
- The configuration model, which accepts only the CM-2 and the rev-4
  microcontroller (`src/core/config.c:24-29`, `:64-67`).
- The flag letters of `cm2-assets` (`tools/cm2-assets.c:118-142`) and the
  build's globs over `src/*/*.c`, `tools/*.c`, `tests/test_*.c`,
  `tests/tools/*.sh` and `tests/fuzz/fuzz_*.c` (`Makefile:106-139`).

### 1.5 Scope

This document covers the field table's format and meaning, the generator
and what it emits, the decoded word and its faults, the bundle's types,
formation, the `.cs` and `.mis` parsers, layout selection and the layout
digest, and the microcode listing of `cm2-dis`, with their tests. It does
not cover the control store's storage and write funnel, the interpreter,
the datapath, traps or run-ahead (`design-sequencer.md`), the cost model
(`design-timing.md`), the FEBI's control-store registers
(`design-febi.md`), or what the array does with a record
(`design-array.md`).

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| F1 | Every piece of C that depends on the microword format is generated from the field table: the decoded word and its decoder, the field and code names, the fault tables, the field and member metadata, the CLK-CNTL tick table, the bundle's member types, `cm2_cycle_fields_equal()`, `cm2_cycle_fields_hash()`, `cm2_section_record_equal()`, `cm2_timing_record_equal()` and the formation skeleton. |
| F2 | Every 128-bit word decodes: each present field to its value, each absent field to zero, with the word's faults. |
| F3 | The bundle's types are those of `design-array.md` §5.1: `cm2_cycle_fields_t` with its fourteen members, names and types; `cm2_section_record_t` holding `fields`, `chip_select`, `provenance`, `inferred` and `seq_marks`; `cm2_cycle_fields_equal()` comparing member by member; `cm2_cycle_fields_hash()` mixing every member, so two sets of fields that compare equal hash alike. A timing record per section and `cm2_bundle_t` complete it. |
| F4 | Formation gives one section record and one timing record per section, from that section's sequencer alone, meeting the producer obligations of `design-array.md` §5.1. Every inference a record rests on is marked in it, never recorded by formation: in its inferred mask where the word's own condition marks a result that depends on it, and in its `seq_marks` where the sequencer applied the reading, so that the array records it when the bundle executes, and otherwise in its provenance, so that the value's reader records it when a result uses the value. |
| F5 | The `.cs` parser validates an image and gives the word at any address of either layout; the layout follows the configured FPU; a layout's contents have a digest. |
| F6 | The `.mis` parser gives each routine's name, dispatch code and addresses, by index, by name and by address. |
| F7 | `cm2-dis` lists a layout of an image in the research tool's `show` format, fault comments included, adds comment lines that name the routines of a symbol file, and prints each layout's digest. |
| F8 | A faulted word has a text explanation naming each fault, in the words the research tool's `show` uses. |
| F9 | The assembler's rules are not applied: the cycle-length rule, the BOUND-CHK and REF-CNTL forcing. The assembler's composite fields (WORD0-WORD3, DP-I) are not table fields. Linker-built words decode like any other. |
| F10 | Tests and tools can set a field of a raw word by its generated name and give the word odd parity. |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| N1 | Generated C is readable, ASCII-only and follows the style guide. It has no variable shift (selector tests are comparisons, and every table indexed by a field value has an entry for each value the field can hold, checked by `_Static_assert`), keeps every value zero-extended above its width, and uses unsigned arithmetic only. |
| N2 | Every parse of untrusted input is bounded in size, count and work, recurses on nothing the input controls, and refuses bad input with a one-line diagnostic. |
| N3 | Decoding takes at most 0.2 µs per word and formation at most 20 ns per section on the primary host; parsing an image takes at most 10 ms (budgets; section 12). |
| N4 | The decoded copy costs at most 128 bytes per control-store word (section 12). |
| N5 | Portable C17 with no platform API; byte order is explicit wherever a file is read. |
| N6 | The predecoded control store is a registered fast path with an off switch (design §12.1). |
| N7 | Every parser has a fuzz target, and the suite runs under ASan and UBSan. |
| N8 | Images and symbol files are identified by SHA-256, and the layout follows the configured FPU; an unknown file, or a known one that contradicts the configuration or its partner, draws a warning naming the file's SHA-256 and the contradiction, and is refused under the strict switch. |

### 2.3 Non-goals

- Assembling microcode or writing `.cs` files.
- Parsing `trap-table.traps`, `paris-64-ucode.s` and IMP libraries, the
  other microcode files of `src/load/` (design §3): nothing in this
  design reads them.
- Microwords of the CM-200 and the CM-2a. The configuration refuses those
  models (`src/core/config.c:24-29`), and the table describes the CM-2's
  rev-4 microcontroller only.
- Static analysis of microcode (reachability, the G1 criteria) in C. That
  is the research tool's job.
- The meaning of fields beyond what formation needs: that belongs to the
  sequencer and the array.
- Native microcode routines (design §8.3, D4).

## 3. Design overview

### 3.1 The core idea

The field table is the format. Its research reader already checks it
against the recovered images; a second reader, in the C generator, turns
the same text into code. The generator is the only author of anything that
depends on a bit position, a width, a selector condition or a code value,
so hand-written code cannot disagree with the table: it names fields as
members of the decoded word and codes as generated constants, and a
renamed or removed field or code breaks its compilation.

A decoded word is a pure function of its raw word. The control store keeps
both, written together by one function, and executes the decoded copy.
Decoding cannot fail: a word the sources do not define decodes with faults,
and the sequencer turns the faults into a modeled stop or the parity-error
condition when the word executes.

The bundle's section records are declared in the table, one `member` line
per value, and the generator emits both their types and the function that
fills them. A member is copied from a field of the decoded word, copied
from the sequencer's datapath view, or computed by a hand-written hook
from the fields and view members its line names, which the generator
passes it in a structure holding nothing else. The list of members
therefore cannot diverge from the function that fills them, and the
hooks cannot drift from the list without a compile or link error.

Some values rest on labelled inferences, and only a value's reader knows
whether a result uses the value. A record therefore carries its
provenance: one bit for each value that may rest on a contested reading
of the issuing word. The reader of the value records the inference when
it uses the value. Where the word's own condition already marks a result
that depends on an inference, the record names the inference in its
inferred mask instead, and the sequencer names each reading its
execution of the word applied in `seq_marks`. The three masks sit
outside the cycle fields, since none is a hardware value, and all are
recorded when the array executes the bundle, never when the sequencer
forms it, so what a run records does not depend on how far the
sequencer runs ahead.

### 3.2 Diagram

```text
  research/microword-fields.txt -----------> research/ucdecode.rb
           |                                 (G1 checks, show)
           | tools/gen/microword-gen:
           | make generate writes, make check compares
           v
  +------------------------------------------------------------------+
  | include/cm2/bundle_gen.h   cycle fields, records, timing record, |
  |                            equality, member metadata             |
  | src/seq/microword_gen      microword_t, names, decoder, faults,  |
  |                            field metadata, CLK-CNTL ticks        |
  | src/seq/microword_form_gen microword_form(), hook prototypes     |
  +------------------------------------------------------------------+
           |                          |                         |
           v                          v                         v
  control store: raw word     microword_form() with     array side and
  + microword_decode() copy   the hooks of              cost model read
  (design-sequencer.md)       src/seq/microword_form.c  cm2_bundle_t

  paris-ucode.cs  --cm2_input_load--> cm2_cs_image_parse --> word per
                        address --> control-store write funnel
  paris-ucode.mis --cm2_input_load--> cm2_symbols_parse --> names for
                        cm2-dis, tests, stop messages
```

### 3.3 Data flow

1. **Build.** `make generate` runs the generator over the table and
   rewrites the five generated files; they are committed. `make check`
   regenerates into a scratch directory and compares.
2. **Load.** `cm2-emu boot` reads the image with `cm2_input_load()`, which
   identifies it; checks it against the configuration; parses it; picks
   the layout for the configured FPU; and writes each address's word, or
   zeros for an unused address, through the FEBI's control-store
   registers as `coldboot-paris` does (design §9.3). The FEBI model hands
   each word to the control store's write funnel, which decodes it
   (`design-sequencer.md`).
3. **Host writes.** A control-store write from the FEBI goes through the
   same funnel.
4. **Fetch.** The interpreter reads the decoded copy, or, with the fast
   path off, decodes the raw word at the fetch.
5. **Execute.** A word with a stop-class fault raises a modeled stop that
   quotes its explanation; even parity raises the parity-error condition.
   Otherwise the sequencer computes its datapath view for the word, calls
   the formation once per section, and issues the bundle. The array
   records the inferences the records mark when it executes the bundle.
6. **List.** `cm2-dis` reads an image and, optionally, its symbol file and
   prints a layout.

### 3.4 Where the pieces live

```text
research/
  microword-fields.txt   the field table (section 5.2), read by both readers
  ucdecode.rb            the research reader: image checks; show, with
                         fault comments
  test-ucdecode.rb       its test, on crafted tables, images and words
tools/gen/
  microword-gen.c        the generator: options, emitting files
  field_table.c, .h      the generator's table reader and checks, which
                         fuzz_field_table links too
  declared.c, .h         the declared-name record and check, shared with
                         state-gen
include/cm2/
  microcode.h            raw words, images, symbol files, text (section 7.5)
  bundle.h               CM2_ARRAY_MAX_SECTIONS, cm2_bundle_t, page modes
  bundle_gen.h           generated: cycle fields, records, timing record,
                         equality, member metadata, the masks' bits
src/seq/
  microword_gen.c, .h    generated: microword_t, names, decoder, faults,
                         field metadata, CLK-CNTL ticks
  microword_form_gen.c, .h
                         generated: microword_form(), hook prototypes,
                         member metadata
  microword.h            internal: datapath view, field access, text
  microword.c            field access and setting, parity, describe,
                         explain, the public microword functions
  microword_form.c       the hooks of the formed members
src/load/
  cs_image.c             the .cs parser and the layout digest
  symbols.c              the .mis parser
tools/cm2-dis.c          the microcode listing (section 7.7)
tests/
  test_microword_decode.c, test_microword_form.c, test_cs_image.c,
  test_symbols.c
  tools/cm2-dis.sh, tools/microword-gen.sh, tools/microword-diff.sh,
  tools/synthetic-cs.rb, tools/table-edit.rb
  data/microword-gen/    crafted field tables the generator must refuse
                         or, marked "# accept", accept, each an edit of
                         the tracked table that table-edit.rb applies
  fuzz/fuzz_cs_image.c, fuzz/fuzz_symbols.c, fuzz/fuzz_microword.c,
  fuzz/fuzz_field_table.c
```

The microword format belongs to the sequencer subsystem (design §3), so
its decoder and formation live in `src/seq/`; the parsers live with the
other parsers in `src/load/`. The generator lives under `tools/gen/`,
outside the `tools/*.c` glob, and links nothing from `libcm2`: it must
build when the generated files are stale or missing.

## 4. Invariants

**I1. One description of the format.**
- *Statement.* Every bit position, width, selector condition, code value,
  reserved-bit rule and constraint that cm2's C code uses comes from the
  field table through the generator.
- *Why it holds.* The generator is the only author of format-dependent
  code. Hand-written code reaches fields as members of `microword_t` and
  codes as generated constants (`MICROWORD_CM_OP_SF_ROUTE`), and never
  shifts or masks a raw word itself; the one hand-written function that
  touches raw bits by number, `microword_field_set()`, takes them from the
  generated metadata.
- *What would violate it.* A hand-written mask or code number, for example
  testing `w->cm_op_sf == 6`.
- *How it is checked.* Review applies the rule. The differential test
  (section 11.4) compares the C reading of the table with the research
  reader's on every word of random and recovered images: each word's
  present fields and values, and each word's faults, which both tools
  print in the same clauses. A C decoder that departs from the table's
  positions, conditions, codes, `zero` rules or `requires` rules
  therefore fails.

**I2. Absent fields are zero.**
- *Statement.* In a decoded word, every field absent under the word's
  selector value holds zero.
- *Why it holds.* The generated decoder zeroes the whole structure, then
  assigns each conditional field only under its condition.
- *What would violate it.* A generator that assigned a conditional field
  outside its condition.
- *How it is checked.* A test sets every bit of every conditional field
  under every selector value outside its condition and expects zero
  (section 11.2).

**I3. Values are canonical.**
- *Statement.* Every member of a decoded word and of a record holds a
  value below 2^width of its field or member.
- *Why it holds.* Fields are extracted with masks of their width; the
  generated formation masks every multi-bit member to its width and
  converts one-bit members to `bool`. The masks hold even when a hook is
  wrong, so no guest-influenced value reaches the array side wider than
  its member, where it could index a table (`design-array.md` §10.2).
- *What would violate it.* A generator that dropped a mask. A hook that
  returns high bits does not break the invariant, because the mask hides
  them, but it is a bug the mask would hide; the hook tests call the hooks
  directly and check their results unmasked.
- *How it is checked.* Property tests over random words (section 11.4):
  each hook, called through its member's `form_NAME()` with canonical
  datapath views, the domain the sequencer's contract gives it (section
  5.6), returns a value below 2^width unmasked; `microword_form()`,
  called with arbitrary views,
  canonical or not, gives records whose every member is below 2^width.
  UBSan runs both.

**I4. The decoded copy matches the raw word.**
- *Statement.* For every control-store address, the stored decoded word
  equals `microword_decode()` of the stored raw word.
- *Why it holds.* The control store's one write funnel stores the raw word
  and its decoded form together (design §8.2), and decoding is a pure
  function.
- *What would violate it.* A path that writes the raw array directly, such
  as a restore that bypasses the funnel.
- *How it is checked.* The predecoded copy is a fast path; the suite runs
  with it off, when every fetch decodes the raw word, and the results must
  match (section 6.4).

**I5. The generated files match the table.**
- *Statement.* The committed generated files are byte for byte what the
  generator writes for the committed table.
- *Why it holds.* `make check` regenerates and compares, and fails naming
  each file that differs.
- *What would violate it.* Editing the table, or a generated file, without
  running `make generate`.
- *How it is checked.* `make check-generated`, part of `make check`.

**I6. Formation assigns every member, and every formed member has one
hook.**
- *Statement.* `microword_form()` assigns each member of the section
  record and the timing record exactly once; each formed member is
  computed by exactly one hand-written hook, and each view member is the
  view's member of the same name.
- *Why it holds.* The generator emits the struct types and the function
  from the same member list, one assignment per member. It also emits one
  prototype per formed member and calls it. A hook missing from
  `microword_form.c` fails to link; a hook left there after its member is
  removed has no prototype, which `-Wmissing-prototypes` with `-Werror`
  refuses. A view member's assignment names the view's member, so a view
  that lacks it fails to compile.
- *What would violate it.* Hand-writing `microword_form()`, or declaring a
  hook `static` beside a stale prototype.
- *How it is checked.* By the build; a unit test checks that each member's
  value reaches the record (section 11.2).

**I7. Each member depends only on its own declared sources.**
- *Statement.* For each member separately: a copied member depends only
  on its `field=` field and that field's selector; a view member only on
  the datapath view's member of its name; a formed member depends only
  on the fields its own `formed=` list names, on their selectors, and on
  the view members its own `view=` list names, each only in a word in
  which one of that member's gating fields is nonzero (section 5.2).
  Both lists are enforced per member, not as a union over all members.
- *Why it holds.* By construction. A copied member reads its field,
  whose decoded value depends on its bits and its selector alone
  (invariant I2), and a view member is a generated copy that reads no
  field. A hook's only argument is its member's generated input
  structure, `microword_form_NAME_in_t`, which holds the decoded fields
  its line's `formed=` list names and the view members its `view=` list
  names, each gated member set to 0 in a word whose gating fields are
  all zero (section 6.5). The generated `form_NAME()` fills each
  structure from the same line that generates the structure and
  `microword_reads()`, so a hook has no way to reach a field or a view
  member its line does not name, nor a gated one under a zero gate.
  Every gating field is one of the member's `formed=` fields, which the
  generator checks (section 6.1), so a gate adds no source.
- *What would violate it.* A generator that fills a structure member
  from a source other than its line, or ignores a gate; a hook given a
  pointer to the decoded word or the view. The member list would then be
  wrong about what reaches the array, and the read sets of idle
  skipping, which `microword_reads()` derives from the same lines, wrong
  about what a word reads (`design-sequencer.md` §6.9).
- *How it is checked.* The hook prototypes take only the input
  structure, which the build checks. A property test calls each formed
  member's `form_NAME()`, through `microword_form_members[]`, with
  random words and canonical views and, for every bit outside the masks
  of the member's own `formed=` fields and their selectors, flips the
  bit, decodes again, and expects the same result; it then changes to
  random canonical values every view member the line does not name, and
  every named one whose gating fields are all zero in the word, and
  expects the same result. The same test checks, through
  `microword_form()`, each copied member against its own field and each
  view member against no field (section 11.4).

**I8. The faults cover the table's rules.**
- *Statement.* A decoded word's faults report every undefined code of a
  present enum field, every set reserved bit of a `zero` rule whose
  condition holds, every broken `requires` rule, and even parity.
- *Why it holds.* The fault code is generated from the table's codes and
  rules, one check per enum field, `zero` rule and `requires` rule.
- *What would violate it.* A hand-written exception, or a table rule the
  generator does not read or reads wrongly.
- *How it is checked.* The unit tests iterate the generated metadata and
  plant each undefined code and each rule's violation (section 11.2);
  they show that the decoder agrees with the generator's own reading of
  the table. The differential test checks that reading against the
  independent one: it compares each word's fault explanation with the
  research reader's fault comment (section 11.4), over random words, which
  break every rule thousands of times, and over the recovered images. The
  research reader's own test derives, from the table's text with patterns
  of its own, words that plant every undefined code where its field is
  present and where it is absent, words that set each bit a `zero` rule
  reserves under each value of its condition, words that break every
  `requires` rule, and a word that keeps each rule; it also checks that
  `check` files one fault of each kind under its category and counts
  each address once per finding, and that the reader refuses a table
  whose rule repeats an earlier rule's finding
  (`research/test-ucdecode.rb`).

**I9. Parsing is bounded.**
- *Statement.* No input file makes a parser read outside its buffer,
  allocate beyond its stated limit, do more than O(n log n) work for an
  input of n bytes, recurse, or fail without a diagnostic.
- *Why it holds.* Both parsers check every count and offset before use
  against the remaining bytes and the format's limits, and scan
  iteratively. The image parser is linear; the symbol parser's only
  superlinear step is its three sorts of at most 65,536 entries (sections
  6.6, 6.7).
- *What would violate it.* An unchecked count, or a nested-structure
  parser.
- *How it is checked.* Fuzz targets under ASan and UBSan; unit tests of each
  refusal (sections 11.2, 11.6).

**I10. One record per section, from that section's sequencer.**
- *Statement.* Record s and timing record s are a function of sequencer
  s's decoded word and datapath view alone.
- *Why it holds.* Formation is a pure function of its two inputs, and the
  sequencer model calls it once per section with that section's inputs.
- *What would violate it.* Formation reading shared state, or a sequencer
  model that copies one section's record to the others.
- *How it is checked.* A test forms records for four sections with
  different datapath views and checks each against a single-section
  formation (section 11.2).

**I11. Routine names and codes are not paired in the tree.**
- *Statement.* No file in cm2's tree pairs a routine name with a dispatch
  or macroinstruction code.
- *Why it holds.* Codes come from the symbol file at run time; tests look
  routines up by name in the user's symbol file; `cm2-dis` prints no
  dispatch code and writes listings only to its standard output, and
  listings of recovered microcode are kept in `historical/`; tests
  compare outputs at run time and keep no golden listings.
- *What would violate it.* A test expectation such as "routine X has code
  N", or a committed listing.
- *How it is checked.* Review.

**I12. The fields nest, and the outermost tile the word.**
- *Statement.* Any two fields that can be present in the same word are
  disjoint or one contains the other, and the fields without a condition
  that no other unconditional field contains cover each of the 128 bits
  exactly once.
- *Why it holds.* The generator refuses a table that breaks it (section
  5.2).
- *What would violate it.* A table edit that moves a field across another.
- *How it is checked.* By the generator at every generation; the round-trip
  test re-encodes the outermost fields of random words and expects the raw
  word back (section 11.4).

**I13. The marks say exactly what the word did.**
- *Statement.* In a section record, `CM2_PROVENANCE_MADDR`,
  `CM2_PROVENANCE_CHIP_SELECT`, `CM2_PROVENANCE_IO_SELECT` and
  `CM2_PROVENANCE_ODD` are set exactly when the issuing word loads MADDR,
  loads the chip select, loads the I/O select, or resets or toggles the
  odd flip-flop, and `CM2_PROVENANCE_ALU_BYTE` exactly when
  the word is in LIT-32 or FP-NULL with a nonzero ALU byte. Every
  contested reading of these values is therefore marked; a load of the
  value a register already holds is marked too (section 6.5). Each bit
  of the record's `inferred` mask is set exactly when its condition in
  section 6.5 holds for the word, from the word's fields and view, and
  each bit of `seq_marks` exactly when its condition in
  `design-sequencer.md` §6.13 holds for the word's execution:
  `next-address-every-format` and `count-every-format`, for example,
  exactly when, respectively, the word's next address or its counter
  load comes from the branch-address bus while the bus carries the
  literal, under a LIT-VERT other than NA.
- *Why it holds.* The sequencer sets each load bit of the datapath view,
  and each bit of the view's `seq_marks`, in the one place where its
  next-state computation decides that load or applies that reading,
  after the trap logic has chosen what the branch-address bus carries
  (section 5.6), so a bit says what the word did. Formation copies the
  bits, forms the ALU byte's from LIT-VERT and ALU-SF, the two fields
  that decide it, and tests its own three conditions from the fields
  and view members its `inferred` line names.
- *What would violate it.* A sequencer that loads a register without
  setting its bit, or sets one for a load it did not make; a sequencer
  that marks a branch whose address came from a trap vector; a hook that
  tests another condition. Either makes a reader record an inference no
  result used, or miss one a result used.
- *How it is checked.* The formation tests pass each view bit through and
  form the ALU byte's and each of formation's inferred bits at its
  boundary (section 11.2); the sequencer's tests compare the view's load
  bits with the loads its next state makes, and each `seq_marks` bit
  with its condition, over random words, and check that a trap taken in
  a branching word outside format NA marks neither
  `next-address-every-format` nor `count-every-format`
  (`design-sequencer.md`).

## 5. Data model

### 5.1 The raw microword

```c
/*
 * One 128-bit microword: bit b is bit (b % 32) of word[b / 32]. Word k is
 * the k-th word the host writes to the control-store data register, and
 * halfwords 2k (bits 15:0) and 2k + 1 (bits 31:16) of the word in an
 * image's pool.
 */
typedef struct cm2_microword {
	uint32_t	word[4];
} cm2_microword_t;

/* The control store's size: the words UA<15:0> address. */
#define CM2_CONTROL_STORE_WORDS	65536
```

Every one of the 2^128 values is a valid `cm2_microword_t`. The type holds
no invariant, so a raw word from an image, a guest write or a snapshot
needs no check before it is decoded. Wherever bytes are hashed, a word is
serialized as 16 bytes, word 0 to word 3, each little-endian: the byte
order of the image's pool (manual §15.2) and of the loader's writes
(companion §6).

### 5.2 The field table

`research/microword-fields.txt` is a line-oriented text file whose header
defines its directives. This section states what the directives mean to
the decoder, the `member` directive that declares the bundle, and what the
table deliberately leaves out. The table stays in `research/`, where its
first reader lives: the dated research records cite it by that path and
by its SHA-256 (research survey §13, §16.9, §18, §19, §21), and a record is
never edited to follow a move.

**Fields.** A `field` line gives a name, the lowest bit, a width and,
optionally, a condition and the option `show=always`; the lines after it
give the kind (`enum`, `number`, `spare` or `parity`), the meaning, the
citations and, for an enum, the defined codes. Every field lies within one
32-bit word of the microword, which the generator checks; the format has
no field that crosses a word boundary. `show=always` lists the field in a
word's description even when its value is 0 (section 6.9); SEQ-I,
LIT-VERT and BR-CNTL carry it.

**Presence.** A field's `when=SELECTOR:v,...` condition lists the selector
values under which the hardware gives the field's bits that meaning; a
field without a condition is present in every word. The only selector is
LIT-VERT, and only the literal's subfields are conditional. The table
does not record where the assembler documents a field; that survives in
each field's `means` text. Under this rule the literal divides as
follows:

| LIT-VERT | Fields present in bits 32-63 |
|---|---|
| 0 LIT-32 | LIT; ALU-SF with INSTR-5 and INSTR-10; NA-SF; COUNT-SF |
| 1 LIT-20 | the above, CUBE-CNTL-SF, LIT-20-SF |
| 2 LIT-16 | the above, CUBE-CNTL-SF, IO-CNTL-SF, LIT-16-SF |
| 3 NA | the above, CUBE-CNTL-SF, IO-CNTL-SF |
| 4 FP-STATIC | the above, CUBE-CNTL-SF, FP-S-SF |
| 5 FP-DYNAMIC | the above, FP-D-SF |
| 6 FP-NULL, 7 (undefined) | the above only |

The unconditional literal fields carry the table's evidence:

- **NA-SF and COUNT-SF**, the next address and the iteration count, reach
  the branch-address bus in every format. *Inference:* the PALs that
  drive BR BUS<17:4> take LIT<17:4> and not LIT-VERT [SEQSCH sheet 22];
  101 reachable branch words of the primary layout lie outside format 3,
  every target inside its own routine (research survey §13; companion
  §3.6); TMC's linker writes resolved labels into bits 32-49 of such
  words (research survey §18.4); and 29 LDCT words load the counter from
  the literal in formats 0 and 1 (research survey §21, finding 3).
- **ALU-SF** reaches INSTR<11:4> in every format. *Inference (strong):*
  the documentation's equation for INSTR<11:4> has no LIT-VERT term, and
  28 LOADI words in format 0 take bits 11:4 of their immediate from bits
  56-63 alone (research survey §21, findings 1-2). The field's own
  documentation asks for formats 1-5, while the descriptions of
  LIT-VERT's codes name the ALU field in formats 1-6, so formats 0 and 6
  rest on the inference; no word of either image is in format 6
  (research survey §21, finding 11).
- **CUBE-CNTL-SF and IO-CNTL-SF** are conditional because the
  documentation says the controls are NOP in the formats that give their
  bits to other fields: 0 and 5 for the cube controls, 0, 1, 4 and 5 for
  the I/O controls (research survey §21, finding 1). An absent field
  decodes to zero, which is each field's NOP code, so the decoded word
  and the bundle carry NOP in those formats by construction.
- **Format 6** (FP-NULL) gives bits 50-55 no meaning: the LIT field's
  list of the literal's formats, its items 2.1 to 2.7, leaves the format
  out, and the NOP statement does not name it. Rather than infer what the
  controls do there, the table reserves those bits in format 6 with a
  `zero` rule. A format-6 word that sets one is undefined and never
  executes; a defined one has zero bits, so its record carries NOP in
  both controls whatever the hardware does with them in that format. No
  word of either recovered image uses format 6 (research survey §21,
  finding 11).

**Rules.** A `zero` line names bits that must be 0 under a condition:
bits the documentation reserves, or bits it gives no meaning there, with
a comment in the table saying which. A `requires` line names a documented
constraint between fields. The decoder turns a broken rule into a fault
(section 5.4). The table holds three `zero` rules, bit 52 under LIT-VERT 1
and 4 and bits 48-49 under LIT-VERT 2, which the documentation reserves,
and bits 50-55 under LIT-VERT 6, to which it gives no meaning; and one
`requires` rule, under which the D bus may take the literal only under
LIT-VERT 0, 1 and 2.

**Read sets.** Three attributes say what a word reads beyond its own
bits, which the sequencer's idle skipping needs to prove that a loop
repeats (`design-sequencer.md` §6.9). A `field` line's option
`reads=registers` says that the field's value addresses the register
file, which the word reads; DP-A and DP-B carry it, the file's only two
addresses (companion §2.6). The option `writes=registers` says that the
field's value is the register the word's ALU writes when it writes the
file; DP-B carries it (companion §2.6). A `code` line's attribute
`reads=status` says that the code tests the ALU status the word before
latched; BR-CNTL codes 8, 9, 10, 12 and 13 carry it. Its attribute
`uses=pm` says that the code reads, loads, clears or counts the
performance monitor; DBUS-SRC-SEL codes 14 and 15, YBUS-DEST-SEL codes
14 and 15, ENC-FLD-A code 15 and every PERF-MON code but NIL carry it. A formed
member's `view=` list, below, names the view members its hook reads,
and the same list builds the hook's input structure (section 6.5), so
the read set and what the hook can reach are one list.
The generator emits from these, with the decoder, the predicate
`microword_reads()` (section 7.2), so a field, a code or a hook is
covered the moment the table defines it, and no hand-written list of
what a word reads exists. The research reader checks the attributes'
syntax and otherwise ignores them.

**Research directives.** `root`, `dispatch-entry`, `param`,
`refresh-inhibit`, `cycle-rule` and `cycle` describe entry points and the
assembler's cycle-length rule for `research/ucdecode.rb`'s checks. The
generator skips them: none describes the machine.

**What the table leaves out.** The table describes the hardware's format,
so it leaves out what only TMC's assembler and linker impose (research
survey §18.4):

- The composite fields WORD0-WORD3 and DP-I, which add no bits and no
  meanings. The table has 57 fields; TMC defines 62.
- The cycle-length rule as a constraint. It stays a research directive;
  each word's CLK-CNTL gives its length (design §8.2), and a combination
  of CM and SPRINT opcodes for which the rule gives no length is a word
  like any other.
- The assembler's forcing of BOUND-CHK to NO-BOUNDS in every word with
  LD-MADDR 0, and of REF-CNTL to NO-REFRESH-ALLOWED after operations that
  forbid refresh. The linker builds the dispatch-table words from
  templates, outside the assembler, so they break the first rule
  [S-CMASM]; the hardware runs them on every dispatch, and they decode
  like any other word, with their BOUND-CHK of CHECK-BOUNDS. Whether the
  bounds checkers then flag an ALU output that no word loads into MADDR
  is the sequencer's question (section 16.3).

**Members.** A `member` line declares one value of a section's bundle
entry. The research reader accepts the directive, checks its syntax, its
citations and its field names, and otherwise ignores it:

```text
member PART NAME WIDTH SOURCE [view=READ,...] [bits=BIT,...] cite=ID... TEXT

  PART    cycle: a member of the cycle fields; select: the record's
          selection input, outside the cycle fields; recorder: a mark of
          the section record, outside the cycle fields, which only the
          inference recorders read; timing: a member of the timing record
  NAME    the C member name: lowercase letters, digits and "_"
  WIDTH   1 to 32 bits; the member's C type follows from it: bool for 1,
          uint8_t up to 8, uint16_t up to 16, uint32_t up to 32
  SOURCE  field=FIELD: the member is FIELD's decoded value, and WIDTH is
          FIELD's width; view: the member is the datapath view's member of
          the same name (section 5.6); formed=FIELD,...: a hook computes the
          member from the fields listed, at least one, and the view members
          of view=, the only values its generated input structure holds
  READ    for a formed member only: a datapath view member its hook reads,
          MEMBER, read in every word, or MEMBER@FIELD+FIELD..., read only
          in a word in which at least one of the listed fields is nonzero;
          each FIELD is also in the member's formed= list
  BIT     optional names of the member's bits, from bit 0 up: at most
          WIDTH names of uppercase letters, digits and "-", all distinct;
          the generator emits the constant CM2_<NAME>_<BIT> for each, with
          NAME in uppercase and "-" in BIT as "_" (CM2_PROVENANCE_ALU_BYTE
          for ALU-BYTE of provenance), and lists the names in the member
          metadata
  TEXT    the member's meaning, which becomes its comment
```

Members appear in the generated structures in the order of their lines.
The table declares twenty-two, in the order `design-array.md` §5.1 gives
the cycle fields. The table holds each directive on one line; the listing
below wraps them for display, indenting each continuation four spaces,
which joins the line before it with one space, or with none where that
line ends in a comma:

```text
member cycle maddr 20 view cite=SEQSCH:sheet29,S-UWDEFS:0x7d15 the twenty MADDR
    lines in effect for this bundle's access, after the issuing word's own
    load, the address placed on them as the memory-size code selects
member cycle fp_instr 24 formed=LIT-VERT,LIT,FPARG-INSTR view=ybus@FPARG-INSTR
    cite=SEQSCH:sheet32,S-UWDEFS:0xa9f7,0x2c05 the FPU instruction bus in
    formats 4 and 5: LIT<23:0>, XORed with the Y bus under FPARG-INSTR; 0 in
    other formats
member cycle instr 16 formed=FLAG,ALU-SF,PMODE,ARG-INSTR,CM-OP-SF
    view=ybus@ARG-INSTR,odd@CM-OP-SF cite=SEQSCH:sheet31,S-UWDEFS:0x8677
    INSTR<15:0> after the ARG-INSTR merge, bit 15 from the odd flip-flop in
    ROUTE
member cycle cm_op 3 field=CM-OP-SF cite=SEQSCH:sheet32,S-UWDEFS:0x9368 the CM
    opcode
member cycle we_cntl 2 field=WE-CNTL cite=SEQSCH:sheet29 the write-enable
    control
member cycle enc_a 4 field=ENC-FLD-A cite=S-UWDEFS:0x9ed3 encoded control field
    A
member cycle enc_b 3 field=ENC-FLD-B cite=S-UWDEFS:0xa450 encoded control field
    B
member cycle cube_cntl 3 field=CUBE-CNTL-SF cite=SEQSCH:sheet29,S-UWDEFS:0xad7
    the cube send and latch controls, NOP where the format has no cube field
member cycle io_cntl 3 field=IO-CNTL-SF cite=S-UWDEFS:0x2422,0xad7 the I/O board
    controls, NOP where the format has no I/O field
member cycle io_select 10 view cite=SEQSCH:sheet33 the I/O select register's
    bits 9:0 in effect for this bundle, after the issuing word's own load:
    the backplane mask in bits 9:2, bit k + 1 for backplane k, and the I/O
    board number in bits 1:0; read by the I/O system alone
member cycle sprint_op 3 field=SPRINT-OP-SF cite=SEQSCH:sheet32,S-UWDEFS:0x94ae
    the SPRINT opcode
member cycle odd 1 view cite=SEQSCH:sheet29,SEQSCH:sheet31 the odd flip-flop as
    it stands during the issuing word
member cycle fp_ld_stat 1 formed=LIT-VERT cite=S-UWDEFS:0x2c05 LD STAT: the
    static FP field is valid
member cycle fp_dynamic 1 formed=LIT-VERT cite=S-UWDEFS:0x2c05 STALL negated:
    the dynamic FP instruction is valid
member select chip_select 13 view cite=SEQSCH:sheet36 the chip-select register
    in effect for this bundle, after the issuing word's own load; read by
    selected_chip() alone
member recorder provenance 5 formed=LIT-VERT,ALU-SF view=loads
    bits=MADDR,CHIP-SELECT,ODD,ALU-BYTE,IO-SELECT
    cite=SEQSCH:sheet29,SEQSCH:sheet31,SEQSCH:sheet33,S-UWDEFS:0x8677,0x2c05
    the values that may rest on a contested reading of the issuing word:
    MADDR, chip select, the odd flip-flop and the I/O select the word loads,
    and INSTR<11:4> taken from a nonzero ALU byte in LIT-32 or FP-NULL; not a
    hardware value: read by the inference recorders alone
member recorder inferred 3
    formed=LIT-VERT,PMODE,ARG-INSTR,CM-OP-SF,SPRINT-OP-SF,STATIC-FPARG-INSTR
    view=ybus@ARG-INSTR,odd@CM-OP-SF,bound_error@CM-OP-SF+SPRINT-OP-SF
    bits=INSTR-ROUTE-ODD,STATIC-FPARG-ABSENT,OPCODE-IGNORES-BOUND-ERROR
    cite=SEQSCH:sheet31,SEQSCH:sheet32,S-UWDEFS:0x8677,0x2c05,0xba1a the
    inferences whose use the issuing word itself implies, as formation finds
    them from the word's fields and the view, one bit each, named as the
    inference registry names them; not a hardware value: read by the inference
    recorders alone
member recorder seq_marks 32 view
    bits=SEQ-START-AT-ZERO,SEQ-BRANCH-TIMING,SEQ-ALU-SHIFT-ENDS,
    SEQ-ALU-LOGIC-CARRY,SEQ-IFIFO-MODEL,SEQ-OFIFO-MODEL,SEQ-FIFO-LINES,
    SEQ-TRAP-MODEL,SEQ-COMPOSITE-ERROR,SEQ-BOUNDS-MODEL,SEQ-MADDR-LINE-18,
    SEQ-NEW-PAGE-ROWS,SEQ-TIME-SHARE-FROM-Y,SEQ-DBUS-LAYOUTS,SEQ-SCRATCH-MODEL,
    SEQ-GLOBAL-PATH,SEQ-STACK-MODEL,SEQ-BREAKPOINT-HOLD,SEQ-CM-ERROR-HALVES,
    SEQ-RDATA-PARITY,SEQ-PM-MODEL,SEQ-SPARE-BITS,PAGE-MODE-SAME-WORD,
    NEXT-ADDRESS-EVERY-FORMAT,COUNT-EVERY-FORMAT,NEXUS-SIGNAL-PATH,
    NEXUS-ERROR-COMBINE,HALTED-SECTION-UNCLOCKED,SEQ-DIAGNOSTIC-MODE,
    IO-READY-ALWAYS cite=SEQSCH the readings the
    sequencer's execution of the issuing word rests on, one bit each, named as
    the inference registry names them (design-sequencer.md 6.13); not a hardware
    value: read by the inference recorders alone
member timing clk_cntl 4 field=CLK-CNTL cite=SEQSCH:sheet20,SEQSCH:sheet27
    CLK-CNTL: the length of the cycle in which the array executes this bundle
member timing ref_cntl 1 field=REF-CNTL cite=S-UWDEFS:0xb502 REF-CNTL: no
    refresh may follow
member timing sync_cntl 1 field=SYNC-CNTL cite=S-UWDEFS:0xb78f SYNC-CNTL:
    synchronize with the Nexus clock
member timing new_page 1 view cite=SEQSCH:sheet29,S-UWDEFS:0x9ed3 NEW PAGE: the
    issuing word's MADDR load opens a row, from the row lines and the page mode
    in effect (design-sequencer.md 6.7)
```

Each `formed=` list names every field its hook reads, and nothing else, and
each `view=` list every view member it reads, with the fields that gate the
read: the instruction merge reads the Y bus under ARG-INSTR and the odd
flip-flop in ROUTE, the FPU word's merge the Y bus under FPARG-INSTR, the
provenance hook the load bits, and the inferred hook the Y bus and the odd
flip-flop as the merge does and `bound_error` under a CM or SPRINT opcode
other than NOP. A gate is a superset of the words in which the hook reads
the member, never a subset, so the read sets err toward naming a read.
The generator builds each hook's input structure from its own two lists,
so a hook cannot read what they leave out (invariant I7, section 6.5). A
`view` member reads no field: the sequencer computes its value with its
own next state (section 5.6). Every member's sense makes 0 its idle
value (section 5.5). Chip select is the only `select` member, which the
generator checks:
it is the one value whose meaning depends on the section that receives it
(`design-array.md` §5.1). The three `recorder` members are marks, not values
the sequencer drives: they sit outside the cycle fields, so they never
decide which sections share a decoded cycle and no decode sees them, and
only the inference recorders read them (section 6.5; `design-array.md` §5.1,
§5.2). The bit names of `inferred` and `seq_marks` are the registry names of
their inferences, in uppercase, so the array maps each bit to its registry
entry by name; `seq_marks` lists the readings of `design-sequencer.md` §6.13
in its bit order, three of them this document's entries, three
`design-partitions.md`'s and one `design-framebuffer.md`'s (section
16.2). Design §4.1's list of bundle
contents maps onto these lines: the global-output source and the forced
parity errors are codes of `enc_a` and `enc_b`, the light strobe is
`enc_a`'s LATCH-LED, and the new-page signal is `new_page`.

### 5.3 The decoded word

The generator emits `microword_t`, one member per field in table order,
then the word's faults. A member's name is the field's name in lowercase
with `-` turned into `_`; its type is the narrowest of `uint8_t`,
`uint16_t` and `uint32_t` that holds the field's width.

```c
/*
 * A decoded microword: one member per field of the field table, in table
 * order, each zero-extended from its bits; a field absent under the
 * word's LIT-VERT holds 0. Produced only by microword_decode().
 */
typedef struct microword {
	/* Word 0: the ALU and the buses */
	uint8_t			dp_source;	/* DP-SOURCE, bits 0-2 */
	uint8_t			dp_alu;		/* DP-ALU, bits 3-5 */
	/* ... the other 54 fields, in table order ... */
	uint8_t			wcs_sp_9;	/* WCS-SP-9, bit 127 */
	microword_faults_t	faults;
} microword_t;
```

The decoded word is about 104 bytes (host measurements §4); the control
store keeps one per address beside the raw word (section 6.4). The
generator also emits, from the same table:

```c
/* The fields, in table order; MICROWORD_FIELD_COUNT is their number. */
typedef enum microword_field_id {
	MICROWORD_FIELD_DP_SOURCE,
	/* ... */
	MICROWORD_FIELD_WCS_SP_9,
	MICROWORD_FIELD_COUNT
} microword_field_id_t;

typedef enum microword_field_kind {
	MICROWORD_KIND_ENUM,		/* only the listed codes are defined */
	MICROWORD_KIND_NUMBER,		/* every value is meaningful */
	MICROWORD_KIND_SPARE,		/* no function is known */
	MICROWORD_KIND_PARITY		/* makes the word's parity odd */
} microword_field_kind_t;

/* A defined code of an enum field. */
typedef struct microword_code {
	const char	*name;		/* the assembler's mnemonic */
	uint32_t	 value;
} microword_code_t;

/* What the table says about one field. */
typedef struct microword_field_info {
	const char		*name;		/* the assembler's identifier */
	const microword_code_t	*codes;		/* by value; NULL if none */
	uint32_t		 ncodes;
	/* MICROWORD_FIELD_COUNT when the field is present in every word. */
	microword_field_id_t	 selector;
	/* Bit v: the field is present when the selector's value is v. */
	uint32_t		 selector_values;
	microword_field_kind_t	 kind;
	uint8_t			 bit;		/* lowest bit, 0-127 */
	uint8_t			 width;		/* 1-32 */
	bool			 shown_when_zero;	/* see section 6.9 */
} microword_field_info_t;

extern const microword_field_info_t	microword_fields[MICROWORD_FIELD_COUNT];

/*
 * A code value per field and code: MICROWORD_LIT_VERT_NA,
 * MICROWORD_CM_OP_SF_ROUTE, MICROWORD_CLK_CNTL_4_TICK, and so on.
 */
#define MICROWORD_CM_OP_SF_ROUTE	6
/* ... */

/* Ticks per CLK-CNTL code, from the codes' ticks= attributes; 0: undefined. */
extern const uint8_t	microword_clk_cntl_ticks[16];
```

The members of `microword_t`, the field identifiers and the code
constants are the only names hand-written code uses for fields and codes
(invariant I1). A field's value by identifier, for code that walks the
metadata, comes from the generated `microword_field_value()`, a `switch`
over every identifier that `-Wswitch-enum` holds complete.

### 5.4 Faults

```c
/*
 * What a microword holds that the sources do not define. Bits are
 * numbered by field identifier and by rule, in table order.
 */
typedef struct microword_faults {
	/* Bit f: field f is present and holds an undefined code. */
	uint64_t	undefined;
	/* zero rule r: its bits when its condition holds, else 0 */
	uint8_t		reserved_bits[MICROWORD_ZERO_RULE_SLOTS];
	uint8_t		reserved;	/* bit r: zero rule r finds a set bit */
	uint8_t		broken;		/* bit c: requires rule c fails */
	bool		even_parity;	/* the 128 bits have even parity */
} microword_faults_t;
```

`_Static_assert`s in the generated code tie the masks' widths to the
counts: at most 64 fields, 8 `zero` rules and 8 `requires` rules, and the
generator refuses a table with more. `reserved_bits` keeps, for each
`zero` rule, the bits it tests, shifted down to bit 0, so that the
explanation can give their value (section 6.9); its element type is the
narrowest that holds the widest rule (6 bits in the table), and it holds
at least one slot, so a table without `zero` rules still compiles. Eight
enum fields can hold an
undefined code: YBUS-DEST-SEL (10-13), IO-CNTL-SF (7, where present),
LIT-VERT (7), LD-MADDR (6, 7), WE-CNTL (3), SPRINT-OP-SF (6, 7), BR-CNTL
(15) and CLK-CNTL (1, 2, 3, 6, 9, 11). No mapped word of either recovered
image has a fault of any kind (research survey §13, §18.4; §21, finding
11 for the format-6 rule).

Faults fall into two classes, because the machine treats them
differently (section 6.3). An undefined code, a set reserved bit or a
broken constraint makes the word *undefined*: the sources do not say what
the hardware does with it. Even parity is a condition the hardware itself
detects, whatever the word holds. `microword_defined(w)` is true when
`undefined`, `reserved` and `broken` are all zero.

### 5.5 The bundle

The generator writes the record types into the public header
`include/cm2/bundle_gen.h`. For the table's twenty-two members the
output is the structures `design-array.md` §5.1 fixes, member for
member, with a timing record beside them:

```c
typedef struct cm2_cycle_fields {
	uint32_t	maddr;		/* the MADDR lines for its access */
	uint32_t	fp_instr;	/* the FPU instruction, or 0 */
	uint16_t	instr;		/* INSTR<15:0>, ARG-INSTR merged */
	uint8_t		cm_op;		/* the CM opcode */
	uint8_t		we_cntl;	/* the write-enable control */
	uint8_t		enc_a;		/* encoded control field A */
	uint8_t		enc_b;		/* encoded control field B */
	uint8_t		cube_cntl;	/* cube send and latch controls */
	uint8_t		io_cntl;	/* I/O board controls */
	uint16_t	io_select;	/* the I/O select's bits 9:0 */
	uint8_t		sprint_op;	/* the SPRINT opcode */
	bool		odd;		/* the odd flip-flop */
	bool		fp_ld_stat;	/* LD STAT */
	bool		fp_dynamic;	/* STALL negated */
} cm2_cycle_fields_t;

/*
 * One section's array-facing fields, as its own sequencer drives them,
 * and the three marks only the inference recorders read.
 */
typedef struct cm2_section_record {
	cm2_cycle_fields_t	fields;
	uint16_t		chip_select;	/* for selected_chip() alone */
	uint8_t			provenance;	/* CM2_PROVENANCE_ bits */
	uint8_t			inferred;	/* CM2_INFERRED_ bits */
	uint32_t		seq_marks;	/* CM2_SEQ_MARKS_ bits */
} cm2_section_record_t;

/* What only the cost model reads, from the same word and sequencer. */
typedef struct cm2_timing_record {
	uint8_t		clk_cntl;	/* length of the executing cycle */
	bool		ref_cntl;	/* no refresh may follow */
	bool		sync_cntl;	/* synchronize with the Nexus clock */
	bool		new_page;	/* NEW PAGE: a MADDR load opens a row */
} cm2_timing_record_t;

/* Whether two sets of cycle fields are equal, compared member by member. */
static inline bool
cm2_cycle_fields_equal(const cm2_cycle_fields_t *a,
    const cm2_cycle_fields_t *b)
{
	return (a->maddr == b->maddr &&
	    a->fp_instr == b->fp_instr &&
	    /* ... one comparison per member, in member order ... */
	    a->fp_dynamic == b->fp_dynamic);
}
```

The comparison is generated from the member list, so a member added to
the table is compared without an edit, and padding is never read
(`design-array.md` §5.1). The generator writes the hash the array's
decode memo keys on the same way, `cm2_cycle_fields_hash()`, which
mixes every member, in member order, into a 32-bit value: in `uint32_t`
arithmetic, from 2166136261, h = (h ^ member) * 16777619 for each
member zero-extended to 32 bits. Fields that compare equal hash alike;
the memo decides a hit by the comparison
alone, so the hash's quality costs only collisions (`design-array.md`
§6.18). The generator writes two more comparisons the
same way, `cm2_section_record_equal()` and `cm2_timing_record_equal()`,
over every member of the section record (its cycle fields through
`cm2_cycle_fields_equal()`) and of the timing record; active skipping
compares the records a slot computed with the ones it logged through
them (`design-sequencer.md` §6.17). The header also declares the member
metadata that other subsystems check themselves against:

```c
typedef enum cm2_bundle_part {
	CM2_BUNDLE_PART_CYCLE,		/* a member of cm2_cycle_fields_t */
	CM2_BUNDLE_PART_SELECT,		/* chip_select, the selection input */
	CM2_BUNDLE_PART_RECORDER,	/* a mark the recorders alone read */
	CM2_BUNDLE_PART_TIMING		/* a member of cm2_timing_record_t */
} cm2_bundle_part_t;

/* One member, as its member line declares it. */
typedef struct cm2_bundle_member {
	const char		*name;		/* the C member name */
	const char		*field;		/* the field copied, or NULL */
	const char *const	*bits;		/* names from bit 0, or NULL */
	cm2_bundle_part_t	 part;
	uint8_t			 width;		/* the value is below 2^width */
	uint8_t			 nbits;		/* the names in bits */
} cm2_bundle_member_t;

extern const cm2_bundle_member_t	cm2_bundle_members[];
extern const size_t			cm2_bundle_member_count;

/* The bits of the three masks, from their bits= lists. */
#define CM2_PROVENANCE_MADDR		0x1u
#define CM2_PROVENANCE_CHIP_SELECT	0x2u
#define CM2_PROVENANCE_ODD		0x4u
#define CM2_PROVENANCE_ALU_BYTE		0x8u
#define CM2_PROVENANCE_IO_SELECT	0x10u
#define CM2_INFERRED_INSTR_ROUTE_ODD			0x1u
#define CM2_INFERRED_STATIC_FPARG_ABSENT		0x2u
#define CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR		0x4u
#define CM2_SEQ_MARKS_SEQ_START_AT_ZERO		0x00000001u
#define CM2_SEQ_MARKS_SEQ_BRANCH_TIMING		0x00000002u
/* ... one per name of the bits= list, in bit order ... */
#define CM2_SEQ_MARKS_IO_READY_ALWAYS		0x20000000u
```

Each provenance bit marks a value of the record that may rest on a
contested reading of the issuing word: MADDR, the chip select or the I/O
select that the word loads, the odd flip-flop that it resets or toggles,
INSTR<11:4>
taken from the literal in LIT-32 or FP-NULL. Each inferred bit names an
inference whose use the word itself implies, and each `seq_marks` bit a
reading the sequencer's execution of the word rests on. Section 6.5
names the inference each provenance and inferred bit carries and who
records it; `design-sequencer.md` §6.13 gives each `seq_marks` bit's
condition. The constants and the names of each mask come from one
`bits=` list, so the formation hooks, the sequencer that fills the
view's load bits and `seq_marks`, the recorders and the test-program
parser, which derives the names `provenance-maddr` to
`provenance-io-select`, `inferred-instr-route-odd` to
`inferred-opcode-ignores-bound-error` and `seq-marks-seq-start-at-zero`
to `seq-marks-io-ready-always` from the metadata
(`design-array.md` §5.8), share one numbering.

The array's unit test checks `bundle_fields.c`, its list of owners,
readers and idle values, against the `cycle` and `select` members of
this table (`design-array.md` §5.1, §11.2), and the test-program parser
takes each field's width from it. The three `recorder` members are not in
that list, since no part reads them; the array's step driver reads them
from each section's record, and its own unit test holds its handling of
each mask to the member's bit names (`design-array.md` §5.2).

The hand-written public header `include/cm2/bundle.h` completes the
bundle:

```c
/* The most sections a machine has, one per sequencer (design §9.4). */
#define CM2_ARRAY_MAX_SECTIONS	4

/*
 * The page mode ENC-FLD-A codes 6-8 set, which the sequencer applies at
 * each MADDR load to decide NEW PAGE (design-sequencer.md 6.7).
 */
typedef enum cm2_page_mode {
	CM2_PAGE_MODE_NORMAL,
	CM2_PAGE_MODE_FAULT_ALWAYS,
	CM2_PAGE_MODE_FAULT_NEVER
} cm2_page_mode_t;

/*
 * Everything the sequencers drive toward the array side in one
 * microcycle: the sections it clocks, the group of each, and, for each
 * of them, the record and the timing record its own sequencer forms.
 * Entries of the other sections, those at and above the machine's
 * section count included, are zero, and no consumer reads them.
 */
typedef struct cm2_bundle {
	cm2_section_record_t	section[CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_record_t	timing[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			clocked;	/* bit s: section s runs */
	uint8_t			group[CM2_ARRAY_MAX_SECTIONS];
				/* clocked s: the lowest clocked section
				   of s's group */
} cm2_bundle_t;
```

`CM2_ARRAY_MAX_SECTIONS` has its one definition here, because the public
`cm2_bundle_t` needs it; the array includes this header. A bundle is a
plain value with no pointers. Its producers are the sequencer, whose
formation fills each executing core's records and whose scheduler sets
`clocked` and `group`, the reset word's bundle included
(`design-sequencer.md` §6.5; `design-partitions.md` §5.5), and the
test-program runner (design §4.1); both keep every member canonical
(invariant I3) by construction. The mask and the groups lie outside the
records the field table generates, so the rule that zero is idle does
not reach the mask: a zero mask, or one naming a section the machine
lacks, is refused at issue, and so is a group entry outside the form
`design-router.md` §5.1 gives (`design-array.md` §7.1). The cube-wire
part is the groups' one reader (design D29).

**Zero is idle.** Each member's sense is chosen so that 0 is its idle
value: every opcode and control has NOP at code 0, every strobe is
carried in the sense in which 0 asserts nothing, each provenance or
inferred bit marks a contested reading and each `seq_marks` bit an
applied reading, so 0 marks none, and each timing member's 0 is the
default (a 4-tick cycle, refresh allowed, no forced synchronization, no
new page).
STALL is the one line whose natural sense is the other way, since the
sequencer asserts it under every LIT-VERT value but 5
(`research/microword-fields.txt`, LIT-VERT), so the record carries its
complement, `fp_dynamic`: the dynamic FP instruction is valid. The
all-zero record is therefore idle, and so, by construction, are the
entries of sections a bundle does not clock and the bundle fields a test
program does not name (`design-array.md` §5.8), which all hold zeros.
An all-zero microword forms such a record but for the members its
datapath view supplies (`maddr`, `io_select`, `chip_select`, `odd`,
`new_page`, the load bits and `seq_marks`), whose values matter only to
an operation, an I/O command, a write, a branch through the literal, the
slot's length or the record of inferences; the idle record issues none
of the first three, the all-zero word's JZ takes no address from the
literal, and the last two
time and label the cycle without making the array act. A member
added with a negative sense would break this; review checks each
`member` line's text, and a unit test forms the all-zero word with the
all-zero view and expects the all-zero record (section 11.2).

### 5.6 The datapath view

```c
/*
 * The type of each member of the datapath view, microword_view_NAME_t
 * for member NAME, written once: the view declares its members with
 * them, and so does every generated input structure that copies one.
 */
typedef uint32_t	microword_view_ybus_t;
typedef uint32_t	microword_view_maddr_t;
typedef uint32_t	microword_view_seq_marks_t;
typedef uint16_t	microword_view_chip_select_t;
typedef uint16_t	microword_view_io_select_t;
typedef uint8_t		microword_view_loads_t;
typedef bool		microword_view_odd_t;
typedef bool		microword_view_new_page_t;
typedef bool		microword_view_bound_error_t;

/*
 * What one sequencer's datapath contributes to its section's records for
 * one microword. The sequencer fills it from its computation of the word,
 * before it commits, so each register value is what the output registers
 * capture at the end of the word's cycle (section 6.5), and each flag
 * says what the word does. Every member is canonical: below 2^width of
 * the register or signal it copies.
 */
typedef struct microword_datapath {
	/* the word's Y bus, 32 bits */
	microword_view_ybus_t		ybus;
	/* the 20 MADDR lines after its load */
	microword_view_maddr_t		maddr;
	/* CM2_SEQ_MARKS_ bits it rests on */
	microword_view_seq_marks_t	seq_marks;
	/* 13-bit chip select after the word */
	microword_view_chip_select_t	chip_select;
	/* the I/O select's bits 9:0 after the word */
	microword_view_io_select_t	io_select;
	/* CM2_PROVENANCE_ bits it loads */
	microword_view_loads_t		loads;
	/* the odd flip-flop during the word */
	microword_view_odd_t		odd;
	/* NEW PAGE: a MADDR load opens a row */
	microword_view_new_page_t	new_page;
	/* a bounds comparison fails */
	microword_view_bound_error_t	bound_error;
} microword_datapath_t;
```

Each view member's type is named once, in `src/seq/microword.h`, as
`microword_view_NAME_t` for member NAME. The view declares its members
with these types, and a formed member's generated input structure
declares each view member of its `view=` list with the same type
(section 6.5), so a view member has one type wherever it is copied, and
widening a member in the view widens every copy. A view member that a
`view=` list names without a type here, and any view member the view
lacks, fail to compile (section 11.3).

The view carries the values of registers and signals the sequencer
computes anyway for its own next state, so the rule for what a word loads
into MADDR, chip select or the I/O select, whether it loads them, and
whether a MADDR load opens a row, is written once, in the sequencer, and
formation only reads it. `maddr` holds the twenty lines the boards
receive, the address placed on them as the memory-size code selects
(`design-sequencer.md` §6.7). `io_select` holds bits 9:0 of the I/O
select register after the word's own load from the Y bus, YBUS-DEST-SEL
7 (`design-sequencer.md` §6.2; `design-framebuffer.md` §5.2). `loads`
holds `CM2_PROVENANCE_MADDR`, `CM2_PROVENANCE_CHIP_SELECT`,
`CM2_PROVENANCE_IO_SELECT` and `CM2_PROVENANCE_ODD` for the registers
the word loads, the odd flip-flop counting as loaded when the word
resets or toggles it. `new_page` is the NEW PAGE signal the sequencer
computes where the word loads MADDR, from the row lines and the page
mode it applies there; the page mode has no other reader and stays in
the sequencer (`design-sequencer.md` §6.7). `seq_marks` holds a bit for
each reading the word's execution rests on (`design-sequencer.md`
§6.13): among them `next-address-every-format` when the word's next
address comes from the branch-address bus while the bus carries the
literal, under a LIT-VERT other than NA, `count-every-format` when the
word loads the counter from the bus under the same conditions, and
`page-mode-same-word` when the page mode the word itself sets decides
its NEW PAGE. A conditional branch not taken uses no address and marks
nothing. The bus carries the literal unless the cycle takes a trap: the
trap logic then puts the vector on the bus and replaces the sequencer
instruction and the branch-source select (companion §3.7, §4.7), so a
trapped word marks neither of the first two, since the vector consumes
no literal bit. The sequencer sets each of these bits in the one place
where its next-state computation decides the load or applies the
reading, after the trap logic's selection, so a bit says what the word
did (invariant I13).
`bound_error` is set when any of the three comparisons of the bounds
checkers (low, middle, high) fails on the word's ALU output, whatever
the word's BOUND-CHK says: the opcode PAL takes the three errors without
BOUND-CHK (companion §2.8), and the `inferred` hook marks an inference
on it when an opcode is not NOP (section 6.5).

The view is canonical by contract: the sequencer fills each member from a
register of that width, `loads` with those three bits only, `seq_marks` with
bits its `bits=` list names only, and hooks may rely on it. Formation still
masks every member it forms or copies from the view to the member's width
(invariant I3), so a sequencer that broke the contract could not widen a
value that reaches the array side; it could only make a record wrong within
its width.

### 5.7 The image and symbol-file formats

**The control-store image** (`paris-ucode.cs`) has three parts, each a
little-endian 32-bit count followed by that many little-endian items
(manual §15.2):

| Part | Count | Items | Valid when |
|---|---|---|---|
| primary map | 65,536 | 32-bit pool indices | each index is 0xFFFFFFFF (unused) or below the pool's word count |
| alternate map | 65,536 | same | same |
| pool | h halfwords | 16-bit halfwords, eight per microword | h is a multiple of 8, h / 8 is at most 131,072, and the pool ends the file |

The two maps can name at most 131,072 distinct words, which bounds the
pool, and the file is at most 2,621,452 bytes (12 count bytes, 524,288
map bytes and 2,097,152 pool bytes). The recovered CM-2 images hold
79,031 pool words in 1,788,796 bytes (ARC611; manual §15.2) and 79,028
in 1,788,748 bytes (tape 2; research survey §18.2). The parser does not
check a word's parity, because an image may legitimately carry a word
the sequencer would refuse; the decoder reports it (section 5.4).

**The symbol file** (`paris-ucode.mis`) is ASCII text, one entry per line
(manual §15.3):

```text
file    = 1*entry
entry   = "(" name 10( SP number ) ")" LF
name    = 1*128( %x21-27 / %x2A-7E )   ; printable, no space or parenthesis
number  = 1*10DIGIT                    ; decimal, at most 4,294,967,295
```

A line is at most 256 bytes, not counting its LF, and the file at most
1 MiB and 65,536 entries. The ten numbers are the properties word, the
dispatch code and, for each layout, the IMP inline entry, the entry after
the input-FIFO pops, and the first and last address (manual §15.3). An
entry of 0 names no entry (*inference:* in each layout of the recovered
files, 102 routines have one, and all but the routine at address 0 lie
elsewhere; research survey §21, finding 11). The parser also requires:

- a dispatch code below 4,096, the codes' 12-bit width (manual §12.1),
  and no nonzero code twice;
- no name twice;
- every address below 65,536;
- within one layout, no two routines' ranges overlapping. A routine is
  present in a layout when any of its four addresses is nonzero; one
  whose last address lies below its first occupies no addresses.

Both recovered symbol files meet these rules with margin (research
survey §21, finding 10): 5,751 entries, lines of at most 123 bytes, names
of at most 64 characters, numbers of at most 6 digits, dispatch codes
from 51 to 1,155, every name and every nonzero code distinct, and no
overlap in either layout. Three entries mark an address without
occupying it, their last address one below their first: one in both
layouts and two in the alternate layout only.

### 5.8 The generated files

| File | Contents | Consumers |
|---|---|---|
| `include/cm2/bundle_gen.h` | `cm2_cycle_fields_t`, `cm2_section_record_t`, `cm2_timing_record_t`, `cm2_cycle_fields_equal()`, `cm2_cycle_fields_hash()`, `cm2_section_record_equal()`, `cm2_timing_record_equal()`, the member metadata types, the `CM2_PROVENANCE_`, `CM2_INFERRED_` and `CM2_SEQ_MARKS_` bit constants | the array side, the sequencer, test programs, traces, the cost model |
| `src/seq/microword_gen.h` | `microword_t`, `microword_faults_t`, the field identifiers and code constants, the metadata types, `microword_reads_t`, its `MICROWORD_VIEW_` bit constants with `MICROWORD_VIEW_COUNT` and `MICROWORD_VIEW_SLOTS`, the declaration of `microword_view_names[]`, the decoder's prototypes | the sequencer, `microword.c`, tests |
| `src/seq/microword_gen.c` | `microword_decode()`, `microword_field_value()`, `microword_reads()`, `microword_written_register()`, `microword_view_names[]`, the field, code and rule metadata, the defined-code tables, `microword_clk_cntl_ticks[]`, the longest texts of section 6.9 | same |
| `src/seq/microword_form_gen.h` | the prototypes of `microword_form()` and of one hook per formed member; for each formed member its input structure, `microword_form_NAME_in_t`, the hook's only argument (section 6.5), and its mask, `MICROWORD_FORM_<NAME>_MASK`, which a hook may use for a value it carries whole; the metadata types `microword_form_function_t`, `microword_view_read_t` and `microword_form_member_t` (section 7.3); and `microword_form_members[]`, which gives each member's fields, view reads with their gates, offset and size in its record and, for a formed member, its `form_NAME()` function through `form`, which returns the unmasked hook result for a word and a view, for the property tests of section 11.4 | `microword_form.c`, the sequencer, tests |
| `src/seq/microword_form_gen.c` | `microword_form()`, `cm2_bundle_members[]`, `microword_form_members[]` | the sequencer, tests |

Each file starts with the SPDX line and a comment saying that
`tools/gen/microword-gen` writes it from `research/microword-fields.txt`
and that it is changed by changing the table and running `make generate`.
The files are committed (decision D23), ASCII, in the style guide's
layout, and contain no variable shift: selector tests are comparisons,
every table indexed by a field value has one entry per value the field
can hold, checked by `_Static_assert`, and every extraction is a constant
shift and mask. The public header among them, `bundle_gen.h`, stands
alone and compiles as strict C11 and as C++, which `make check-headers`
checks for every header under `include/cm2/`.

## 6. Algorithms and behavior

### 6.1 Generation

`microword-gen` turns the table into the five files in four steps. No
file in the tree changes unless the first three succeed; step 4 states
what a failure while writing leaves.

1. **Read.** One pass over the lines builds the table model: sources,
   fields with their codes and attributes, rules and members. The file is
   at most 1 MiB, a line at most 1,000 bytes and the table at most 10,000
   lines; the last two are the research reader's limits
   (`research/ucdecode.rb:126-127`). An unknown directive, a malformed
   line, a source whose ID is decimal digits alone, a citation of an
   undeclared source or a field or rule without a citation stops the
   generator with `TABLE:LINE: message`. A citation is a comma-separated
   list of references, each `ID` or `ID:LOCATION`, or, after the first,
   a bare location (`0x` and hexadecimal digits, or decimal digits) in
   the source of the reference before it; an item after the first that
   reads as a location is one, and since no source ID is made of digits
   alone, no item can be read two ways. Research directives are
   recognized and skipped.
2. **Check.** The model must satisfy every property the generated code
   relies on. A property of one line is checked as the line is read,
   the others once the whole table is read; either way the generator
   stops with `TABLE:LINE: message` before it emits anything:
   - names: fields, codes within a field, and members are unique, and
     the `microword_t` members and record members they produce are
     unique and valid C;
   - fields: width 1 to 32, inside one 32-bit word; an enum field at most
     8 bits wide, so that its defined-code table has at most 256 entries
     (the widest enum in the table has 4 bits); enum codes below
     2^width; one 1-bit parity field; the options `when=`,
     `show=always`, `reads=registers` and `writes=registers`, each at
     most once; every
     CLK-CNTL code has a `ticks=` attribute from 1 to 255;
   - read sets: a code's attributes `cond=`, `flow=`, `reads=`, `ticks=`,
     `uses=` and `y=` appear at most once each; `reads=status` and
     `uses=pm` are the only values of the two read-set attributes, and
     `y=a` the only value of `y=`, the research reader's mark on the ALU
     destinations that put the A-port register on the Y bus
     (DP-DESTINATION codes 1, 3 and 10), which it requires at least one
     code to carry. Any
     other attribute is refused, not taken for the first word of the
     meaning, since a misspelt read-set attribute would leave a word
     reading what its read set does not name. A `reads=registers` field
     is at most 6 bits wide, so that `microword_reads()` sets the
     register it names in a 64-bit set through a table with an entry for
     every value the field can hold. It is also present in every word:
     `microword_reads()` reads the decoded field without testing its
     presence, so an absent field's 0 would add register 0 to the read
     set of every word without the field, a read the word does not make,
     which would keep idle skipping from proving a loop that never reads
     register 0. At most one field has `writes=registers`, and that
     field also has `reads=registers`, so the register a word writes is
     always in its read set: a word that writes a register reads it, the
     fact active skipping rests on to take a slot from its log
     (`design-sequencer.md` §6.17);
   - conditions: a `when` names an enum field of at most 5 bits that has
     no condition itself, and values below 2^width;
   - nesting and tiling (invariant I12): two fields can be present in
     the same word unless both are conditional on the same selector with
     disjoint value sets. Any two fields that can be present together
     are disjoint, or one contains the other. The unconditional fields
     that no other unconditional field contains cover each of the 128
     bits exactly once;
   - rules: the bits of a `zero` rule lie in one 32-bit word and its
     condition is a selector condition; a `requires` rule names existing
     unconditional fields and values below their widths; at most 8 of
     each; and no rule repeats an earlier rule's finding: two `zero`
     rules for the same bits share no selector value, and two `requires`
     rules for the same two fields share no premise value, as the
     research reader also refuses (`research/microword-fields.txt`), so
     each fault of a word comes from one rule;
   - members: a name is a valid C member name, a lowercase letter and
     then at most 47 lowercase letters, digits or `_`, and no keyword of
     C or C++; exactly one `select` member; every `recorder` member has
     a `bits=` list; a `field=` member names a field of the same width; a
     `formed=` member names one or more existing fields; a `view` member
     names none; a `bits=` list has at most WIDTH names, all distinct,
     whose constants are unique and valid C;
   - view reads: only a `formed=` member has a `view=` list, which comes
     before its `bits=` list and holds at most 8 reads. Each read names a
     view member, a valid C member name as above, not named by another
     read of the same member, and at most 8 gating fields, each named
     once. Every gating field is one of the member's `formed=` fields,
     so that a gate adds no field to what the member depends on
     (invariant I7). No view member has the C name of one of the
     member's `formed=` fields, since both name members of its input
     structure (section 6.5). The table names at most 32 view members in
     all, one bit each of the read set's `view` mask (section 7.2).
3. **Emit.** The files are produced in table order, so the output is a
   function of the table's bytes alone: no time, locale, host or hash
   order enters it. Each emitter records every file-scope name it
   declares (macros, typedef names, enum constants, objects and
   functions, the fixed ones and the sentinels included) at the point
   where it prints the declaration, with the table line the name comes
   from. The table is refused when two of those names meet: a name
   declared twice in one file, or declared in a header and anywhere
   else, since one translation unit may include all three headers. It
   is refused too when one of them meets a macro that a hand-written
   header the generated files include defines, read from that header's
   `#define` lines, since a macro can replace a generated name
   without a diagnostic. The names checked are thus the names declared,
   with no list of them beside the emitters to fall out of step. The
   record and the check are `tools/gen/declared.c`, which `state-gen`
   shares (`design-state-schema.md` §6.1).
4. **Write.** Each file is written to a temporary name in its target
   directory. Only when all five are written are they renamed into
   place, one after another. A failure before the first rename removes
   the temporaries and exits 1, leaving every committed file as it was.
   A rename fails only on a file-system error; the generator then
   removes the temporaries not yet renamed and exits 1. The files
   renamed before the failure stay replaced, so the tree can hold a mix
   of old and new files, which `make check-generated` names file by file
   until `make generate` succeeds.

The nesting check compares every pair of fields, 1,596 pairs for 57
fields; generation takes milliseconds (estimate). The generator never
recurses and its loops are bounded by the line and field counts.

### 6.2 Decoding

`microword_decode(raw, w)` is straight-line generated code:

1. zero `*w`;
2. extract every unconditional field with a constant shift and mask of
   its 32-bit word;
3. for each conditional field, compare its selector's decoded value with
   the condition's values and extract the field only when one matches;
4. set a fault bit for each present enum field whose value the
   defined-code table rejects, for each `zero` rule whose condition holds
   and whose mask finds a set bit, and for each `requires` rule whose
   premise holds and whose consequence does not;
5. fold the four words into one parity bit with constant shifts and set
   `even_parity` when the result is 0.

A sketch of the output for two fields and one rule:

```c
	w->lit_vert = (uint8_t)(raw->word[2] & 0x7u);	/* LIT-VERT, 64-66 */
	...
	/* CUBE-CNTL-SF, bits 53-55, when LIT-VERT is 1, 2, 3 or 4 */
	if (w->lit_vert == 1 || w->lit_vert == 2 || w->lit_vert == 3 ||
	    w->lit_vert == 4)
		w->cube_cntl_sf = (uint8_t)((raw->word[1] >> 21) & 0x7u);
	...
	/* zero rule 0: bit 52 when LIT-VERT is 1 or 4 */
	if ((w->lit_vert == 1 || w->lit_vert == 4) &&
	    (raw->word[1] & 0x00100000u) != 0)
		w->faults.reserved |= 0x01u;
```

Decoding takes constant time and no memory beyond `*w`, about 21 ns on the
primary host (host measurements §4). It cannot fail and reads nothing but
`*raw`.

### 6.3 Executing a faulted word

The sequencer (`design-sequencer.md`) acts on the faults when it executes
a word, never when the word is written, so a guest may load anything into
the control store and only what runs matters:

- **Even parity** is the microword parity error the board's checker
  reports to the trap logic (companion §2.5, §4.7): a machine condition,
  which traps when traps are enabled and the error mask is clear. An
  unused address holds the all-zero word, which has even parity, so a
  stray branch into one raises this condition (companion §6).
- **An undefined word** raises a modeled stop before the word changes any
  state, and before the sequencer samples the array for it (design §1.2,
  §8.2; `design-sequencer.md` §6.1). The stop record names the address,
  the raw words in the `show` order and `microword_explain()`'s text.

A word can have both. *Recommendation* for `design-sequencer.md`: the
parity condition comes first, because the hardware's checker sees the
word whatever it holds, and the stop applies only if the word would then
execute.

### 6.4 The predecoded control store

The control store keeps, for each of its 65,536 addresses, the raw word
and `microword_decode()` of it. One function writes both, for the loader,
for FEBI writes and for snapshot restore (design §8.2), so the copy is a
derived value nothing else can change (invariant I4).

The copy is a registered fast path, `microword-predecode`, with the
reference "decoding the raw word at each fetch"
(`CM2_FASTPATH_MICROWORD_PREDECODE` in `include/cm2/fastpath.h`). With it
on, a fetch reads the stored decoded word; with it off, the fetch decodes
the raw word. The write funnel keeps the copy either way, so the two runs
differ only in where the decoded word comes from, and the harness's
toggled runs compare them (design §12.1). The copy costs about 6.5 MiB
per control store beside its raw 1 MiB, which the sequencer charges to
the machine's budget.

### 6.5 Formation

**The principle.** A section record holds, member by member, what the
issuing sequencer's output registers capture at the end of the word's
cycle; the three masks instead say what the word did (below). Those registers
drive the processor boards during the next cycle, the one in which the
array executes the bundle (companion §2.5; `design-array.md` §1.3).
Every member that carries a machine value follows from where its
register sits, as one cycle of word w shows:

```text
   edge k                       edge k+1                      edge k+2
     |<----- cycle k: word w ----->|<--- cycle k+1: w's bundle --->|
     |                             |                               |
     |  ALU output (LD-MADDR) ---->| MADDR loads it and drives the |
     |                             |   boards: w's own load        |
     |  Y bus (CHIP-SEL) --------->| chip select loads it and      |
     |                             |   drives the boards           |
     |  w's fields, Y bus, and --->| the INSTR and write-enable    |
     |  odd as it stands in w      |   PALs register these inputs  |
     |  RESET-ODD, TOGGLE-ODD ---->| odd changes at this edge; the |
     |                             |   new value reaches w+1       |
```

Every register captures at edge k+1 at once. MADDR and chip select are
output registers themselves, so what the boards see during cycle k+1 is
what they captured at that edge, w's own load. INSTR and the write
enables pass through registered PALs, which capture their inputs at the
same edge; one input is the odd flip-flop, which also changes at that
edge, so the PALs capture its value from before the change. Hence:

- MADDR and the chip-select register are themselves the output
  registers, so the record holds their values after the word's own
  loads. This is the producer obligation of `design-array.md` §5.1. For
  MADDR it is a strong inference (companion §2.5). In the primary layout
  19,489 words load MADDR, 11,765 of them while issuing a CM operation
  and 7,546 a SPRINT operation only; 145 load chip select, 44 of them
  while issuing READ or STORE (research survey §21, findings 6 and 11).
- The I/O select register is a registered PAL, the IO SEL PAL, and the
  IOCNTL PAL registers the I/O controls on the microcode clock [SEQSCH
  sheet 33], so the record holds the I/O select after the word's own
  load (*inference* `io-select-same-word`, `design-framebuffer.md`
  §5.8). None of the 6.1.04 CM-2 image's 100 words that load the I/O
  select issues an I/O command (research survey §70, finding 5).
- INSTR, the FPU instruction and the write-enable and cube controls leave
  through registered PALs whose inputs are the word's fields, its own Y
  bus and the odd flip-flop (companion §2.5, §2.12, §3.11). The record
  therefore holds the word's fields merged with its own Y bus, and the
  odd flip-flop as it stands during the word. A change the word makes to
  the flip-flop reaches the next word's record. *Inference;* no word of
  the image depends on it: 302 words change the flip-flop, and none of
  them uses it (research survey §21, findings 5 and 11).
- Literal fields come from the decoded word, where an absent field is
  zero, so a field absent under the word's LIT-VERT is zero in the record
  by construction (invariant I2; `design-array.md` §5.1). The FPU
  instruction is formed in formats 4 and 5 only.
- The timing record holds the word's CLK-CNTL, which sets the length of
  the cycle after the word's, the one that executes the bundle (companion
  §2.5, §3.8); the word's REF-CNTL and SYNC-CNTL; and NEW PAGE, which
  the new-page PALs register at the same edge from the word's MADDR load
  and the page mode after the word's own ENC-FLD-A, by the same rule as
  MADDR (`design-sequencer.md` §6.7; *inference* `page-mode-same-word`:
  9 words set a page mode, none while issuing an operation, research
  survey §21, findings 5 and 11).

**The generated function.** `microword_form()` assigns every member in
member order. A `field=` member is a copy of its decoded field; a `view`
member is a copy of the view's member of the same name, and a `formed=`
member its hook's result, each masked to the member's width; a one-bit
member of any kind is then converted to `bool`. A hook receives neither
the decoded word nor the view. For each formed member the generator
emits a static function, `form_NAME()`, that fills the member's input
structure from its member line and calls the hook: the structure
zeroed, then the decoded fields of its `formed=` list, then the view
members of its `view=` list, a gated view member left 0 in a word whose
gating fields are all zero. Each formed member's entry of
`microword_form_members[]` points at its function through `form`
(section 7.3):

```c
/* Fill fp_instr's input structure from its member line; call its hook. */
static uint32_t
form_fp_instr(const microword_t *w, const microword_datapath_t *dp)
{
	microword_form_fp_instr_in_t in;

	bzero(&in, sizeof(in));
	in.lit_vert = w->lit_vert;
	in.lit = w->lit;
	in.fparg_instr = w->fparg_instr;
	if (w->fparg_instr != 0)
		in.ybus = dp->ybus;
	return (microword_form_fp_instr(&in));
}

/* ... one such function per formed member ... */

void
microword_form(const microword_t *w, const microword_datapath_t *dp,
    cm2_section_record_t *record, cm2_timing_record_t *timing)
{
	record->fields.maddr = dp->maddr & 0xfffffu;
	record->fields.fp_instr = form_fp_instr(w, dp) & 0xffffffu;
	/* ... */
	record->fields.cm_op = w->cm_op_sf;
	/* ... */
	record->fields.io_select = (uint16_t)(dp->io_select & 0x3ffu);
	/* ... */
	record->chip_select = (uint16_t)(dp->chip_select & 0x1fffu);
	record->provenance = (uint8_t)(form_provenance(w, dp) & 0x1fu);
	record->inferred = (uint8_t)(form_inferred(w, dp) & 0x7u);
	record->seq_marks = dp->seq_marks;	/* 32 bits wide */
	timing->clk_cntl = w->clk_cntl;
	/* ... */
	timing->new_page = (dp->new_page & 0x1u) != 0;
}
```

**The hooks.** Each formed member has one hand-written hook in
`src/seq/microword_form.c`, whose only argument is the member's input
structure. `microword_form_gen.h` defines the structures, with the
members in the order of the line's lists: a field with its type and
name in `microword_t`, a view member with its name in the view and its
type `microword_view_NAME_t` (section 5.6):

```c
/* Compute member NAME from the sources its member line names. */
uint32_t	microword_form_NAME(const microword_form_NAME_in_t *in);

/* Generated from the member line of instr (section 5.2). */
typedef struct microword_form_instr_in {
	uint8_t			flag;		/* FLAG */
	uint8_t			alu_sf;		/* ALU-SF */
	uint8_t			pmode;		/* PMODE */
	uint8_t			arg_instr;	/* ARG-INSTR */
	uint8_t			cm_op_sf;	/* CM-OP-SF */
	/* the view's ybus; 0 unless ARG-INSTR is nonzero */
	microword_view_ybus_t	ybus;
	/* the view's odd; 0 unless CM-OP-SF is nonzero */
	microword_view_odd_t	odd;
} microword_form_instr_in_t;
```

| Member | Value |
|---|---|
| `fp_instr` | LIT-VERT 4 or 5: LIT<23:0>, XORed with Y<23:0> when FPARG-INSTR is set; otherwise 0 |
| `instr` | `PMODE << 12 \| ALU-SF << 4 \| FLAG`, XORed with Y<15:0> when ARG-INSTR is set; in ROUTE, bit 15 replaced by `in->odd` |
| `fp_ld_stat` | LIT-VERT is 4 |
| `fp_dynamic` | LIT-VERT is 5 |
| `provenance` | the load bits of `in->loads`, and `CM2_PROVENANCE_ALU_BYTE` when LIT-VERT is LIT-32 or FP-NULL and ALU-SF is not 0 |
| `inferred` | `CM2_INFERRED_INSTR_ROUTE_ODD` in a ROUTE whose `in->odd` differs from bit 15 of the merge, PMODE<3> XORed with Y<15> when ARG-INSTR is set; `CM2_INFERRED_STATIC_FPARG_ABSENT` when LIT-VERT is 4 and STATIC-FPARG-INSTR is set; `CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR` when `in->bound_error` is set and CM-OP-SF or SPRINT-OP-SF is not NOP |

The view members, `maddr`, `io_select`, `odd`, `chip_select`,
`seq_marks` and `new_page`, copy what the sequencer computed (section
5.6), and
the opcodes are copies of their fields. Each hook computes its own
member alone: `inferred` computes the merge's bit 15 itself, from PMODE,
ARG-INSTR and the view's Y bus, rather than taking it from the `instr`
hook, so no hook depends on another's result or on the order of the
assignments.

**Where an inference is recorded.** An inference is recorded when a
result depends on it (decision D7 in design §15), when the cycle that
rests on it executes. Formation records nothing: the sequencer forms a
word's records when it runs the word, which under run-ahead can be many
bundles before the array executes them, and a bundle that a stop
discards must leave no entry. Every inference a record rests on
therefore travels in the record, and is recorded when the array
executes the bundle, in issue order on every path (`design-array.md`
§5.2). A discarded bundle records nothing, and run-ahead and lockstep
give the same record and the same strict-mode stop: the producer marks,
the executor records. The marks take two forms:

- An `inferred` bit names an inference whose use the word itself
  implies. Formation sets one where its condition already marks a
  dependent result, because the member's reader uses the bits the
  inference shapes in every word in which the two readings differ. A
  `seq_marks` bit names a reading the sequencer applied in executing the
  word, set where it applied it (section 5.6; `design-sequencer.md`
  §6.13). The array's step driver records every bit of a section's
  `inferred` and `seq_marks` when it executes the bundle.
- A `provenance` bit marks a value that may rest on a contested
  reading, and the value's reader records the inference when its
  result uses the value. On the array side the step driver records
  from the declarations of the cycle's actions and from
  `bundle_fields.c`'s list of the members each part reads, and chip
  select's inference is recorded with the selection's outcome by the
  one function that records it (`design-array.md` §5.2, §6.8).

| Inference | What it shapes | Marked, and recorded, when |
|---|---|---|
| `instr-route-odd` | INSTR<15> in ROUTE | marked by formation in `inferred`, in a ROUTE whose odd flip-flop differs from the bit the merge gives; recorded by the step driver with the bundle, since the array's decode reads INSTR<15> in every ROUTE |
| `static-fparg-absent` | the FPU instruction in format 4 | marked by formation in `inferred`, in a format-4 word with STATIC-FPARG-INSTR set; recorded by the step driver with the bundle, since LD STAT latches the static field in every format-4 word |
| `opcode-ignores-bound-error` | the CM and SPRINT opcodes | marked by formation in `inferred`, when `bound_error` is set in a word that issues an operation, its opcode not NOP; recorded by the step driver with the bundle, since the competing reading, that the opcode PAL suppresses or alters an issued operation, changes what the array or SPRINT executes, and each reads its opcode in every word |
| `next-address-every-format` | the branch address outside format NA | marked by the sequencer in the view's `seq_marks`, when the word's next address comes from the branch-address bus carrying the literal, after the trap logic's selection, under a LIT-VERT other than NA (section 5.6); recorded by the step driver with the bundle, since the sequencer's next state used the address |
| `count-every-format` | the counter load outside format NA | marked by the sequencer in the view's `seq_marks`, when the word loads the counter from that bus under the same conditions; recorded by the step driver with the bundle |
| `maddr-same-word` | `maddr`, by `CM2_PROVENANCE_MADDR` | the array's step driver, in a cycle whose actions read or write memory, or in which a part listed as reading `maddr` acts, and so in every cycle whose decoded row a part can read (`design-array.md` §5.2, §5.5) |
| `chip-select-same-word` | `chip_select`, by `CM2_PROVENANCE_CHIP_SELECT` | the array, with the selection's outcome, wherever the selection decides an observable value: a READ or a status read executes, or a cycle reads COND that a LOADI loaded (`design-array.md` §6.8) |
| `io-select-same-word` | `io_select`, by `CM2_PROVENANCE_IO_SELECT` | the array's step driver, in a cycle in which the I/O part, the one part listed as reading `io_select`, acts (`design-array.md` §5.2; `design-framebuffer.md` §5.8, which owns the entry) |
| `odd-before-change` | `odd`, and INSTR<15> in ROUTE, by `CM2_PROVENANCE_ODD` | the array's step driver, in a cycle whose write enables follow the flip-flop (WE-CNTL 2) or that is a ROUTE, or in which a part listed as reading `odd` acts (`design-array.md` §5.2) |
| `alu-byte-every-format` | INSTR<11:4>, by `CM2_PROVENANCE_ALU_BYTE` | the array's step driver, in a cycle whose opcode reads any of INSTR<11:4>, as a field or as must-be-zero bits, or in which a part listed as reading `instr` acts (`design-array.md` §5.2, §7.2) |
| `page-mode-same-word` | `new_page`, through the page mode it is computed with | marked by the sequencer in the view's `seq_marks`, when the word changes the page mode and the two modes would give different NEW PAGE values (`design-sequencer.md` §6.7); recorded by the step driver with the bundle, since the slot's length uses NEW PAGE (`design-timing.md` §6.3) |

A mark states what the issuing word did, not who reads the value: the
sequencer sets the load bits where it decides the loads and its
`seq_marks` bits where it applies each reading (section 5.6), two
fields decide the ALU byte's bit, and formation's inferred bits follow
from the fields and view members their member line names. No list of
consumers enters formation, so none can fall out of date there. The
array side records in its step driver, from declarations it already
relies on, and in the selection's one recording function; the cost
model records nothing (section 7.8). A reader that does not use a value
records nothing for it. No mask is a hardware value, so all three sit
outside the cycle fields: sections whose words differ only in what they
mark share one decoded cycle, and each section records its own marks
(`design-array.md` §5.1, §5.2).

A load bit records that the word loaded the register, not that the load
changed it. Whether a word loads MADDR, the chip select, the I/O select
or the page mode, or resets or toggles the odd flip-flop, follows from
its fields
and the sequencer's control state, and the sequencer sets the bit where
it decides the load, from nothing else (invariant I13). Each bit is
therefore a fact of the word and the control state alone, which test
programs can state without modeling the registers' old values. The
price is that a load of the value a register already holds is marked
too, and a reader that uses the value records an inference the
competing reading would not have changed. A record can also name
`opcode-ignores-bound-error` for a SPRINT operation that nothing
executes, because SPRINT is unmodeled in the build or, on an engine-test
machine, absent (`design-array.md` §5.8, §7.2): formation knows neither
the build nor the machine, and the step driver records every inferred
bit. These are the over-records of this document's marks, which
decision D7 asks the owning design to list; both err toward naming an
inference that no result needed, never toward missing one.

Strict mode stops at the first recorded inference (`design-array.md`
§7.4), so it stops where a result first depends on one. On recovered
microcode, `maddr-same-word` stops it at the first access through a
MADDR that its own word loaded, as the front-end routines that make one
access do (companion §2.5), and `next-address-every-format` and
`count-every-format` at the first branch or counter load through the
literal outside format NA, which only some routines make (companion
§3.6). `opcode-ignores-bound-error` stops it only at an operation issued
while a bounds comparison fails, which depends on the data. Strict mode
serves test programs and diagnostics written to avoid inferences; on
recovered microcode it names the first dependence.

The sources of the values:

- INSTR: the merge and its XOR [S-UWDEFS, FLAG, ALU-SF, PMODE, ARG-INSTR];
  INSTR<15> from the odd flip-flop under the documentation's "OP6",
  read as ROUTE (*inference,* field table PMODE; companion §3.11).
- The FPU instruction: FP INSTR<23:0> is LIT<23:0>, XORed with Y<23:0>
  under FPARG-INSTR [S-UWDEFS, FPARG-INSTR; companion §3.11], and the
  record carries that whole value in formats 4 and 5. In format 4 its
  bits 23:21 hold the cube controls and bit 20 a reserved bit, as the
  literal does; no word of either image sets them in that format
  (research survey §21, finding 11). The FPU latches the static field
  only under LD STAT and takes the dynamic instruction only while
  `fp_dynamic` is set, so the 0 that `fp_instr` carries in the other
  formats is never used. Which bits the static latch keeps belongs to
  `design-sprint-fpu.md` (a contract, section 7.8).
- STATIC-FPARG-INSTR does nothing on a CM-2. *Inference:* the bit is a
  sequencer change that the CM-200's sequencers have and the CM-2's lack,
  and the cold-boot loader probes for it and loads CM-200 microcode when
  it finds it (research survey §16, finding 45). A CM-2 model must
  therefore answer the probe as a machine without it; the probe's result
  itself depends on the sequencer's D-bus source for the latched static
  field (`design-sequencer.md`).
- The opcodes: the two fields [S-UWDEFS]. The opcode PAL also takes the
  three bound errors, without BOUND-CHK [SEQSCH sheet 32]; whether a
  bound error changes the opcode the boards receive is unknown
  (companion §2.8). The competing reading is that the PAL suppresses or
  alters an operation the word issues; a NOP issues nothing to suppress
  or alter (*inference*). The opcodes are copies of their fields, and
  the `inferred` hook marks `opcode-ignores-bound-error` when the view's
  `bound_error` is set and either opcode is not NOP. The checkers compare
  every word's ALU output, so a NOP word that passes a value outside
  both windows through the ALU sets `bound_error` too, and marking it
  there would name an inference no result used.
- LD STAT and STALL: the LIT-VERT codes [S-UWDEFS, LIT-VERT].
  `fp_dynamic` is STALL's complement, so that 0 is idle (section 5.5).
- The provenance: the sequencer's loads (section 5.6), and the presence
  of ALU-SF in LIT-32 and FP-NULL, a labelled inference (section 5.2).
- The inferred marks: formation's three conditions above. The
  sequencer's marks: the view's `seq_marks` (section 5.6;
  `design-sequencer.md` §6.13).

A hook can read only the fields and view members its own member line
names, the gated ones only under their gates, because its input
structure holds nothing else (invariant I7).
The values themselves cannot depend on another section: formation reads
only its two arguments, and the sequencer calls it once per section with
that section's word and view (invariant I10).

**Recording.** Neither formation nor the sequencer records any of this
document's inferences. The array's step driver records a section's
`inferred` and `seq_marks` bits, and the provenance bits whose values the
section's cycle uses, when it executes the bundle, through `array_record()`
and so through `cm2_inference_exercise()`, the registry's one writer
(`design-array.md` §5.2, §7.4); in strict mode the same call raises the
array's `strict-inference` stop at that bundle. It maps each bit of either
mask to the registry entry of the same name, the bit's name in lowercase
(`INSTR-ROUTE-ODD` to `instr-route-odd`), so no hand-written table pairs the
bits with entries. The selection's recording function records chip select's
provenance bit on the same terms, when the bundle executes (table above). A
stop therefore falls at the bundle that rests on the inference, in issue
order with the array's other stops, however far the sequencer has run ahead.

**Worked examples.** Three synthetic words, each with odd parity. As
`research/ucdecode.rb show` decodes them with the field table, after the
address, the pool index and the words 3, 2, 1, 0:

```text
Example 1, a LOADB in LIT-20: 0000000e 01080f19 96200123 0b00025f
  DP-SOURCE=7(DZ) DP-ALU=3(OR) DP-DESTINATION=9(NOP) DBUS-SRC-SEL=11(LIT)
  LIT=0x96200123 ALU-SF=0x96 INSTR-5=1 CUBE-CNTL-SF=1(SENDREVEN)
  LIT-20-SF=0x123 NA-SF=0x123 COUNT-SF=0x123 LIT-VERT=1(LIT-20)
  LD-MADDR=3(MADDR) FLAG=15 INSTR-0=1 INSTR-2=1 OP=0x2 CM-OP-SF=2(LOADB)
  ODD-PARITY=1 BR-CNTL=0(NOP) SEQ-I=14(CONT)

Example 2, the same in LIT-32: 0000000e 00080f18 96200123 0b00025f
  DP-SOURCE=7(DZ) DP-ALU=3(OR) DP-DESTINATION=9(NOP) DBUS-SRC-SEL=11(LIT)
  LIT=0x96200123 ALU-SF=0x96 INSTR-5=1 NA-SF=0x123 COUNT-SF=0x123
  LIT-VERT=0(LIT-32) LD-MADDR=3(MADDR) FLAG=15 INSTR-0=1 INSTR-2=1
  OP=0x2 CM-OP-SF=2(LOADB) BR-CNTL=0(NOP) SEQ-I=14(CONT)

Example 3, a ROUTE: 001d000e 011a0303 00000000 00000240
  DP-DESTINATION=9(NOP) LIT-VERT=3(NA) FLAG=3 INSTR-0=1
  WE-CNTL=2(LO-ON-ODD) OP=0x6 CM-OP-SF=6(ROUTE) ODD-PARITY=1
  BR-CNTL=0(NOP) SEQ-I=14(CONT) CLK-CNTL=13(9-TICK)
  REF-CNTL=1(NO-REFRESH-ALLOWED)
```

The presence rule shows in what each line lists. ALU-SF, NA-SF and
COUNT-SF are present in LIT-20 and in LIT-32 alike, because the hardware
takes their bits in every format; NA-SF is present in the two LOADBs
although neither branches, since whether the sequencer uses the branch
bus is SEQ-I's business, not LIT-VERT's. CUBE-CNTL-SF and LIT-20-SF are
present in LIT-20 only. In Example 3 the zero fields are left out but
LIT-VERT, BR-CNTL and SEQ-I, which the table marks `show=always`.

| | Example 1 | Example 2 | Example 3 |
|---|---|---|---|
| Datapath view | Y = D = 0x123; MADDR 0x00123 after the load; chip select 0x003 (not loaded); odd 0; no bound error; `loads` MADDR | Y = D = 0x96200123; MADDR 0x00123 (ALU output bits 19:0); chip select 0x003; odd 0; no bound error; `loads` MADDR | MADDR 0x00400 (not loaded); chip select 0x003; odd 1; no bound error; `loads` 0 |
| Record | `maddr` 0x00123, `instr` 0x096F, `cm_op` 2, `cube_cntl` 1, `provenance` MADDR, `chip_select` 0x003, every other member 0 | as Example 1, but `cube_cntl` 0 and `provenance` MADDR and ALU_BYTE | `maddr` 0x00400, `instr` 0x8003, `cm_op` 6, `we_cntl` 2, `odd` true, `chip_select` 0x003, `inferred` INSTR_ROUTE_ODD, every other member 0; timing `clk_cntl` 13, `ref_cntl` true |
| Recorded when the bundle executes | `maddr-same-word`, since the LOADB reads memory at the row | `maddr-same-word`; `alu-byte-every-format`, since a LOADB reads INSTR<11:4> as its sum table | `instr-route-odd`, from `inferred`; nothing from the provenance, which marks nothing: the word loads no register |

In Example 1 INSTR is PMODE 0, ALU-SF 0x96 and FLAG 15: 0x096F, a LOADB
that loads the sum table 0x96 (A XOR B XOR F) and sets the condition
latch from flag 7, ZERO/SINK, inverted (companion §3.11; design §5.3).
Example 2 shows the two overlay rules at once: the cube bits are still
set in the word, yet the record carries NOP because LIT-32 has no cube
field, while the ALU byte reaches INSTR because ALU-SF is present in
every format. In Example 3 PMODE<3> is 0, and the odd flip-flop supplies
INSTR<15>. `research/test-ucdecode.rb` pins the three `show` lines.

### 6.6 Parsing the image

`cm2_cs_image_parse(bytes, size, image, error)` validates the image of
section 5.7 in place:

1. Refuse a size below 12 bytes or above 2,621,452.
2. Read the primary map's count, which must be 65,536, and check that the
   map's 262,144 bytes lie inside the file; the same for the alternate
   map.
3. Read the pool's halfword count h; require h to be a multiple of 8 and
   h / 8 at most 131,072, and the pool to end exactly at the end of the
   file.
4. Check every map entry against the pool's word count, counting the used
   addresses of each layout.

Each step checks its offsets before reading, with arithmetic in `size_t`
on values already bounded by the previous step, so no sum can wrap. The
parse makes one pass over the maps, about 2 ms or less for a recovered
image (estimate), allocates nothing and returns a `cm2_cs_image_t` whose
pointers lie inside `bytes`. `cm2_cs_image_word()` assembles a word from
its eight halfwords: word k is halfword 2k plus halfword 2k + 1 shifted
left by 16.

### 6.7 Parsing the symbol file

`cm2_symbols_parse(bytes, size, symbolsp, error)` works in three steps:

1. **Count.** Refuse a file above 1 MiB, then count its LF bytes; that is
   the number of entries, refused at 0 and above 65,536. A file whose
   last byte is not LF is refused.
2. **Parse.** Allocate the entry array and one name arena of at most
   `size` bytes, then scan line by line with an index that only moves
   forward: `(`, the name, ten numbers each after one space, `)`, LF.
   Each number accumulates in 64 bits and is refused past 10 digits or
   4,294,967,295; each line is refused past 256 bytes before its LF.
   Names are copied with their terminating NUL. Each nonzero dispatch
   code is checked against 4,096 and against a 4,096-bit set of the codes
   already seen, and each address against 65,536.
3. **Index and check.** Sort an index by name and check neighbours for
   a repeated name; sort one index per layout, over the routines present
   there with a nonempty range, by first address, and check that each
   range starts after the previous one ends.

A failure frees everything, sets `*symbolsp` to NULL and reports the line
number (step 2) or the routine's name through `cm2_quote()` (step 3).
The parse is O(n log n) for n entries, a few milliseconds for the
recovered files (estimate), and uses at most about 5 MiB for the largest
file it accepts. `cm2_symbols_find()` looks a name up by binary search;
`cm2_symbols_containing()` finds the routine whose range holds an
address, by binary search over the layout's index.

### 6.8 Layout selection and the layout digest

The layout follows the configured FPU population, as the loader chooses
it: the alternate layout for WTL3164 FPUs, the primary layout for
WTL3132 FPUs and for none (manual §10.3, §15.2; companion §6).
`cm2_layout_for_fpu()` is the one place that rule is written. Because
`cm2-emu boot` derives the layout from the configuration, the layout it
loads cannot mismatch the FPU population.

A layout's digest is the SHA-256 of the 65,536 words the loader writes,
in address order, each serialized as in section 5.1, with 16 zero bytes
for an unused address. It is computed by `cm2_microword_sha256()`, which
the sequencer also uses for the control-store content hash of design
§1.3, so the digest of a layout equals the content hash of a control
store holding exactly that layout, by construction. `cm2_layout_words()`
builds the 65,536 words from an image, and `cm2_layout_digest()` hashes
them with it. One digest serializes 1 MiB and hashes it, 0.43 ms with
the SHA-2 instructions and 1.9 ms without (host measurements §4).

### 6.9 Describing and explaining a word

`microword_describe(w, text, size)` renders a decoded word in the format
of `research/ucdecode.rb show` (`research/ucdecode.rb:1068-1079`): the
present fields in table order, separated by single spaces, each as
`NAME=VALUE`, with `(MNEMONIC)` appended when the value is a defined
code. A value is decimal for fields up to 4 bits and `0x` followed by
lowercase hexadecimal for wider ones. Zero values are left out, except
for the fields the table marks `show=always`, which the generator carries
as `shown_when_zero`: SEQ-I, LIT-VERT and BR-CNTL.

`microword_explain(w, text, size)` renders the faults as clauses
separated by `; `, in a fixed order: the undefined codes, field by field
in table order; the `zero` rules that find a set bit, in table order; the
`requires` rules that do not hold, in table order; and even parity last.
Every value is rendered as `microword_describe()` renders a field of
that width (a bit range counting as a field of its width). The clauses:

| Fault | Clause |
|---|---|
| undefined code | `NAME holds V, which no code defines` |
| reserved bit, one-bit rule | `bit B is set, which SELECTOR V reserves` |
| reserved bits, wider rule | `bits F-L hold X, which SELECTOR V reserves`, X being the bits' value |
| broken constraint | `NAME V requires NAME A, B or C, not W`: the allowed values in ascending order, without repeats, joined as `A`, `A or B` or `A, B or C` |
| even parity | `even parity` |

A word in format 4 with an undefined CLK-CNTL code, bit 52 set, the D bus
taking the literal and even parity explains as follows, on one line,
wrapped here:

```text
CLK-CNTL holds 3, which no code defines; bit 52 is set, which LIT-VERT 4
reserves; DBUS-SRC-SEL 11 requires LIT-VERT 0, 1 or 2, not 4; even parity
```

The research reader prints the same text after each faulted word, as a
comment line (`research/ucdecode.rb:1081-1161`), so the differential test
compares the two tools' faults as well as their fields (section 11.4).
`research/test-ucdecode.rb` pins this example.

Both functions write at most `size` bytes including the NUL and return
the length the full text needs, as `snprintf()` does. The generator
computes the longest text each can produce and emits a `_Static_assert`
that it fits `CM2_MICROWORD_TEXT_MAX` (2,048 bytes), so a caller with a
buffer of that size never truncates, by construction. For the field table
at the SHA-256 section 17 gives, the longest description is about 980
bytes, under LIT-VERT 2 (estimated from the table's names, widths and
mnemonics by a scratch script).

## 7. Interfaces

### 7.1 Build targets and the generator

```text
microword-gen -o root table
```

`microword-gen` reads `table` and writes the five files of section 5.8
under `root`, at their paths relative to the tree's root. It exits 0 on
success and 1 after one diagnostic line, `TABLE:LINE: message` or
`microword-gen: message`. A failure while reading, checking or emitting
changes no file; a failed rename can leave some of the five replaced
(section 6.1, step 4). Its sources are `tools/gen/microword-gen.c`
(options, emitting, writing), `tools/gen/field_table.c` with its
header (reading the table into the model and checking it) and
`tools/gen/declared.c` with its header (the declared-name check); it is
built with the project's warnings and links nothing from `libcm2`.

| Target | Does |
|---|---|
| `make generate` | builds `microword-gen` and runs it with `-o .`, rewriting the generated files in the tree |
| `make check-generated` | runs it with `-o $(BUILD)/generated`, compares each file with the tree's copy by `cmp`, and fails naming every file that differs, with the advice to run `make generate` |
| `make check` | runs `check-generated` beside `check-ascii`, `check-headers` and the suite, as jobs of one parallel list, once the generator is built |

No other target depends on the generator, so an ordinary build never runs
it, and a broken generator cannot break the build (decision D23).

### 7.2 The decoder

`src/seq/microword.h` declares the internal interface, with the generated
types of section 5.3 from `src/seq/microword_gen.h`. Every function is
pure and reentrant: it reads its arguments and the generated constant
tables, and writes only through its output pointers.

```c
/* Decode raw into *w: every field and every fault. Cannot fail. */
void		microword_decode(const cm2_microword_t *raw,
		    microword_t *w);

/* The value of field id in *w; 0 for a field absent from the word. */
uint32_t	microword_field_value(const microword_t *w,
		    microword_field_id_t id);

/* Whether the word has no undefined code, reserved bit or broken rule. */
bool		microword_defined(const microword_t *w);

/*
 * Set field id of *raw to value and return true, leaving every other bit
 * as it was; return false, changing nothing, when value does not fit the
 * field's width. A field set under a LIT-VERT value outside its
 * condition is stored all the same and decodes as absent. For tests and
 * tools.
 */
bool		microword_field_set(cm2_microword_t *raw,
		    microword_field_id_t id, uint32_t value);

/* Set ODD-PARITY so that the 128 bits have odd parity. */
void		microword_set_parity(cm2_microword_t *raw);

/*
 * Render the word as section 6.9 describes, writing at most size bytes
 * including the NUL; return the length the whole text needs.
 */
size_t		microword_describe(const microword_t *w, char *text,
		    size_t size);
size_t		microword_explain(const microword_t *w, char *text,
		    size_t size);

/*
 * Generated: one bit for each view member formation reads, in the order
 * the member lines first name them, their count, and their names by bit.
 */
#define MICROWORD_VIEW_MADDR	0x00000001u
/* ... one constant per view member ... */
#define MICROWORD_VIEW_COUNT	8
/* The size of microword_view_names[]: C has no empty arrays. */
#define MICROWORD_VIEW_SLOTS	8
extern const char *const	microword_view_names[MICROWORD_VIEW_SLOTS];

/* Generated: what a word reads beyond its own bits (5.2, read sets). */
typedef struct microword_reads {
	uint64_t	registers;	/* bit x: register x, by DP-A or DP-B */
	uint32_t	view;		/* MICROWORD_VIEW_ bits: view reads */
	bool		status;		/* the status the word before latched */
	bool		perf_monitor;	/* reads, loads, clears or counts it */
} microword_reads_t;

/* Fill *reads from the table's read-set attributes. Cannot fail. */
void		microword_reads(const microword_t *w,
		    microword_reads_t *reads);

/* Generated when a field has writes=registers: that field's value. */
uint32_t	microword_written_register(const microword_t *w);
```

`microword_reads()` is generated from the attributes of section 5.2 and
is conservative: a word reads nothing it does not report. `registers`
has the bits of the values of the word's `reads=registers` fields;
`status` and `perf_monitor` are set when a field of the word holds a
code with `reads=status` or `uses=pm`. `view` has one generated constant
per view member the table names, `MICROWORD_VIEW_YBUS` and
`MICROWORD_VIEW_BOUND_ERROR` among them, and holds every member a `view`
member copies and every member of a `view=` list whose gate the word
meets, so it says whether the word's records depend on the Y bus or on
`bound_error` (`design-sequencer.md` §6.9). The gates are those that
fill the hooks' input structures (section 6.5), generated from the same
lines, so `view` holds every view member a hook can see in the word.
`MICROWORD_VIEW_COUNT` counts the view members, and
`microword_view_names[]` names them by bit, as the view names them, for
test messages. The array has `MICROWORD_VIEW_SLOTS` entries:
`MICROWORD_VIEW_COUNT`, or 1 for a table that names no view member,
since C has no empty arrays; that one entry is NULL and never read. The
fields of section 5.3's enumeration, `microword_field_id_t`, index the
allowlist of fields idle skipping lets a counting word set
(`design-sequencer.md` §6.9).

An identifier at or above `MICROWORD_FIELD_COUNT` is a bug in cm2, not an
input, and stops the process through `cm2_fatal()`, as an out-of-range
known-file index does (`src/core/assets.c:131-134`).
`microword_field_set()` is the one hand-written function that shifts by a
field's position. The position and width come from `microword_fields[]`,
and the generator guarantees that a field fits its 32-bit word; the
function does not rely on that alone. Before it shifts, it checks its
own precondition, that the width is 1 to 32 and that the bit's offset
within its 32-bit word plus the width is at most 32, and stops through
`cm2_fatal()` when either fails, so no metadata entry can make the shift
undefined. The mask of a 32-bit field is written without a shift by 32.

### 7.3 Formation and inferences

```c
/*
 * Form one section's records from its sequencer's decoded word and
 * datapath view: assign every member of *record and *timing, the
 * three masks included (section 6.5). Records no inference: the array
 * records the marks when it executes the bundle.
 * Reads only its arguments.
 */
void	microword_form(const microword_t *w,
	    const microword_datapath_t *dp,
	    cm2_section_record_t *record, cm2_timing_record_t *timing);

/*
 * Generated: a formed member's form function, which fills its input
 * structure from the word and the view as its member line says and
 * returns its hook's result before masking.
 */
typedef uint32_t	microword_form_function_t(const microword_t *w,
			    const microword_datapath_t *dp);

/*
 * Generated: a view member a member's value depends on, read in every
 * word when ngates is 0, otherwise only in a word in which one of the
 * gate fields is nonzero.
 */
typedef struct microword_view_read {
	const microword_field_id_t	*gates;	/* NULL if none */
	uint32_t			 view;	/* a MICROWORD_VIEW_ bit */
	uint32_t			 ngates;
} microword_view_read_t;

/*
 * Generated: how formation fills each member, indexed as
 * cm2_bundle_members[]: the fields and view members it may read, its
 * form function, and where it lies in its record.
 */
typedef struct microword_form_member {
	const microword_field_id_t	*reads;		/* field= or formed= */
	const microword_view_read_t	*view_reads;	/* NULL if none */
	microword_form_function_t	*form;		/* formed only */
	size_t				 offset;	/* in its record */
	size_t				 size;
	uint32_t			 nreads;
	uint32_t			 nview_reads;
	bool				 in_timing;	/* timing record */
} microword_form_member_t;

extern const microword_form_member_t
    microword_form_members[CM2_BUNDLE_MEMBER_COUNT];
```

The generated `microword_form_gen.h` declares `microword_form()` and the
six hooks, `microword_form_fp_instr()` to `microword_form_inferred()` in
member order, each taking only its member's input structure (section
6.5). `microword_form_members[]` describes each member from its member
line: `reads` lists its `field=` field or its `formed=` fields, and is
NULL for a `view` member; `view_reads` lists a `view` member's own view
member, read in every word, or a formed member's `view=` list with each
read's gates, and is NULL for a member that reads no view member; `form`
points at a formed member's `form_NAME()` and is NULL for the others.
The tests walk it to call each form function and to compare each
member's view reads with `microword_reads()` (sections 11.2, 11.4). This
document's inferences are registry entries owned by it (section 16.2);
each bit of `inferred` and `seq_marks` carries the name of its entry,
and the array maps the bits to the entries by those names
(`design-array.md` §5.2), so formation declares no inference identifiers
of its own.

### 7.4 The bundle

`include/cm2/bundle.h` is the public bundle interface; it includes the
generated `include/cm2/bundle_gen.h` (section 5.5). The contracts:

- A producer sets `clocked`, nonzero and naming only sections below
  `sections`; assigns every member of the section and timing records of
  each section it names, keeping each below 2^width; and leaves every
  other entry zero. Formation assigns and masks every member by
  construction, the sequencer's scheduler sets the mask and zeroes the
  other entries (section 7.8), and the test-program parser checks widths
  against `cm2_bundle_members[]` and the mask against the machine.
- A consumer reads the sections `clocked` names only, compares cycle
  fields with `cm2_cycle_fields_equal()` and never with `memcmp()`, and
  decodes the raw codes it owns in one place (design §4.1).
- The array side reads the section records; the cost model reads the
  timing records; nothing else reads either.

### 7.5 The public microcode interface

`include/cm2/microcode.h` serves `cm2-emu boot`, the native API,
`cm2-dis` and the tests. It is strict C11 and includable from C++, as
every public header is.

```c
typedef enum cm2_layout {
	CM2_LAYOUT_PRIMARY,	/* built for the WTL3132; no WTL3164 */
	CM2_LAYOUT_ALTERNATE,	/* built for the WTL3164 */
	CM2_LAYOUT_COUNT
} cm2_layout_t;

#define CM2_CS_IMAGE_MAX_BYTES	2621452		/* section 5.7 */
#define CM2_SYMBOLS_MAX_BYTES	1048576
#define CM2_MICROWORD_TEXT_MAX	2048		/* section 6.9 */

/*
 * A control-store image parsed in place: the pointers lie inside the
 * bytes it was parsed from, which must outlive it. Read-only to callers.
 */
typedef struct cm2_cs_image {
	const uint8_t	*map[CM2_LAYOUT_COUNT];	/* 65,536 LE pool indices */
	const uint8_t	*pool;			/* nwords words of 16 bytes */
	uint32_t	 nwords;
	uint32_t	 used[CM2_LAYOUT_COUNT];	/* mapped addresses */
} cm2_cs_image_t;

cm2_status_t	cm2_cs_image_parse(const uint8_t *bytes, size_t size,
		    cm2_cs_image_t *image, cm2_error_t *error);
bool		cm2_cs_image_word(const cm2_cs_image_t *image,
		    cm2_layout_t layout, uint32_t address,
		    cm2_microword_t *word, uint32_t *pool_index);

cm2_layout_t	cm2_layout_for_fpu(cm2_fpu_t fpu);
const char	*cm2_layout_name(cm2_layout_t layout);	/* "primary" */
void		cm2_layout_words(const cm2_cs_image_t *image,
		    cm2_layout_t layout,
		    cm2_microword_t words[CM2_CONTROL_STORE_WORDS]);
cm2_status_t	cm2_layout_digest(const cm2_cs_image_t *image,
		    cm2_layout_t layout, cm2_fastpath_set_t fastpaths,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);
cm2_status_t	cm2_microword_sha256(const cm2_microword_t *words,
		    size_t count, cm2_fastpath_set_t fastpaths,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);

size_t		cm2_microword_describe(const cm2_microword_t *word,
		    char *text, size_t size);
size_t		cm2_microword_explain(const cm2_microword_t *word,
		    char *text, size_t size);

/* Where a routine lies in one layout; all four 0 when it is absent. */
typedef struct cm2_routine_place {
	uint32_t	imp_entry;	/* the IMP inline entry, or 0 */
	uint32_t	after_pops;	/* entry after the FIFO pops, or 0 */
	uint32_t	first;		/* first address */
	uint32_t	last;		/* last address; below first: none */
	bool		present;
} cm2_routine_place_t;

/* One entry of a symbol file. */
typedef struct cm2_routine {
	const char		*name;		/* printable, NUL-terminated */
	uint32_t		 properties;	/* the properties word */
	uint32_t		 dispatch;	/* the dispatch code, 0: none */
	cm2_routine_place_t	 place[CM2_LAYOUT_COUNT];
} cm2_routine_t;

typedef struct cm2_symbols cm2_symbols_t;	/* opaque */

cm2_status_t	cm2_symbols_parse(const uint8_t *bytes, size_t size,
		    cm2_symbols_t **symbolsp, cm2_error_t *error);
void		cm2_symbols_free(cm2_symbols_t *symbols);
size_t		cm2_symbols_count(const cm2_symbols_t *symbols);
const cm2_routine_t	*cm2_symbols_at(const cm2_symbols_t *symbols,
			    size_t index);
const cm2_routine_t	*cm2_symbols_find(const cm2_symbols_t *symbols,
			    const char *name);
const cm2_routine_t	*cm2_symbols_containing(
			    const cm2_symbols_t *symbols, cm2_layout_t layout,
			    uint32_t address);
```

The contracts:

- **`cm2_cs_image_parse`** validates as section 6.6 says. On success
  `*image` describes the image; on failure it is zeroed and the status is
  `CM2_ERR_INVALID`, with a message naming the part and the numbers that
  are wrong. It allocates nothing.
- **`cm2_cs_image_word`** returns true and the word at a mapped address,
  or false and the all-zero word at an unused one, the word the loader
  writes there (companion §6). It stores the pool index, or 0xFFFFFFFF
  for an unused address, when `pool_index` is not NULL. A layout or an
  address out of range is a bug in the caller and stops through
  `cm2_fatal()`.
- **`cm2_layout_for_fpu`** returns `CM2_LAYOUT_ALTERNATE` for
  `CM2_FPU_WTL3164` and `CM2_LAYOUT_PRIMARY` otherwise (section 6.8).
  **`cm2_layout_name`** returns `"primary"` or `"alternate"`, the names
  `cm2-dis -L` takes.
- **`cm2_layout_words`** fills `words` with the 65,536 words the loader
  writes for a layout, `cm2_cs_image_word()`'s word at each address:
  the pool word at a mapped address and the all-zero word at an unused
  one. It cannot fail; a layout out of range is a bug in the caller and
  stops through `cm2_fatal()`. `cm2_layout_digest()` hashes the words it
  gives, and so does the sequencer's known-contents table after
  rewriting address 13 (`design-sequencer.md` §6.11), so what a layout's
  digest covers is defined in one place.
- **`cm2_microword_sha256`** hashes `count` words, serialized as in
  section 5.1. `count` is at most `CM2_CONTROL_STORE_WORDS`, and `words`
  may be NULL only when `count` is 0. A larger count is a bug in the
  caller, not an input, and stops through `cm2_fatal()`, so the
  serialization buffer never exceeds 1 MiB. **`cm2_layout_digest`**
  hashes the words `cm2_layout_words()` gives. Both fail only with
  `CM2_ERR_NOMEM`, when the serialization buffer cannot be allocated,
  leaving `*digest` unchanged.
- **`cm2_microword_describe`** and **`cm2_microword_explain`** decode the
  word and render it as section 6.9 says.
- **`cm2_symbols_parse`** parses as section 6.7 says. On success the
  caller owns `*symbolsp` and releases it with `cm2_symbols_free()`,
  which accepts NULL; routine pointers and names stay valid until then.
  On failure `*symbolsp` is NULL and the status is `CM2_ERR_INVALID` or
  `CM2_ERR_NOMEM`.
- **`cm2_symbols_at`** takes an index below `cm2_symbols_count()`, in file
  order; **`cm2_symbols_find`** returns the routine with that name, and
  **`cm2_symbols_containing`** the routine whose range in that layout
  holds the address; both return NULL when there is none.

### 7.6 Machine identity and configuration

The design needs no configuration key of its own. It takes the
machine's identity from what design §1.3 already provides:

- `cm2_input_load()` identifies the image and the symbol file by SHA-256
  against the known-file table, with the roles
  `CM2_INPUT_CONTROL_STORE_IMAGE` and `CM2_INPUT_SYMBOL_FILE` and the
  size limits `CM2_CS_IMAGE_MAX_BYTES` and `CM2_SYMBOLS_MAX_BYTES`. cm2
  loads what it is given, as a real CM-2 would, and warns of what
  contradicts its identity rules; the strict switch turns each such
  warning into a refusal. A file the table does not hold is loaded and
  marked unknown; the tool prints `cm2_input_unknown_warning()`'s text,
  which names the file's SHA-256 and says that results are not backed by
  the checked builds, and anything that records the input's identity
  records it as unknown. `cm2_input_check_config()` reports a known image
  built for another model, such as the CM-200 image the table also holds
  (`src/core/assets.c:43-116`); the tool lists it after a warning that
  names the contradiction and the image's SHA-256. A known file of the
  wrong kind, such as a symbol file given as the image, is refused, strict
  switch or not: no loader could parse it, and it contradicts no machine
  identity.
- The layout follows the configured FPU population (section 6.8).
- A symbol file annotates an image only when it belongs to the same
  build: both are known files whose entries name the same release and
  origin. `cm2_known_file_same_build(a, b)` in
  `include/cm2/assets.h` is that test; the table's three images and
  three symbol files pair up by it (`src/core/assets.c:43-116`). A known
  pair of different builds is listed after a warning that names the
  contradiction and the symbol file's SHA-256. A pair with an unknown
  member draws no such warning, since nothing identifies its build; the
  unknown file has its own.
- The control store's contents are identified by
  `cm2_microword_sha256()` over its raw words (section 6.8). The table of
  known contents, with five digests for each known image and layout, and
  `cm2-assets -K`, which computes them from the user's image, belong to
  `design-sequencer.md` §6.11.
- The field table describes the CM-2 with the rev-4 microcontroller, and
  the configuration accepts no other machine (`src/core/config.c:24-29`,
  `:64-67`), so one table serves every configuration cm2 accepts.
  Another machine's format would be another table and another generated
  decoder, chosen by the configured model.

### 7.7 `cm2-dis`

`cm2-dis` lists a layout of a control-store image. It is the microcode
listing tool and nothing else.

```text
cm2-dis [-FI] [-s symbols] -c config image [range ...]
cm2-dis [-FI] [-s symbols] -L layout image [range ...]
cm2-dis -H [-FI] image
```

| Flag | Meaning |
|---|---|
| `-F` | no fast paths: hash with the reference code only, as `cm2-assets -F` |
| `-H` | print the digest of each layout, `primary HEX` and `alternate HEX` with HEX in lowercase as `cm2_sha256_format_hex()` writes it, and nothing else |
| `-I` | the strict switch: refuse a file that would draw an identity warning (section 7.6) instead of listing it, as `cm2-assets -I` and as `cm2-nano -I` stops at an inference |
| `-L layout` | list the layout `primary` or `alternate` |
| `-c config` | list the layout the configuration's FPU population selects (section 6.8) |
| `-s symbols` | annotate the listing with the routines of this symbol file, which belongs to the image's build (section 7.6) |

The option string is `FHIL:c:s:`. A range operand is `first` or
`first-last`, each decimal or `0x`-prefixed hexadecimal, with
`first <= last <= 65535`; the tool lists the ranges in the order given,
and every address when there is none.

The image is expected to be built for the CM-2, the machine the field
table describes: with `-c`, `cm2_input_check_config()` checks it against
the configuration; otherwise the tool checks the model in its known-file
entry. A known image built for another model, a known symbol file of
another build and an unknown image or symbol file are each listed after
one warning on standard error, `cm2-dis: 'PATH': warning: ` and the
contradiction with the file's SHA-256; under `-I` the same text, without
`warning: ` and ending `; refused under the strict switch`, is the
diagnostic of a refusal, and nothing is listed. The listing is the same
with or without a warning, and `-H` prints the same digests. A CM-200
image is decoded with the CM-2's field table, which need not describe it.

The output is the research tool's `show` output
(`research/ucdecode.rb:1997-2016`). Each address has one line: the
address right-aligned in 5 columns, the pool index in decimal in
brackets, the words 3 to 0 in 8-digit lowercase hexadecimal separated by
spaces, two spaces, and `microword_describe()`'s text; or the address
right-aligned in 5 columns, a space and `unmapped`. After a word with a
fault comes a comment line: `;`, three spaces and `microword_explain()`'s
text. Without `-s`, the listing is byte for byte what the research tool
prints for the same image, layout and addresses, fault comments
included.

With `-s`, further comment lines name the routines. Before an address
comes one line for each routine present in the layout, in the symbol
file's order:

- `; NAME` when the routine's first address is there;
- `; NAME, IMP entry` when its IMP inline entry is nonzero, is there and
  differs from its first address;
- `; NAME, after the FIFO pops` when its entry after the FIFO pops is
  nonzero, is there and differs from its first address.

An entry of 0 names no entry. Each layout of the recovered symbol files
has 102 routines with zero entries (research survey §21, finding 11), and
listing them at address 0 would name entries that do not exist. Dispatch
codes are not printed.

Diagnostics go to standard error as `cm2-dis: PATH: message`, the path
rendered by `cm2_quote_print()`. The tool exits 0 on success and 1 on any
failure, a usage error and a failed write of standard output included,
as `cm2-assets` does (`finish_output()`, `tools/cm2-assets.c:405`). It
writes nothing but its two standard streams: a listing of a recovered
image is historical material, and its user keeps it in `historical/`
(design §2.3).

### 7.8 Other subsystems

| Subsystem | Uses from this design | Owes this design |
|---|---|---|
| `design-sequencer.md` | `microword_decode()` in the control store's one write funnel; `microword_defined()` and the parity fault at execution; the generated code constants in the interpreter; `microword_form()` once per section; `microword_reads()` for idle skipping's read sets; `cm2_microword_sha256()` for the content hash; the `microword-predecode` fast path; the image parser and `cm2_layout_for_fpu()` in `cm2-emu boot`; the symbol file in the native API, which looks macroinstructions up by name (design §9.3) | the datapath view of section 5.6, canonical and computed with the next state it commits, the bounds comparisons, the load bits, `new_page` and `seq_marks` included, each load bit set where its load is decided, `new_page` where a MADDR load is decided and each `seq_marks` bit where its reading is applied, after the trap logic's selection (invariant I13), which its suite checks with a trap taken in a branching word outside format NA, with a branch not taken, and with each in format NA; recording no inference itself, so that what a run records does not depend on its run-ahead; the mask `clocked` and zeroed entries for the sections a bundle does not clock (section 7.4); the stop and the condition of section 6.3 |
| `design-array.md` | `cm2_bundle_t` and the record types; `cm2_cycle_fields_equal()`; `CM2_ARRAY_MAX_SECTIONS`; `cm2_bundle_members[]` for its `bundle_fields.c` check and its test-program parser | the consumer's side of section 7.4: reading the records of the sections `clocked` names only, comparing cycle fields with `cm2_cycle_fields_equal()`, decoding each raw code in its owner; checking `bundle_fields.c` against `cm2_bundle_members[]`; and, as the test-program runner, producing records whose members are canonical, with widths from `cm2_bundle_members[]`, a mask that names only the machine's sections, and zero entries for the others; recording, when it executes the bundle and in issue order on every path, every bit of each section's `inferred` and `seq_marks`, by the registry entry of the bit's name, and `maddr-same-word`, `odd-before-change`, `alu-byte-every-format` and `io-select-same-word` in its step driver, from its actions' declarations and from `bundle_fields.c`'s list of the members each part reads, which it holds each part's decode to; recording `chip-select-same-word` with the selection's outcome; keeping the three masks out of the decoded cycle, so that they never split sections (section 6.5) |
| `design-timing.md` | the timing records, `new_page` among them; `microword_clk_cntl_ticks[]` | the reading that a word's CLK-CNTL times the cycle that executes its bundle (companion §2.5); reducing the sections' CLK-CNTL values in one bundle, one per sequencer, to the length of the one cycle they share; taking `new_page` as the NEW PAGE signal the sequencer computed, and recording none of this document's inferences (section 6.5) |
| `design-sprint-fpu.md` | `fp_instr`, `fp_ld_stat`, `fp_dynamic`, `sprint_op`, `instr` | latching the static field from `fp_instr` only under `fp_ld_stat`, keeping the bits its latch has, and taking `fp_instr` as the dynamic instruction only while `fp_dynamic` is set (section 6.5); deciding whether SPRINT reads INSTR, as `bundle_fields.c` lists it, so that its decode sees INSTR and the array records `alu-byte-every-format` for it (`design-array.md` §5.2, §7.2) |
| `design-febi.md` | nothing directly: UCCSA and UCCSD pass to the sequencer, which owns their semantics (`design-febi.md` §6.2) | every control-store write passed to the sequencer, whose one write funnel stores it |
| `design-snapshot.md` | the raw words as the control store's canonical state | restore through the write funnel, so the decoded copy is rebuilt, never stored |

## 8. Compatibility and migration

cm2 has no microcode decoder, bundle or parser before this design, so no
data, file or user migrates.

- **The field table** carries `member` lines and the read-set
  attributes of section 5.2, which the research reader must accept,
  since it refuses a table with an unknown directive
  (`research/ucdecode.rb:432`); the table and its two readers change
  together, in one commit.
- **Generated files** carry no version of their own: the table and the
  generator are versioned together by the repository, and
  `make check-generated` keeps the committed output in step with both.
- **The bundle.** Consumers compile against the generated types, so a
  changed member is a compile-time event. Test programs, traces and
  snapshots name members, not offsets (`design-array.md` §5.8, §8), and a
  member's change takes the next version of their formats under the
  rules of `design-array.md` and `design-snapshot.md`.
- **Images and symbol files** are identified by content. The CM-200's
  image, a known symbol file of another build and an unlisted build are
  each accepted after a warning, and refused under the strict switch; a
  symbol file from another release parses if it follows the grammar of
  section 5.7.

## 9. Failure handling, diagnostics and debuggability

| Failure | Kind | Detected by | State left | What the user sees |
|---|---|---|---|---|
| malformed image | invalid input | the steps of section 6.6 | `*image` zeroed; nothing allocated | `CM2_ERR_INVALID`, "control-store image: the pool holds 632,249 halfwords, not a whole number of microwords" |
| malformed symbol file | invalid input | section 6.7 | everything freed, `*symbolsp` NULL | `CM2_ERR_INVALID`, "symbol file line 17: a number has more than 10 digits" |
| unknown image or symbol file | unchecked input | `cm2_input_load()`, which marks it unknown | the input, loaded; under the strict switch nothing kept | a warning naming its SHA-256 (`cm2_input_unknown_warning()`), and the run goes on; under the strict switch the same text as a refusal |
| image for another model; symbol file of another build | contradicted identity | `cm2_input_check_config()`; `cm2_known_file_same_build()` | the input, loaded; under the strict switch nothing kept | a warning with `CM2_ERR_MISMATCH`'s message and the file's SHA-256, and the run goes on; under the strict switch the same text as a refusal |
| a known file of another kind than its role, such as a symbol file given as the image | invalid input | `cm2_input_load()` | nothing kept | `CM2_ERR_MISMATCH`, "is the CM-2 paris-ucode.mis symbol file, not a control-store image", strict switch or not |
| allocation failure | resource exhaustion | the symbol parser's and the digest's allocations | everything freed | `CM2_ERR_NOMEM` |
| an undefined word executed | guest misbehavior | `microword_defined()` at execution | the machine before the word | a modeled stop with the address, the raw words and `microword_explain()`'s text |
| a word with even parity executed | guest misbehavior | the parity fault at execution | as the hardware leaves it | the sequencer's parity-error condition (section 6.3) |
| an inference exercised | gap in the sources | the array's step driver, from a record's `inferred` and `seq_marks` bits and from the provenance bits its cycle uses, when it executes the bundle; the selection's recording function for its own | recorded in the machine's inference record, with the executing bundle's cycle; a bundle a stop discards records nothing | the record; in strict mode a modeled stop naming the inference, at that bundle |
| malformed field table | invalid input to the build | the generator's read and check steps | every generated file unchanged | `TABLE:LINE: message`; the generator exits 1 |
| a rename fails while the generator writes | file-system error | `rename()`'s result | the files renamed before it replaced, the rest unchanged, no temporary left | `microword-gen: message`; the generator exits 1, and `make check-generated` names the files that differ |
| stale generated files | build inconsistency | `make check-generated` | none | `make check` fails naming each file |
| identifier, layout or address out of range | bug in cm2 | the accessors' preconditions | process stopped | `cm2_fatal()`'s message |

Library diagnostics never contain a path the library was given, and text
from an input reaches a message only through `cm2_quote()` (design §2.4).
A maintainer inspects microcode with `cm2-dis` and the research tool,
whose output it matches; a stop record carries the decoded explanation,
so a guest's undefined word is diagnosed without a debugger; and the
generated files are readable C whose comments name each field and its
bits. The decoder and formation keep no state and log nothing.

## 10. Security

### 10.1 Trust boundaries

| Boundary | What crosses it | How it is held |
|---|---|---|
| user-supplied image and symbol file | bytes from a path | size limits through `cm2_input_load()`, identity by SHA-256, bounded single-pass parsers (sections 6.6, 6.7), a diagnostic for every refusal |
| guest-written control-store words | any 128-bit value, through the FEBI | a total decoder with no input-driven index or shift (section 6.2); faults become a modeled stop or a machine condition at execution (section 6.3) |
| the sequencer's datapath view | values the guest's data drive: the Y bus, MADDR, chip select, the I/O select | formation masks every member to its width (invariant I3), so no wide value reaches an index on the array side (`design-array.md` §10.2) |
| the field table | the generator's input | a file in cm2's tree, reviewed like code, which the generator still validates completely and refuses on any defect rather than emit wrong C |
| symbol-file names | text that reaches terminals and listings | printable ASCII without spaces or parentheses, enforced by the parser; diagnostics quote it |

### 10.2 Limits

| Input | Limit | Recovered files |
|---|---|---|
| image size | 2,621,452 bytes | 1,788,796 |
| pool words | 131,072 | 79,031 |
| symbol-file size | 1,048,576 bytes | 473,522 |
| symbol entries | 65,536 | 5,751 |
| symbol line; name; number | 256 bytes; 128 bytes; 10 digits | 123; 64; 6 |
| field-table size; lines; line | 1 MiB; 10,000; 1,000 bytes | 46,123; 776; 776 |

Every parser is iterative, and none recurses on anything the input
controls. Parsing is linear in the input, except the symbol file's three
sorts, by name and once per layout, which are O(n log n) in its 65,536
entries at most.

### 10.3 Guest-written words

A guest can load any word into any address. Decoding reads only the
word's four 32-bit words, with constant shifts and masks; tables indexed
by a field value have one entry per value the field can hold; and the
fault masks have one bit per field or rule, sized by `_Static_assert`.
No guest word can make the decoder read outside its tables, allocate, or
loop. Executing an undefined word is a modeled stop, so a gap in the
sources never turns into a guess.

### 10.4 The proprietary boundary

- No routine name is paired with a dispatch or macroinstruction code in
  cm2's tree (invariant I11). Codes come from the user's symbol file at
  run time; `cm2-dis` does not print them; tests look routines up by name
  and keep no expected listing.
- Listings of recovered microcode are kept in `historical/`. Tests that
  need the recovered files read them through `CM2_RUNTIME_DIR` and
  `CM2_CMSS61_F6104_DIR` and are skipped, with a message, when the
  variables are unset (`Makefile`).
- Fuzz seeds and test images are synthetic, made by
  `tests/tools/synthetic-cs.rb` from random words; a corpus seeded from a
  recovered image would be historical material (design §2.3).
- The field table states the format in our own words, with a citation
  for every field and rule, which both readers enforce.

### 10.5 Information flow and residual risks

The design holds no secrets. Diagnostics omit paths and quote input
text; the listing tool prints what its user asked for and writes no file.
Accepted residual risks:

- The research reader and the generator follow one grammar, the table's
  header, so a misreading of the grammar common to both would escape the
  differential test. The crafted tables of section 11.3, which give each
  directive's edge cases to both readers, bound it.
- The generator trusts the C compiler to compile what it emits; the
  generated code is reviewed in diffs like any other code (decision D23).

## 11. Verification and testing

### 11.1 Map of requirements and invariants

| Requirement or invariant | Test |
|---|---|
| F1, I1, I5 | `make check-generated`; the differential test (section 11.4) |
| F2, I2 | the decoder tests: every field under every selector value (section 11.2) |
| F3 | compiling the array side against the generated types; the member metadata test |
| F4, I6, I10 | the formation tests; four sections with different views (section 11.2); the step driver's tests of the marks, run-ahead against lockstep included (`design-array.md` §11.2) |
| F5 | the image tests (section 11.2); the recovered images (section 11.5) |
| F6 | the symbol-file tests (section 11.2); the recovered files (section 11.5) |
| F7 | `tests/tools/cm2-dis.sh`; the differential test, fault comments included |
| F8, I8 | the fault tests, driven by the generated metadata; the differential test of the fault comments; `research/test-ucdecode.rb`'s fault and criterion 2 cases |
| F9 | the dispatch-table words of the recovered images decode without a fault (section 11.5); a word with an illegal CM and SPRINT pair decodes without a fault |
| F10 | the decoder tests, which build their words with `microword_field_set()` |
| N1 | `make check-ascii`; UBSan; the generator tests compile the output with the project's warnings |
| N2, I9 | the parser refusal tests; the fuzz targets (section 11.6) |
| N3, N4 | the `cm2-bench` workloads of section 12 |
| N5 | the Linux build; explicit little-endian reads tested on crafted images |
| N6, I4 | the harness's toggled runs of the sequencer tests |
| N7 | the fuzz targets under ASan and UBSan |
| N8 | the identity tests: an image for the CM-200, a symbol file of another build and an unknown image or symbol file, each accepted with a warning naming its SHA-256 and refused under `-I`; a file of the wrong kind, refused either way |
| I3 | the property tests: hooks with canonical views, records with arbitrary views |
| I7 | the hook prototypes, which take only the generated input structures; the generator's check of the gating fields; the per-member flip property test |
| I11 | review; no test keeps a listing |
| I12 | the generator's checks; the re-encoding property test |
| I13 | the provenance and inferred tests of the formation suite; the sequencer's load-bit, mark and branch-source tests (`design-sequencer.md`) |

### 11.2 Unit tests

In `make check`, run by the harness under every fast-path set:

- **Decoder** (`tests/test_microword_decode.c`). For every field
  identifier, taken from `microword_fields[]` and not from a list in the
  test, and for its lowest, highest and a middle value: build a word with
  `microword_field_set()` under each selector value, decode it, and
  expect the value where the field is present and 0 where it is absent.
  The three worked examples of section 6.5, written out as raw words,
  decode to the fields `research/ucdecode.rb show` prints for them, a
  pinned test that cites the field table.
- **Faults.** For every enum field and every value without a code, both
  read from the metadata, plant the value where the field is present and
  expect its `undefined` bit; for each `zero` rule, set each of its bits
  under each value of its condition, and outside it; for the `requires`
  rule, each premise value with each consequence value; for parity,
  every single-bit change of an odd word.
- **Formation** (`tests/test_microword_form.c`). Each hook, called
  directly with crafted input structures, and its unmasked result checked:
  the INSTR merge with and without ARG-INSTR, ROUTE's bit 15 for both
  values of the flip-flop, the ALU byte in LIT-32 and FP-NULL; the FPU
  instruction in formats 4 and 5 with and without FPARG-INSTR, all 24
  bits of LIT and of the Y bus carried, 0 in the other six formats,
  STATIC-FPARG-INSTR without effect; LD STAT and `fp_dynamic` for all
  eight LIT-VERT values. The provenance: each load bit of the view
  passed through alone and in every combination,
  `CM2_PROVENANCE_ALU_BYTE` in LIT-32 and in FP-NULL with an ALU byte of
  1 and of 0x80 and not with 0, and never in the other six formats. The
  inferred hook: `CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR` for every
  value of either opcode but NOP while `bound_error` is set, and never
  when both are NOP or it is clear; `CM2_INFERRED_INSTR_ROUTE_ODD` in a
  ROUTE for each value of the flip-flop against the merge's bit 15, with
  and without ARG-INSTR and each value of Y<15>, and never outside
  ROUTE; `CM2_INFERRED_STATIC_FPARG_ABSENT` in format 4 with the bit
  set, and never with it clear or in another format; each bit of the
  view's `seq_marks` passed through alone and with the others, and none
  set from the word alone, so that a word whose fields name a branch
  through the literal outside format NA marks nothing when the view, as
  for a trapped or untaken branch, says it took no literal address;
  `new_page` passed through, and set from nothing but the view.
  `microword_form()` copies every `field=` and `view` member and assigns
  every member (records pre-filled with 0xAA bytes); it takes no
  inference record, so it records nothing by construction. The all-zero
  word with the all-zero view forms the all-zero
  record and timing record (section 5.5). Records of four sections
  formed from one word and four views each equal a single-section
  formation (invariant I10).
- **Equality.** `cm2_cycle_fields_equal()` is false when any one member
  differs, true for records that differ only in padding (filled with
  different bytes before their members are assigned), and agrees with a
  member-by-member comparison written in the test.
  `cm2_cycle_fields_hash()` is the same for fields that compare equal,
  padding filled differently included, and, over random fields with one
  member changed, differs in all but a small fraction of cases.
- **Member metadata.** `cm2_bundle_members[]` lists the twenty-two
  members of section 5.2 with their parts and widths; `sizeof` of each
  member's type matches its width class; `provenance` lists the five bit
  names, `inferred` the three and `seq_marks` the readings of
  `design-sequencer.md` §6.13 in its bit order, and bit k of each mask's
  constants is 1 << k for the k-th; the three masks are `recorder`
  members, outside `cm2_cycle_fields_t`.
- **Read sets.** `microword_reads()` reports DP-A's and DP-B's registers
  for random words; `status` for exactly BR-CNTL 8, 9, 10, 12 and 13;
  `perf_monitor` for each code of section 5.2's list and for no other
  code; and, for random words, `view` equal to the union of the view
  reads of `microword_form_members[]` whose gates the word meets, with
  no member of the records `microword_form()` fills changing when a view
  member outside `view` takes another canonical value. The test changes
  each view member by a case of its own, and fails naming a view member
  it has no case for.
- **Image** (`tests/test_cs_image.c`), on images built in the test: a
  valid image; a word whose eight halfwords are distinct, assembled in
  the right order; an unused address returns false and the zero word; and
  each refusal: a size below 12 or above the limit, a map count other
  than 65,536, truncation inside each part, a pool count not a multiple
  of 8 or above 1,048,576 halfwords, bytes after the pool, a map index at
  the pool's word count.
- **Symbols** (`tests/test_symbols.c`): a valid file and its three
  lookups; a marker entry whose last address is below its first; and each
  refusal: a missing parenthesis, nine or eleven numbers, two spaces or a
  tab before a number, an 11-digit number, 4,294,967,296, a 129-byte
  name, a 257-byte line, a CR, a missing final LF, a dispatch code of
  4,096, a repeated name, a repeated code, an address of 65,536, two
  overlapping ranges in one layout.
- **Layout and digest.** `cm2_layout_for_fpu()` for each FPU value; the
  digest of a synthetic image equals SHA-256 of bytes the test serializes
  itself, and changes when one word does.
- **Inferences.** Every bit name of `inferred` and `seq_marks`, in
  lowercase, is the name of a registry entry, each of `inferred`'s owned
  by this document; every entry this document owns has its mark: a bit
  of `inferred` or `seq_marks`, or a provenance bit (section 16.2).
- **Text.** `microword_explain()` names every planted fault, in the
  clause order of section 6.9, and gives section 6.9's example word its
  exact text; both texts fit `CM2_MICROWORD_TEXT_MAX` for a word with
  every fault set and every field at its widest rendering.
- **Listing** (`tests/tools/cm2-dis.sh`), on a synthetic image and symbol
  file: the routine comments for a first address, a nonzero IMP entry and
  a nonzero after-pops entry; no comment for a routine whose IMP and
  after-pops entries are 0 and whose first address is elsewhere; a marker
  routine; fault comments; `-H`; each refusal of the identity rules; and
  a failed write of standard output.

### 11.3 Generator tests

`tests/tools/microword-gen.sh` runs the generator:

- on `research/microword-fields.txt` into a scratch directory, and
  compiles the five files with the project's warnings;
- on each crafted table in `tests/data/microword-gen/`, expecting exit
  status 1, a diagnostic whose message is the text of the table's
  `# expect:` line, whole, and no output file. Each crafted table is an
  edit of the tracked table, the passages it replaces and their
  replacements, which `tests/tools/table-edit.rb` applies; a passage the
  table no longer holds exactly once fails the test, so a crafted table
  never silently stops testing its defect. table-edit.rb also writes the
  edit file's comment lines beside the crafted table, with each
  `{old-line}` of an `# expect:` or `# research:` line replaced by the
  number of the table line where the edit's first old passage starts,
  and both test suites read the expectations from that resolved text; a
  diagnostic that names a table line thus never goes stale when lines
  are added above it, and an unknown placeholder, or an `{old-line}`
  whose passage the table does not hold exactly once, fails the test.
  The tables: overlapping fields, a field crossing a 32-bit word, a gap
  and a double cover in the tiling (two fields present in every word
  that share a bit without nesting, which the nesting check refuses
  before the tiling is checked), a code value of 2^width, a repeated
  field name and code name, two fields mangling to one identifier, a
  field named so that it collides with a sentinel, a `when` on a number
  field, on a conditional field and on a 6-bit field, a `requires` rule
  naming a conditional field, a `zero` rule given twice, a `zero` rule
  for the same bits as another sharing one selector value with it, a
  `requires` rule for the same two fields as another sharing one premise
  value with it, a `member` whose `field=` width differs, a `formed=`
  naming an unknown field, a `formed=` naming no field, a `view` member
  naming a field, a `bits=` list longer than its member's width or
  naming a bit twice, a `recorder` member without `bits=`, two `select`
  members, an unknown directive, a missing citation, a CLK-CNTL code
  without `ticks=`, a 9-bit enum field, a `show` option other than
  `always`, a field option given twice, a code constant equal to a
  formed member's mask constant, a formed member whose hook is named
  like the generated member table, a formed member whose hook is
  named like another member's table of fields read, and a bit constant
  named like a macro of `cm2/microcode.h`, a hand-written header the
  generated files include. For the citations:
  an undeclared source, a source whose ID is not a name and one whose ID
  is decimal digits alone, a
  citation whose first item is a bare location, one with an empty item
  between two commas, one whose reference has a colon and no location,
  and an undeclared source after a decimal location, which must be the
  source that is refused. For the read sets: a code attribute given
  twice, an unknown code attribute, a code's `reads=` other than
  `status`, `uses=` other than `pm` and `y=` other than `a`, a field's
  `reads=` other than `registers` or given twice, and `reads=registers`
  on a conditional field and on a field wider than 6 bits. For the view
  reads: a `view=` list after `bits=`, on a `field=` member and on a
  `view` member, a view member that is no valid name, one that is a C
  keyword, one a member reads twice, one with the C name of one of the
  member's `formed=` fields, a read with an empty gate list, a gate
  naming an unknown field, a gate outside the member's `formed=` list, a
  gate named twice in one read, nine gates in one read, nine reads in
  one list, and 33 view members in the table;
- on each crafted table marked `# accept`, expecting success, files that
  compile, each text its `# holds:` lines give in the generated files,
  and none of the texts its `# lacks:` lines give, compared with blanks
  and line feeds read as one space. The tables: one whose field, code,
  member and bit names have the longest length the reader allows, with
  a 5-bit selector, a field present under all 32 of its values, a
  `requires` rule whose premise lists all 32 and a view read gated by
  both of the longest fields, so that a name or condition cut short,
  even where the C still compiles, fails; one without a
  `reads=registers` field, whose `microword_reads()` names no register
  and has no register table; one with no read-set attribute and only
  ungated view reads, whose `microword_reads()` does not depend on the
  word and marks its word argument unused; one whose members read no
  view member, which declares `MICROWORD_VIEW_COUNT` 0 and a
  `microword_view_names[]` of one NULL entry, and whose generated code
  reads nothing of the view; and one whose citation continues
  `SEQSCH:sheet12` with the decimal location `29`, which both readers
  must read as a location in SEQSCH;
- on each crafted table marked `# no-compile:`, expecting the generator
  to accept it and the compiler to refuse the generated
  `microword_form_gen.c` with a message naming the line's text: a
  mistake only the hand-written headers reveal. The table: a `view=`
  list naming `ybuss`, which the view lacks and for which
  `src/seq/microword.h` declares no type (section 5.6).

`research/test-ucdecode.rb`, which builds its inputs without recovered
material, reads the same crafted tables through table-edit.rb, so the two
readers are held to the same refusals where their checks overlap: a
table whose `# research:` line gives a message must draw that message
from the research reader, and the message must be its `# expect:` text,
so the two readers give one diagnostic for one defect; a table marked
`# research: accept` must be accepted by the research reader as well,
and must also be marked `# accept`, so the two readers accept it alike.
`make check` runs it beside the generator tests.

### 11.4 Differential and property tests

- **Against the research reader.** `tests/tools/microword-diff.sh` makes
  synthetic images of random words with `tests/tools/synthetic-cs.rb`
  (seeded, both layouts mapped, unused addresses included), lists every
  address of both layouts with `cm2-dis -L`, and compares the whole
  output with `ruby research/ucdecode.rb show` byte for byte: the field
  lines and the fault comments, which both tools print in the clauses of
  section 6.9. `cm2-dis` runs without `-s`, so it prints no other
  comment. Each rule is broken in at least one random word in 26
  (estimated from the rules: the rarest, the `requires` rule, needs one
  of 16 DBUS-SRC-SEL codes and five of the 8 LIT-VERT values, 5 words in
  128), so with 65,536 words per layout every `zero` and `requires` rule
  is broken over 2,500 times. The test also checks that the research
  reader's output holds each kind of clause at least once, so the
  comparison of faults is never vacuous. The test runs the research
  reader under Ruby 3.2 or later, which `make check` requires and checks
  for before its first step that runs Ruby (design §2.2).
- **Re-encoding** (invariant I12). For random raw words, writing the
  decoded value of every outermost field back with `microword_field_set()`
  into a zero word gives the raw word.
- **Canonical values** (invariant I3). For random words and canonical
  views, the domain of the sequencer's contract (section 5.6), every
  unmasked hook result, through the member's `form_NAME()`, is below
  2^width. For random words and arbitrary views, non-canonical ones
  included, every member of the records `microword_form()` fills is
  below 2^width.
- **Declared sources** (invariant I7), member by member. For random words
  and canonical views, each formed member's `form_NAME()` is called
  through `microword_form_members[]`; then each bit outside the masks of
  that member's own `formed=` fields and their selectors is flipped in
  turn, the word decoded again and the function called again, and the
  result must not change; then every view member the member's line does
  not name, and every named one whose gating fields are all zero in the
  word, takes random canonical values, and the result must not change.
  Each copied member is checked the same way through `microword_form()`,
  against its own field and its selector, and each view member against
  no field.
- **Predecoding** (invariant I4). The sequencer's tests run with
  `microword-predecode` on and off, by the harness.

### 11.5 Tests with the recovered files

Skipped, with a message, when `CM2_RUNTIME_DIR` or `CM2_CMSS61_F6104_DIR`
is unset:

- both images parse, with the used-address counts of the research
  survey (60,812 and 63,342 for ARC611, §6; 60,809 and 63,339 for tape 2,
  §18.4), and both symbol files parse with 5,751 entries;
- every mapped word of both layouts decodes without a fault, the 1,250
  dispatch-table words of each layout (addresses 50-1,299) among them
  (research survey §18.4, §21 finding 7; F9);
- the differential test of section 11.4 over every address of both
  layouts of both images;
- the layout digests equal the known-contents entries
  (`design-sequencer.md`).

These tests print counts and verdicts only, never a listing.

### 11.6 Fuzzing

| Target | Exercises | Seeds |
|---|---|---|
| `fuzz_cs_image` | `cm2_cs_image_parse()`, then `cm2_cs_image_word()` over every address and the digest of both layouts | synthetic images, valid and each refusal's case |
| `fuzz_symbols` | `cm2_symbols_parse()` and the three lookups | synthetic symbol files |
| `fuzz_microword` | `microword_decode()`, both texts and `microword_form()` with a fuzzed view, asserting canonical members | random words |
| `fuzz_field_table` | the generator's reader and checks | the field table and the crafted tables |

`fuzz_field_table` links `tools/gen/field_table.c`, which needs its own
rule in the `Makefile`, since the fuzz targets otherwise link only
`libcm2`. The checks of section 6.1 bound what any table they accept can
make the generator emit: at most 64 fields, defined-code tables of at
most 256 entries, and at most 8 rules of each kind. Every corpus replays
in `make check` (`Makefile`).

### 11.7 Sanitizers

`make check-asan` and `make check-ubsan` run every test above, as
`CLAUDE.md` requires for the parsers and the microword decoder. The
decoder and formation share no state between threads, so
`make check-tsan` needs nothing of them.

## 12. Performance

**Cost model.** Decoding is about 57 extractions and a dozen fault
checks, straight-line code with no data-dependent branch beyond the
selector comparisons. Formation is fifteen copies, ten of fields and
five of the view, and six hooks of a few operations each. Filling a
hook's input structure adds one copy per source, nine for `inferred`,
the largest, which stay in registers when the hook is inlined into its
`form_NAME()` (estimate). A fetch with
the fast path on is a load from one decoded word. Parsing is linear in
the file, and a digest is a 1 MiB serialization and one SHA-256.

**Numbers.** From scratch stand-ins for the generated code (host
measurements §4: Apple M4 Max, macOS 27.0.1, Apple clang 21.0.0,
`-std=c17 -O2`, 65,536 pseudo-random words, the range of three runs):

| Quantity | Measured | Budget |
|---|---|---|
| decoding one word | 20.0-21.4 ns | 200 ns (N3) |
| forming one section's records | 4.1-5.4 ns | 20 ns (N3) |
| decoded word | 104 bytes | 128 bytes (N4) |
| digest of a layout | 0.43 ms, or 1.9 ms without the SHA-2 instructions | none |

The stand-ins check two `zero` rules where the table has three, form
the four timing members with a page mode in place of `new_page`, a copy
from the view either way, copy no `seq_marks`, and form neither the
provenance nor the inferred mask, whose hook tests
`bound_error`, the opcodes, ROUTE's bit 15 and format 4, computing a
different set of inference conditions of about the same size instead;
each difference is a few operations per word (estimate), far inside both
budgets.

*Estimates* from those numbers: decoding a whole control store at load
takes about 1.4 ms (65,536 words at 21 ns); parsing an image, one pass
over 1.8 MB, a few milliseconds, within its 10 ms budget (N3); parsing a
symbol file, a few milliseconds; the decoded copy, 6.5 MiB. The real
machine issues a bundle about every 190 ns on average (`design-array.md`
§12.1): one section's formation, about 5 ns, is under 3% of that, and
four sections' about 11%, beside an array step of about 345 ns at
8,192 processors to about 2 µs at 65,536 on one thread
(`design-array.md` §12.1; host measurements §21). Build time: the
generator runs in milliseconds and its output, a few thousand lines of
C, compiles in under a second (estimate).

**Benchmark.** Two `cm2-bench` workloads measure this design:
`microword-decode` (decode every word of a synthetic 65,536-word store)
and `microword-form` (form four sections' records from random decoded
words and views). Each reports nanoseconds per word or section with
host, compiler, flags, workload and baseline in its header; the baseline
is host measurements §4. A result above budget fails the review of the
change that caused it, as `CLAUDE.md` requires for the microword
interpreter.

## 13. Portability

The design uses no platform API. Every multi-byte value in a file is read
byte by byte as little-endian, and every digest serializes words
explicitly, so a big-endian host gives the same results. The generated
code uses `<stdint.h>` types, unsigned arithmetic and constant shifts
only, and the generator writes the same bytes on every host. Nothing here
touches `src/platform/`, and the Linux port needs no change in it.

## 14. Dependencies

No new dependency. The generator and the parsers are C17 with the
standard library; hashing uses the vendored FreeBSD SHA-256 through
`cm2_sha256()`. The differential test runs `research/ucdecode.rb` under
Ruby 3.2 or later with its standard library only, a development tool
that design §2.2 lists and `make check` requires.

## 15. Alternatives considered

**A hand-written decoder.** Write `microword_t` and the decoder by hand
from the table. It needs no generator, but it is a second description of
the format beside the table, and the bundle's types, the equality and the
formation skeleton would be third and fourth copies of the member list.
Every table change would need matching hand edits, the very list a
generator makes empty, and a missed edit would show up only where a test
happened to look.

**A Ruby generator sharing the research reader.** Generate the C from
`research/ucdecode.rb`'s `TableReader`, so that one reader serves both
purposes. Design §2.1 makes generators C programs. More to the point, the
research reader would stop being an independent oracle: the differential
test of section 11.4 compares two readings of the table, and with one
reader it would compare a reading with itself. The C reader costs a few
hundred lines, and the agreement between the two readers is checked on
every word of every image.

**Generation at build time.** Run the generator in every build and commit
only the table. The build would depend on the generator working, every
build would run it, and reviewers would never see the code that
executes. Committing the output and checking it in `make check` keeps the
generated code visible in diffs and the build independent of the
generator, at the cost of one `make generate` after each table change,
which `make check` enforces (decision D23).

**A run-time table interpreter.** Keep only metadata and decode by
walking it, extracting each field with a shift taken from the metadata.
The decoder would be smaller, but the shifts would be variable, each one
a guard the generated-C rules require, and the reference path with the
fast path off would walk 57 entries per fetch. The members of
`microword_t`, which hand-written code names, would still have to be
generated, so the generator would not go away.

**An exception for the branch address.** Keep NA-SF under format 3 and
let the sequencer read LIT<17:0> for a branch whatever LIT-VERT says. The
exception would live in code, beside
a table that says the opposite; the counter and the ALU byte would each
need another one; and the research reader would disagree with the C
decoder about the same word. Defining presence as the hardware's gate
turns all three into data.

**Two conditions per field.** Give each field both the overlay the
assembler documents and the formats in which the hardware takes it. Every
reader would have to choose between them, and the choice would differ by
reader. The documented overlay is the assembler's convention, recorded in
`means`; only the hardware's gate decides what a word does.

**A formation language in the table.** Write each formed member as an
expression in the table, such as `instr = PMODE<<12 | ALU-SF<<4 | FLAG ^
ARG-INSTR&Y`, and generate the hooks too. It would need an expression
grammar, a parser and an evaluator or code generator, with tests, to
replace six hooks of a few lines each, and the conditions of the
inferred marks would need a syntax of their own. Hooks are plain C with
direct unit tests.

**Hooks for the datapath members.** Make MADDR, chip select and the odd
flip-flop formed members, each with a hook, and let formation compute
the provenance from the word's fields: LD-MADDR code MADDR,
YBUS-DEST-SEL code CHIP-SEL, ENC-FLD-A's odd codes. The three hooks
would only copy the view, and formation would state a
second time which codes load a register, a rule the sequencer applies
when it loads it; a load the sequencer declined, for a reason of its
own, would still leave its bit set. Copying the values and the load bits
from the view writes the rule once, in the sequencer.

**A deduplicated decoded store.** Decode each distinct word once, about
20,800 in a recovered layout (research survey §21, finding 9), and store
an index per address. It would save about 4 MiB, but the write funnel
would need a hash table and reference counts as guests rewrite words,
and every fetch an extra indirection. Memory is not scarce here.

**A raw bundle.** Put the raw microword and the datapath view in the
bundle and let each consumer form what it needs. Formation would move
into the array side, which design §4.1 keeps a consumer of formed fields,
and the overlay rules and the ARG-INSTR merge would be written once per
consumer.

**Reporting at formation whenever a value could differ.** Each hook
would report its member's inference whenever the member's value could
differ under the competing reading: at every MADDR or chip-select load,
every change of the odd flip-flop, every page-mode setting and every
LIT-32 or FP-NULL word with a nonzero ALU byte. The record would need no
provenance and no reader a recording call. But a run's record would name
inferences that no result used, against decision D7's meaning, and
strict mode would stop at loads that nothing reads, such as the MADDR
load of a word that issues no operation. Reporting only in words that
issue an operation would put a list of consumers into formation, and the
list would be incomplete: a matrix board's configuration EEPROM takes
its address from MADDR too (manual §5.8).

**Carrying the competing values.** Put each contested value's competing
reading in the record, MADDR before the word's load beside MADDR after
it, so that a reader records an inference only when the two readings give
different results. Every record and every queued bundle would carry the
formed registers twice, and each reader would compute its result twice.
The case it removes, a load of the value a register already holds,
costs at most one entry in a run's record, and only where a reader uses
the value.

**Marking a change instead of a load.** Let the sequencer set a load bit
only when the load changes the register, which it can tell, since it
holds both values. That too removes the load of a held value. The bit
would then be a fact of the registers' old values as well as of the
word, which a test program would have to model to state it, and the
sequencer would compare every loaded value with the one it replaces.
The provenance sits outside the cycle fields, so a bit that differed
between sections would split nothing; the load bit is kept because it
is the simpler fact, and the case it adds, a reload of the value a
register holds, is listed among the over-records (section 6.5).

**Recording at formation.** Let formation record the inferences its own
conditions imply as it forms each record, and the sequencer record its own,
with the sequencer stopping in strict mode. The record would need no
`inferred` or `seq_marks` mask. But the sequencer forms words ahead of the
array under run-ahead: a word formed after a bundle that later stops would
leave an entry for a cycle that never executes, so a run's record would
depend on how far the sequencer ran ahead, and strict mode's stop would be
ordered against the array's stops by the depth of the queue. Carrying the
marks in the record and recording them when the bundle executes makes the
record and the stops what lockstep gives, by construction.

**STALL in its own sense, with idle 1.** Keep `fp_stall` and give it the
idle value 1. Every producer of an idle record would then have to set
that one member: the zeroed entries of sections a bundle does not
clock, the test-program defaults and the reset word's record, a list any
further producer
would have to know about. Carrying the complement makes 0 idle for every
member, and the list disappears.

**The FP fields over their own widths.** Form `fp_instr` from FP-S-SF in
format 4, 20 bits wide, and FP-D-SF in format 5. The sources give the
FPU instruction as LIT<23:0>, XORed with Y<23:0>, in both formats; cutting
it to 20 bits in format 4 would be an inference about the static latch,
which belongs to the FPU's design. Carrying the bus value needs no
inference.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| The C reader and the research reader read the table differently | medium | high: a wrong machine that both tools describe consistently to their users | the differential test over random and recovered images; shared crafted tables (sections 11.3, 11.4) |
| A presence inference is wrong, such as the ALU byte in LIT-32 | low | medium: wrong INSTR in 28 words of the image | registered inference, recorded when exercised, stopped in strict mode; a one-line table change regenerates everything |
| MADDR or chip select reach the array one cycle later than formation assumes | low | high: memory accesses at the wrong address | the inference is recorded at every use of a value that its own word loaded; the 1991 routines' structure supports the pairing (companion §2.5; `design-array.md` §5.1) |
| The opcode PAL suppresses or alters an issued operation on a bound error | unknown | medium: an operation the array or SPRINT runs that the hardware would suppress or alter | `opcode-ignores-bound-error`, marked by formation in every word that issues an operation while a bounds comparison fails and recorded when its bundle executes; a PAL equation or a diagnostic that exercises it would settle it (companion §2.8) |
| A reader uses a value that its record's provenance marks and does not record the inference | low | medium: a run's record omits an inference a result used, and strict mode does not stop there | the array records MADDR's, the odd flip-flop's, the ALU byte's and the I/O select's in its step driver, from its actions' declarations and from `bundle_fields.c`'s reader lists, which the decode enforces on every part, and chip select's in the one function that records the selection's outcome; a part reads MADDR's row only in a cycle whose declarations touch memory, where the driver records the use; the cost model reads no marked value (section 7.8); the readers' suites run every bit with a cycle that uses its value and one that does not (`design-array.md` §5.2, §6.8, §11.2) |
| Strict mode stops early on recovered microcode | certain | low: strict runs of the 1991 microcode stop at the first access through a MADDR its own word loaded, or at the first branch or counter load through the literal outside format NA | by design (section 6.5): these are dependences the microcode has throughout; `opcode-ignores-bound-error` adds a stop only where an operation meets a failing bounds comparison; strict mode serves test programs and diagnostics written to avoid inferences |
| A table edit needs a generator feature, such as a field across a word boundary or a selector wider than 5 bits | low | low: the generator refuses the table | extend the generator with the edit; nothing is generated wrong |
| Committed generated files go stale | medium | low | `make check-generated` |
| A symbol file of another release breaks the strict grammar | low | low: the file is refused | extend the grammar when one appears |
| The control-store identity misses the loader's rewrite of address 13 | low | medium: a cold boot that selects another dispatch cycle looks like an unknown build | the known-contents table holds the layout as written and each of the loader's four other dispatch cycles (`design-sequencer.md` §6.11) |

### 16.2 Inferences

The registry entries this document owns (`design-array.md` §7.4). Image
counts are for the 6.1.04 primary layout.

| Inference | Statement | Evidence | Recorded when, by |
|---|---|---|---|
| `next-address-every-format` | the branch-address bus takes LIT<17:0> under every LIT-VERT value | the trap-mux PALs take LIT<17:4> without LIT-VERT [SEQSCH sheet 22]; 101 reachable branch words outside format 3 jump within their routines (research survey §13); the shuffle routines' source asks for it [S-SHUF]; TMC's linker fixes up bits 32-49 in such words (research survey §18.4) | a word whose next address comes from the branch-address bus while the bus carries the literal, after the trap logic's selection, under a LIT-VERT other than NA: marked by the sequencer in the view's `seq_marks` and recorded by the array's step driver when the bundle executes; a branch to a trap vector consumes no literal bit and marks nothing (companion §3.7, §4.7) |
| `count-every-format` | the counter loads LIT<15:0> from the bus under every LIT-VERT value | the counter loads from the bus the branch address uses; 29 LDCT words load it in formats 0 and 1 (research survey §21, finding 3) | a counter load from the branch-address bus while it carries the literal, under a LIT-VERT other than NA: marked by the sequencer in the view's `seq_marks` and recorded by the array's step driver when the bundle executes |
| `alu-byte-every-format` | INSTR<11:4> takes bits 56-63 under every LIT-VERT value, LIT-32 and FP-NULL included | the documentation's equation has no LIT-VERT term [S-UWDEFS]; 28 LOADI words in format 0 need it, 20 of them in a routine whose source names the whole instruction as one constant [S-FLIP] (research survey §21, finding 2); the descriptions of LIT-VERT's codes name the ALU field in format 6, which the field's own documentation leaves out (finding 11) | the array's step driver, in a cycle whose opcode reads any of INSTR<11:4>, as a field or as must-be-zero bits, or in which a part listed as reading `instr` acts (`design-array.md` §5.2); in the image the 28 LOADIs among the 89 format-0 words with a nonzero ALU byte, the other 61 issuing neither a CM nor a SPRINT operation, and no word in format 6 (research survey §21, finding 11) |
| `instr-route-odd` | the documentation's "OP6" is CM opcode 6, ROUTE, so INSTR<15> is the odd flip-flop in ROUTE | ROUTE's bit 15 is ODD [BETA p. 7]; the PAL forming INSTR<15:12> takes the odd flip-flop and the opcode and has a ROUTEOP output [SEQSCH sheet 31]; the March 1987 definition's opcode table gives 6 as ROUTE with bit 15 the ODD flag [DEF5 p. 11]. That definition's equation also required ARG-INSTR for the odd-flip-flop term [DEF5 p. 7]; under it the image's ROUTE words, one of 298 with ARG-INSTR set (research survey §21, finding 9), would almost never take the flip-flop, so the equation the 1991 microcode needs is the documentation's (research survey §24) | marked by formation in `inferred`, in a ROUTE whose odd flip-flop differs from the merge's bit 15, and recorded by the array's step driver when the bundle executes |
| `maddr-same-word` | MADDR loaded by a word is in effect for that word's own nanoinstruction | the MADDR PALs and the instruction PALs are both registered outputs [SEQSCH sheets 29, 31]; the front-end routines that make one access load MADDR in the word that issues it (companion §2.5) | the array's step driver, for a MADDR its own word loaded, in a cycle whose actions read or write memory, or in which a part listed as reading `maddr` acts (`design-array.md` §5.2, §5.5); in the image 19,489 words load MADDR, 11,765 of them with a CM operation, 7,546 with a SPRINT operation only and 178 with neither (research survey §21, finding 11) |
| `chip-select-same-word` | chip select loaded by a word is in effect for that word's own nanoinstruction | the 1991 slice-read routine loads it in the word that issues its second READ [ARC61 tape 2, cm-optional `paris/hardware/common/f6101/common-ucode-uc.lisp`, EXECUTE-READ-32] (`design-array.md` §5.1) | the array, with the selection's outcome, where a selection made from a chip select its own word loaded decides an observable value: a READ or a status read executes, or a cycle reads COND that such a LOADI loaded (`design-array.md` §6.8); in the image the 25 READs among the 145 words that load chip select, the others being 19 STOREs, which do not sample it, and 101 words with neither a CM nor a SPRINT operation (research survey §21, findings 6 and 11) |
| `odd-before-change` | a word's nanoinstruction and write enables take the odd flip-flop as it stood before the word's own change | the outputs are registered at the edge that also changes the flip-flop [SEQSCH sheets 29, 31]; no word of the image depends on it (research survey §21, finding 5) | the array's step driver, when a word resets or toggles the flip-flop, in a cycle whose write enables follow it (WE-CNTL 2) or that is a ROUTE, or in which a part listed as reading `odd` acts (`design-array.md` §5.2); never in the image, where none of the 302 words that change it issues a CM or a SPRINT operation (research survey §21, findings 5 and 11) |
| `page-mode-same-word` | the page mode a word sets applies to that word's own MADDR load | the same pipeline argument as MADDR; the new-page PALs combine the page mode with the row comparison into a registered signal [SEQSCH sheet 29]; no word of the image depends on it (research survey §21, finding 5) | a word that loads MADDR and changes the page mode while the two modes would give different NEW PAGE values: marked by the sequencer in the view's `seq_marks` (`design-sequencer.md` §6.7) and recorded by the array's step driver when the bundle executes; 9 words of the image set a page mode, none with an operation (research survey §21, finding 5) |
| `static-fparg-absent` | STATIC-FPARG-INSTR has no effect on a CM-2 sequencer | the bit is a later sequencer change that the loader treats as marking a CM-200 (research survey §16, finding 45) | marked by formation in `inferred`, in a format-4 word with the bit set, and recorded by the array's step driver when the bundle executes; 1 word |
| `opcode-ignores-bound-error` | the CM and SPRINT operations a word issues reach the boards as the microword gives them, whatever the bounds comparisons say; the competing reading is that the opcode PAL suppresses or alters them | the opcode PAL takes the three bound errors without BOUND-CHK [SEQSCH sheet 32]; what it does with them is unknown (companion §2.8; research survey §16.3, finding 34); a NOP issues nothing to suppress or alter (*inference*) | marked by formation in `inferred`, in a word whose CM or SPRINT opcode is not NOP while a bounds comparison fails, and recorded by the array's step driver when the bundle executes; how often depends on the data, which a static count cannot see |

### 16.3 Open questions

No question remains open in this document. The three it raised are
answered where they belong:

1. **Control-store identity after the loader's rewrite.** The
   known-contents table holds, for each known image and layout, the
   digests of the layout as written and of the loader's four other
   address-13 variants, all computed with `cm2_microword_sha256()`
   (`design-sequencer.md` §6.11; companion §6).
2. **Bounds checks in words that load nothing.** The checkers compare
   the ALU output in every word with BOUND-CHK alone gating the error,
   the dispatch-table words included, under the sequencer's inference
   `seq-bounds-model`; cold boot's windows make every dispatch pass
   (`design-sequencer.md` §6.7).
3. **The page mode in the timing record.** The record carries NEW PAGE,
   which the sequencer computes from the row lines and the page mode,
   instead of the page mode itself (`design-timing.md` §5.3;
   `design-sequencer.md` §6.7).

## 17. References

cm2's own documents:

- [design.md](design.md): §1.2 and §1.3 (gaps and identity), §2.1 to §2.4
  (constraints), §3 (structure), §4.1 (the bundle), §8.2 (control store
  and decoding), §9.3 and §9.4, §12.1 and §12.4, §15 (decisions D2, D7,
  D10, D23).
- [design-array.md](design-array.md): §1.3, §5.1 (the bundle's
  array-facing fields and the producer's obligations), §5.2, §5.8 (test
  programs), §7.1, §7.3, §7.4 (the inference registry), §8, §10.2,
  §11.2, §12.1.
- [cm2-manual.md](cm2-manual.md): §10.3 (loading microcode), §12.1
  (dispatch codes), §15.1 to §15.3 (the image and the symbol file).
- [cm2-manual-microcode.md](cm2-manual-microcode.md), the companion: §2.4
  (the two high micro-address bits), §2.5 (the pipeline register), §2.8
  (MADDR and bounds), §2.12 (what the sequencer drives), §3.6 (the literal
  and its overlays), §3.8, §3.11 (array fields and the nanoinstruction),
  §3.12, §4.4, §4.7, §6 (loading the control store), §8.2.
- [research-survey.md](research-survey.md), dated records: §6, §13 (the
  layout's recovery and gate G1), §16 (finding 45), §18.2, §18.4 (the
  round trip through TMC's assembler), §21 (the image checked for this
  design; finding 9, its counts; finding 11, its re-check), §24 (the March
  1987 microword definition).
- [host-measurements.md](host-measurements.md) §4, 2026-10-22: the
  decoder, formation and digest stand-ins.
- [microcode-provenance.md](microcode-provenance.md): the images'
  provenance.
- [style.md](style.md): layout, naming, comments, flags.
- `research/microword-fields.txt`, the field table, at SHA-256
  `e247b66bae9b4bc88174f0ed395516f059919977e1c84ebe0558ba8f79d0e06c`,
  with its sources S-UWDEFS, S-CMASM, S-LINK, S-SHUF, S-FLIP and S-BAND;
  `research/ucdecode.rb` at
  `dea9a63fe887a6149f8e01300e8dda83266fe517f52e9ec0baf4cb2e09843ae0`;
  `research/test-ucdecode.rb`, its test.

Historical sources, as the manual identifies them (manual, References):

- [S-UWDEFS] Thinking Machines, `rev-4-uwdefs-ram.sbin4`, the microcode
  assembler's field definitions, CMOST 6.1.1 (ARC611
  `cm-optional/uc-assembler/beta/f6101/`), SHA-256
  `baf280b63bbdb56feee44c6c90e5142dccd94a3895bc241812e8d75573f5f3b0`;
  the manual's rev-4-uwdefs; cited by the file offset of each field's
  definition.
- [SEQSCH] Thinking Machines, CM-2 sequencer board schematics, rev 4,
  44 sheets, June-September 1987, archive.org item
  thinkingmachines00unse_0 (SHA-256
  `e6df0ee2f60df9a2fc46ef449ce6529449acf4072e4a3a24afc4b514cc4273e7`);
  cited by sheet.
- [BETA] Chip specification for the Connection Machine chip, version
  Beta, `chip-specification.lisp.139`, listing of 19 January 1987,
  signed "brewster, danny, george and guy" (by the manual's inference
  Brewster Kahle, W. Daniel Hillis, George Robertson and Guy L. Steele
  Jr.), archive.org item 06Kahle001103 (SHA-256
  `b1e05e1934a25132caa752358555864937943bc873078d258b5acdfaed5d4489`);
  cited by PDF page.
- [DEF5] Mahesh Ganmukhi and Jim Lalone, the micro-instruction
  definition of the Beta machine's microcontroller, `buc_uw.def5`,
  printed 27 March 1987, in the notebook archive.org item 06Kahle001793
  (SHA-256
  `dc43391f5041d3dd0bfdc0c35b734e378b94a40d34f4af6ab2325c42586ae50e`);
  cited by the listing's own page number, as the manual's References
  state.
- [ARC611] Bitsavers `cmss611.zip`, CMOST 6.1.1:
  `extracted/cm-runtime-6104/microcode-cm2/paris-ucode.cs` (SHA-256
  `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e`) and
  `paris-ucode.mis`
  (`92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e`);
  `etc.sun4/coldboot-paris`, static analysis.
- [ARC61] Bitsavers `cmss61.zip`, CMSS 6.1, tape 2: the build in
  `macrocode/cm2/paris/f6104/` (`paris-ucode.cs`
  `c08be7521c057f4c230775fca6e2580650f98ad6a97f97973d2cbd2df30e1150`,
  `paris-ucode.mis`
  `d3808ed97ccacd9ad06b01fc567ad1d73b3ea19e6000df3e2746749ad44d438a`), and
  the `cm-optional` sources the field table cites, among them
  `paris/hardware/common/f6101/common-ucode-uc.lisp` (EXECUTE-READ-32),
  `paris/hardware/random/f6102/transpose.lisp` [S-FLIP] and
  `shuffle-and-transpose-uc.lisp` [S-SHUF].
- [IDT410] Integrated Device Technology, *IDT49C410/A 16-Bit CMOS
  Microprogram Sequencer*, DSC-9014/2, April 1990, in the *1990 IDT Logic
  Data Book*; cited by the page of the manual's 13-page extract.

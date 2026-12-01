# Evidence map

This document maps what cm2 knows about the CM-2 to the evidence for
it. For each fact or behaviour that the emulator rests on, or that a
research record set out to establish, it names the source that states
it, the independent witnesses that corroborate it, how confident the
project is in it, the research record that checked it and the manual
section that states it in full. It is written for a developer or
researcher new to the project.

It is a map, not a second manual. A row identifies a fact briefly, in
our own words, and the manual section it points to states the fact
with its citations. The map records no measurements of its own: every
number in it is in the manual section or the record its row cites. It
changes when the manual or a research record changes, and a row's
confidence changes only through a manual edit or a research record
that supports the change.

## Contents

- [How to use the map](#how-to-use-the-map)
- [Conventions](#conventions)
- [Confidence levels](#confidence-levels)
- [Witnesses and independence](#witnesses-and-independence)

1. [Kinds of evidence](#1-kinds-of-evidence)
2. [Organization, partitions and the Nexus](#2-organization-partitions-and-the-nexus)
3. [The processor chip](#3-the-processor-chip)
4. [Memory](#4-memory)
5. [ECC and the flipper](#5-ecc-and-the-flipper)
6. [SPRINT and the FPUs](#6-sprint-and-the-fpus)
7. [Communication](#7-communication)
8. [The sequencer and the microword](#8-the-sequencer-and-the-microword)
9. [Timing and clocks](#9-timing-and-clocks)
10. [The front-end interface](#10-the-front-end-interface)
11. [I/O and the front-panel lights](#11-io-and-the-front-panel-lights)
12. [The microcode layer](#12-the-microcode-layer)
13. [System software](#13-system-software)
14. [Machine variants and identity](#14-machine-variants-and-identity)
15. [The weakest points](#15-the-weakest-points)

## How to use the map

- **From a fact to its evidence.** Find the subsystem's section and the
  row. The Primary source and Corroboration columns name the sources;
  the Record column names the research-survey findings that read or
  measured them; the Manual column names where the fact is stated in
  full.
- **From a subsystem to its weakest points.** Read the Confidence
  column, and the paragraph "Where cm2 depends on it" after each
  section's tables, which names the design-document sections and
  inference-registry entries that rest on the weaker rows. Section 15
  ranks the weakest points across the machine and says what evidence
  would settle each.

The other documents keep their roles:

- **Facts.** The facts, with their sources, are in the
  [reference manual](cm2-manual.md) and its
  [microcode companion](cm2-manual-microcode.md).
- **Measurements.** The measurements, with their dates, hosts, methods
  and tool versions, are in the [research survey](research-survey.md)
  and in [host measurements](host-measurements.md).
- **Procedures.** The procedures are in
  [research methods](research-methods.md).
- **Microcode provenance.** Where the microcode images came from, and
  how TMC's own tools rebuild them, is told in
  [microcode provenance](microcode-provenance.md); this map points there
  rather than repeating it.
- **The original proposal.** Its claims are reviewed in
  [claims-review.md](claims-review.md).
- **cm2's own readings.** The readings cm2 takes where the sources are
  silent are registered in the design documents' inference tables,
  [design-array.md](design-array.md) §16.2,
  [design-microword.md](design-microword.md) §16.2,
  [design-router.md](design-router.md) §16.2,
  [design-sprint-fpu.md](design-sprint-fpu.md) §16.2 and
  [design-fpu.md](design-fpu.md) §16.2.

## Conventions

- **Citations.** Sources are named by the keys of the manual's
  [References](cm2-manual.md#references):
  - **BETA p. 7** is a PDF page of the scan the References entry
    identifies;
  - **SEQSCH sheet 31** is a schematic sheet;
  - **DEF5 p. 18** is a page of the DEF5 listing's own numbering,
    which its References entry relates to the PDF pages of the
    notebook BETA-NB;
  - **ARC611 `sys/cmreg.h`** is a path in a recovered archive;
  - **HUDSONPH 32907926133** is a photograph of the album the
    References entry identifies, by its number.
- **Cross-references.** "manual §5.3" is a section of the reference
  manual, "manual §22 Q3" question 3 of its open questions and "App. A"
  its Appendix A. "Companion §3.11", shortened to "comp. §3.11" in
  tables, is a section of the microcode companion. "Methods §4.4" is a
  section of research methods, "provenance §8.3" one of microcode
  provenance, "survey §19" one of the research survey and "host
  measurements §3" one of host-measurements.md.
- **Archives** are named as in the manual and in microcode provenance:
  - ARC61 is Bitsavers' `cmss61.zip`, ARC611 `cmss611.zip` and ARC612
    `cmss612.zip`;
  - a "tape 1" path is relative to the `cm-required` tree of CMSS 6.1
    tape 1;
  - a "tape 2" path is relative to the `cm-optional` tree in file 2 of
    tape 2;
  - both tapes are in ARC61;
  - a file named without its directory, such as tape 2 `ecc.lisp`, has
    its full path in the manual section the row cites.
- **Names for sources.**
  - **TMC** is Thinking Machines Corporation.
  - **rev-4-uwdefs**, a References key, is the microword field
    documentation of TMC's 1991 microassembler: each field's position,
    width, codes and documentation string.
  - **The 1991 definitions** are the chip and board definition files on
    tape 2 under `defs/beta/f6101/`.
  - **The 1991 software** is TMC's CMSS 6.1 software as it survives: the
    sources on tape 2, and the compiled files, microcode images, symbol
    files and executables of ARC61, ARC611 and ARC612.
  - **The image** is ARC611's CM-2 control-store image,
    `microcode-cm2/paris-ucode.cs` of runtime 6104, the image the
    companion describes.
- **Records.** The Record column cites these sections of the research
  survey: [§2](research-survey.md#2-established-facts),
  [§3](research-survey.md#3-recovered-artifacts),
  [§5](research-survey.md#5-gaps-found-during-this-check),
  [§6](research-survey.md#6-measurements-on-the-microcode-image),
  [§7](research-survey.md#7-sources-read-after-sections-1-5),
  [§9](research-survey.md#9-sources-for-a-full-system-front-end),
  [§10](research-survey.md#10-the-gate-fe-spike),
  [§11](research-survey.md#11-cm-system-software-on-the-600mp-model),
  [§13](research-survey.md#13-the-microword-layout-gate-g1),
  [§14](research-survey.md#14-source-search-for-sequencer-processor-chip-and-fpu-documentation),
  [§15](research-survey.md#15-microword-table-checked-against-the-schematics-and-the-beta-specification),
  [§16](research-survey.md#16-traps-router-nexus-febi-clock-and-assembler-rules-from-tmc-sources),
  [§17](research-survey.md#17-lucid-common-lisp-the-fasl-loader-a-running-copy-and-the-corpus-check),
  [§18](research-survey.md#18-the-microcode-image-rebuilt-with-tmcs-own-assembler),
  [§19](research-survey.md#19-the-1991-beta-definitions-and-the-6104-image-checked-for-the-array),
  [§20](research-survey.md#20-other-cm-1-and-cm-2-emulators),
  [§21](research-survey.md#21-the-6104-image-and-tmcs-definitions-checked-for-the-microword-decoder),
  [§22](research-survey.md#22-the-macroinstructions-cold-boot-issues),
  [§23](research-survey.md#23-the-memory-address-mapping),
  [§24](research-survey.md#24-the-march-1987-beta-microword-definition-the-seminar-slides-cm-chip-tests-and-the-idt7201a),
  [§25](research-survey.md#25-the-front-panel-lights),
  [§26](research-survey.md#26-febi-and-nexus-registers-checked-against-the-sources),
  [§27](research-survey.md#27-the-6104-image-and-the-clock-sheet-checked-for-the-sequencer-design),
  [§28](research-survey.md#28-macroinstruction-fixtures-for-stage-3-cold-boots-calls-the-fifo-loop-back-and-cmis-through-imps),
  [§29](research-survey.md#29-where-the-configured-memory-size-takes-effect),
  [§30](research-survey.md#30-two-microcode-readings-behind-registered-inferences-and-what-reads-microword-bit-124),
  [§31](research-survey.md#31-fifo-limits-the-fifo-reset-and-bus-timeouts),
  [§32](research-survey.md#32-the-same-word-conflict-stops-in-the-recovered-control-stores),
  [§33](research-survey.md#33-tmcs-diagnostics-for-the-shift-register-scratch-memory-and-performance-monitor),
  [§35](research-survey.md#35-the-cm-configuration-files-read-from-the-6104-programs),
  [§36](research-survey.md#36-cold-boots-macroinstruction-sequence-replayed-on-the-booted-machine),
  [§37](research-survey.md#37-the-search-for-the-cm-system-administrators-guide-and-five-bitsavers-documents-on-the-configuration-files),
  [§38](research-survey.md#38-the-sequencers-upper-bounds-inclusive-on-the-1991-boards),
  [§39](research-survey.md#39-tmcs-matrix-board-status-tester-and-the-memory-part-code),
  [§40](research-survey.md#40-the-router-heart-and-the-routers-other-stages-read-from-tmcs-testers-and-the-1991-router-microcode),
  [§41](research-survey.md#41-the-base-tapes-runtime-file-its-lost-records-and-the-programs-the-611-patch-does-not-replace),
  [§42](research-survey.md#42-the-base-tapes-runtime-file-its-three-readings-merged),
  [§43](research-survey.md#43-qemu-1112-reads-backingnull-in-keyval--blockdev-as-a-node-name),
  [§44](research-survey.md#44-sprint-and-the-fpus-the-1991-definitions-the-6104-image-and-the-data-sheets-read-for-the-sprint-and-fpu-designs),
  [§45](research-survey.md#45-the-argument-mask-register-40-in-the-6104-image-and-cold-boot),
  [§46](research-survey.md#46-the-news-x-and-y-address-lengths-cold-boot-writes-to-scratch-ram),
  [§47](research-survey.md#47-cold-boots-last-host-steps-and-the-reload-read-for-the-replay-and-the-replay-run-to-the-tables-end),
  [§48](research-survey.md#48-the-sends-request-write-and-delivery-read-from-the-1991-router-microcode-and-measured-on-recorded-runs),
  [§49](research-survey.md#49-the-routers-ejector-and-its-parity-check-read-from-tmcs-send-schedules-and-component-testers),
  [§50](research-survey.md#50-the-ejector-and-the-second-latch-check-on-the-full-system-router-narrow-rt-and-cmverifys-basic-routing),
  [§51](research-survey.md#51-the-route-under-parity-command-8-at-vp-ratio-4-sprints-overwrite-send-and-the-stores-cube3),
  [§52](research-survey.md#52-four-ganged-sequencers-through-the-nexus-the-attach-cold-boots-per-sequencer-set-up-and-the-reads-a-65536-processor-machine-needs),
  [§53](research-survey.md#53-the-cabinet-its-lights-the-datavault-and-the-room-measured-on-photographs),
  [§54](research-survey.md#54-cmverifys-clock-calibration-on-the-full-system-and-the-650-mhz-reading),
  [§55](research-survey.md#55-cold-boots-write-at-chip-select-0x1000-on-a-machine-of-128-boards),
  [§56](research-survey.md#56-cmverify-on-the-full-system-with-and-without-its-hot-board-check-and-the-loadis-that-follow-the-check-addressed-to-a-boards-status-register)
  and [§57](research-survey.md#57-the-wtl3164-data-sheet-read-against-the-wtl3164-model).
- **Tables.** Every subsystem section has one or more tables with six
  columns:
  - *Fact or behaviour*: enough to recognise the fact.
  - *Primary source*: the source that states it. For an Inference it
    begins "derived from" and names the sources the inference is drawn
    from; "-" means that no source bears on it.
  - *Corroboration*: each independent witness that agrees, with what it
    shows, or "none". A source named without a label is a witness
    independent of the primary source: a drawing or a data sheet, or
    TMC's statements where the primary source is of another kind
    (sometimes introduced as **TMC's statements:**). The words used
    there:
    - **used by** introduces the shipped software's use of the
      behaviour, a witness of its own (see [Use](#use)); a list of uses
      that ends "one use" counts once;
    - **also:** introduces what agrees but adds no witness: further TMC
      documents when the primary source is TMC's, our measurements of
      the files, and runs under QEMU;
    - **for:** and **against:** introduce, in a Conflicting row, the
      sources on each side.

    After "none;", unlabelled text says what bears on the fact without
    being a witness: a hint, an argument, or a use that the rules below
    do not count. In a Direct or Direct, run row the cell names other
    artifacts or methods that agree, such as what a run under QEMU
    showed ("observed under QEMU"); they never make a software fact
    Corroborated.
  - *Confidence*: one of the nine labels below.
  - *Record*: the research-survey findings that checked it. "f. 6" is
    finding 6 of the section named before it and "obs. 4" observation 4
    of §15. Survey §16 numbers its findings 1-51 across its
    subsections, so they are cited as "§16 f. 34". "Host measurements
    §3" is a dated record in host-measurements.md. A "-" means that no
    record holds the fact beyond the manual's citations.
  - *Manual*: the manual section, the companion section ("comp."), or
    an open question ("Q15"). A backquoted name such as `section-halves`
    is an entry of an inference registry, design-array.md §16.2,
    design-microword.md §16.2, design-router.md §16.2,
    design-sprint-fpu.md §16.2, design-fpu.md §16.2 or
    design-partitions.md §16.2, for a reading that the manual does not
    state. A "-" means that neither states it.

  A row that needs explanation has a note under its table.
- **Labels**, as in the manual. *Inference:* marks a conclusion that no
  source states. *Unknown:* marks something that no source settles.
  *Note:* marks a remark about a source.
- **Proprietary material.** Nothing here is text from TMC, from Sun, or
  from Lucid. File, routine and field names appear only as identifiers.
  Which opcode or dispatch code selects which routine is recorded in
  the symbol file, `paris-ucode.mis`, and is not repeated here
  [companion §7].

## Confidence levels

The Confidence column uses nine labels. Seven rate facts about the
machine; two rate facts about TMC's software and files.

| Label | Rates | Meaning |
|---|---|---|
| Corroborated | the machine | witnesses of two or more independent kinds agree (next section) |
| Single source | the machine | one witness states it, or the shipped software depends on it (use) and nothing states it; nothing contradicts it |
| Inference | the machine | no witness states it or depends on it; it is derived from sources, and the manual labels it *Inference* |
| Inference (cm2) | the machine | a reading that cm2 takes and registers in a design document's inference table but that the manual does not state; the Manual cell names the registry entry |
| Conflicting | the machine | sources disagree, or two passages of one source do; the row says which reading the manual adopts |
| Conflicting, resolved | the machine | a disagreement that a later revision of the disagreeing source, or a witness of another kind, settles; the row names what settles it |
| Unknown | the machine | no source settles it; manual §22 and the design documents' open questions list these |
| Direct | software and files | the program or the file is itself the evidence: read from its source, by static analysis of the binary or by measuring the file |
| Direct, run | software and files | shown by running TMC's programs under QEMU, with or without a reading of the program |

Rules for applying them:

- **Agreement.** Several TMC documents that agree are one witness.
- **Disagreement.** Two passages disagree when they give different
  values, or when one gives a complete list that leaves out a case the
  other states. The reading a resolved conflict adopts has only the
  confidence of the sources behind it. Another sheet or passage of the
  same document set does not settle a conflict.
- **Merged rows.** A row that states several facts takes the level of
  its weakest part, or is split, or its weaker part goes to a note. For
  this rule the machine levels rank, strongest first: Corroborated;
  Single source; Conflicting, resolved, whose reading one source
  contradicts; Inference; Inference (cm2), which the manual does not
  state; Conflicting, whose reading one source contradicts and nothing
  settles; Unknown, which has no settled reading.
- **The manual's labels.** The manual also labels as inferences a few
  readings that the map counts as Single source by use; those rows say
  so.
- **Software facts.** Reading a program and running it are two methods
  applied to one artifact, so they make a fact Direct or Direct, run,
  never Corroborated, and neither shows what the hardware does. A
  software fact read only from names, or from a disputed reading, is an
  Inference or Conflicting like any other.

These labels differ from the companion's "established"
[companion §8.2], which also covers a fact that one primary source
states. A fact the companion calls established can be Single source
here.

## Witnesses and independence

A fact about the hardware is Corroborated when witnesses of different
kinds agree. These are the kinds:

1. **TMC's statements.** Everything TMC wrote about its machine:
   manuals, summaries, papers, reports, release notes, proposals and
   patents; the chip specification and the 1991 definitions;
   rev-4-uwdefs; the comments, documentation strings and constants in
   TMC's code; and the expected values of TMC diagnostics that do not
   count as use (below). They come from one organization, and often one
   text descends from another, so for a fact about the hardware they
   count as one witness however many agree. Their agreement is shown
   after "also:" or in a note. Later accounts by TMC's staff of their
   own work count with them: THIEL94 and THIELWEB, by TMC's head of
   packaging design for the CM-1 and CM-2, and Dan Aronson's
   recollections of the light display, which HUDSON quotes. A TMC
   document that records an observation made on a machine is, for what
   it observed, a witness of kind 5.
2. **The sequencer schematic** [SEQSCH]. A drawing is what a board was
   built from, not a description of it, so it is a witness separate
   from TMC's statements, for the board revision it shows: revision 4
   of 1987.
3. **Vendor data sheets**, for how a standard part behaves; not for how
   TMC wired or used it.
4. **Use**: the shipped 1991 software depending on a behaviour in its
   normal operation. The rules for use are below.
5. **Observations of the hardware**: photographs of a board [VMEPH]
   or of a machine [HUDSONPH; the photograph of CMSPEC91 p. 1], and
   runs or timings recorded on a machine, such as the sample
   `cmverify` run of RN611 p. 31, the timings of TGF p. 11 and the
   Beta chip's checkout log of December 1986 to May 1987 [BETA-NB
   pp. 63-77].

These are not witnesses of the hardware:

- **Our measurements** of the recovered files [survey §6, §13, §19,
  §21, §23; host measurements]. They are evidence about the files.
- **TMC's software run under QEMU** [survey §10, §11, §18]. The
  machine side of the run is a model.
- **Secondary descriptions**: papers that summarise TMC documents,
  Hillis's thesis on the CM-1 [HIL85], the emulators of survey §20 and
  the report written with one of them, Trammell Hudson's own notes and
  light simulator [HUDSON], and the 1983 specification of an earlier
  chip [CHIP83], unless they record their own observation of the
  hardware.
- **Sun's documents and software** for anything on the CM side. They
  are witnesses for the front end.

### Use

When the shipped software depends on a behaviour in its normal
operation, the product could not have worked on the hardware without
it. That dependence is a witness independent of any text that states
the behaviour, the software's own definitions included. These rules
limit it:

- **A visible failure.** Use counts only where the other reading would
  have made the product fail visibly in normal operation: wrong
  results, a hang, or a fault it reports. A write whose effect nothing
  observes does not count, nor does an argument from silence, such as
  a program that has no outcome for a case, nor spurious activity that
  no record shows changing a result. Where a record leaves the failure
  in doubt, the use is not counted.
- **Statements are not use.** Comments, documentation strings and the
  comments of a patch are statements. Diagnostic microcode is a
  diagnostic, not the product.
- **Diagnostics.** A diagnostic counts as use only if it shipped in the
  6.1 diagnostic set that ran on the machines: `cmverify` and
  `vbutil` [RN611 pp. 30-32; ARC611 `etc.sun4/`]. No record ties the
  diagnostics of tape 2 to that set, so their expected values are TMC
  statements in executable form, cited as "TMC diagnostic expects".
- **Once.** A diagnostic and the product's use of the same fact are one
  witness, and use counts once however many routines show it.
- **Scope.** Use supports only what the use needs: microcode that uses
  a code or a schedule shows that it works as used, not what each value
  means or that its name describes it.
- **On record.** A use is counted only where the record or the manual
  section the row cites documents the dependence. A dependence that no
  record documents is noted, not counted.

### Counting once

- **The chip specification and its revisions.** BETA, BETA-FEB and the
  1991 definitions are TMC statements and count once. BETA-FEB is a
  second printing of BETA's file revision. *Inference:* the 1991
  `chip-specification` is a later revision of the same file, since it
  agrees with BETA in every field compared [survey §16 f. 49, §19]; no
  record states the relation.
- **The microword documentation and its revision.** DEF5, the March
  1987 microcontroller definition, is an earlier revision of the text
  that rev-4-uwdefs documents [survey §24]. The two count once: where
  they differ, DEF5 shows which wording is the older, but it does not
  settle a conflict between them. Where DEF5 describes a design that
  the 1987 drawing does not follow, such as its 112-bit microword or
  its trap vectors at hex 100-107, it is not counted for the later
  boards.
- **A program in its forms.** For a fact about the software, a source
  file, its compiled file and the image built from it are one artifact
  [survey §18]. So are two programs of which one plausibly follows the
  other, such as TMC's Lisp cold boot and `coldboot-paris`.
- **Doubt rounds down.** Where it is unclear whether two sources are
  independent, or whether a dependence is a use, the row takes the
  lower level and says why.

---

## 1. Kinds of evidence

Each kind of evidence can establish some things and not others. The
table lists the kinds, the witness each counts as under the rules
above, the References keys that fall in each, and what each can and
cannot show.

| Kind | Counts as | Keys | Can establish | Cannot establish |
|---|---|---|---|---|
| TMC documents: manuals, summaries, release notes, installation guides, bulletins, reports, papers, proposals, internal memos and patents | TMC's statements | TS87, TS90, CMIS, IMP, OS88, COMM, RN611 and its text form RN611T, RN612, BUG612, IG61, SUM61, II611, VMEIO612, TB92, PRN51, UG61, HA88, TGF, PARIS60, RTR89, STEELE86, FPALG, FEARCH, DEF5, R5SLIDES, TR88, CMSPEC91, TMCMAIL87; P818, P627, P865, P547, P105, P235; THIEL94 and THIELWEB, by TMC's head of packaging design | the design as TMC described it to a reader at a date: structure, sizes, programming models, published costs, release contents, mechanisms claimed in a patent | that the shipped hardware matched; summaries simplify, drafts change, a patent describes a variant, and a text can describe an earlier machine (RTR89 and COMM describe the router in CM-1 terms) |
| The chip specification and the 1991 definitions | TMC's statements | BETA, BETA-FEB; tape 2 `defs/beta/f6101/` | the Beta chip's instruction formats, opcodes, registers, error codes, ECC code and pins as specified in January 1987, and as TMC's 1991 software was built | that the chips which ran the 1991 microcode behave so in every detail (manual §22 Q3); BETA disagrees with itself in places ([design-array.md](design-array.md) §16.2 lists them) |
| TMC code read for what it says: comments, documentation strings, constants, field definitions, and the expected values of the tape 2 diagnostics | TMC's statements | rev-4-uwdefs; tape 2 sources and compiled files; ARC611 `sys/` headers | what TMC's programmers believed the hardware does, often in more detail than a manual | that the belief was right; comments and documentation strings can be stale or wrong ([companion §8.4](cm2-manual-microcode.md#84-where-the-sources-disagree) lists cases) |
| The sequencer schematic | a drawing | SEQSCH | the sequencer board's parts, nets and pipeline at revision 4 of 1987 | PAL and state-machine programs, which the drawings do not give; later board revisions; the processor boards, the Nexus and the FEBI, of which no drawing was found |
| Vendor data sheets | a vendor data sheet | IDT410, IDT402, IDT7201, AM2910, AM2901, AMD88, AS851, WTL3132, WTL3164, NS32580, WT3X64 | how a standard part behaves | how TMC wired or used it, which needs the schematic or the microcode; NS32580 and WT3X64 describe the WTL3164 from outside, and where they differ from Weitek's data sheet, WTL3164, the manual follows the data sheet (section 6, note 13); that the boards carried the edition described |
| The shipped software's use of a behaviour | use | the image, the executables and `cmverify` and `vbutil`, where they depend on a behaviour in normal operation | that the hardware had the behaviour, for the paths the product exercised | paths the product never ran; what a code is called |
| Photographs and recorded runs | an observation of the hardware | VMEPH; HUDSONPH, of one surviving machine; THIELPH, THIELBW, SGIPH, CHMPH, MIMMSPH and ICMPH, of the cabinet's look and of several machines; CM1PH, of a CM-1's exterior; the photograph of CMSPEC91 p. 1; RN611 p. 31's sample run; TGF p. 11's timings; the Beta chip's checkout log, BETA-NB pp. 63-77 | what a board or a cabinet carries and how it is set; what a machine reported or measured | anything the photograph or the run does not show |
| TMC's software and files read for what they do: source, static analysis of binaries, measurement of files | Direct, for facts about the software | the images, symbol files and IMP libraries; compiled Lisp files; `coldboot-paris`, the driver and the other executables ([methods §4-§5](research-methods.md#4-the-microcode-image)) | what shipped in CMOST 6.1.1 and 6.1.2 and what it does | behaviour at run time beyond what the code shows; anything about the hardware, except through use |
| TMC's software run under QEMU | Direct, run, for facts about the software | the rebuild of the images by TMC's assembler and linker [survey §18]; Lucid [survey §17.4]; SunOS 4.1.4 with the CM driver and tools on the 600MP model [survey §10, §11] | that the surviving tools and sources reproduce an image byte for byte; what the driver and cold boot ask of the machine | what the hardware does with an image or a request |
| Our measurements | evidence about the files | counts and checks on the images and files [survey §6, §8, §13, §15, §19, §21, §23]; [host measurements](host-measurements.md) | properties of the recovered artifacts | anything about the hardware on their own |
| Secondary descriptions | not a witness | HIL85 (the CM-1), BRICKNER90 (a CMIS user's paper), the museums' descriptions ZKM and MOMA, the emulators and report of survey §20, HUDSON's own notes, CHIP83 (an earlier chip) | context, history, the expansion of a name | independent evidence of the CM-2 hardware, unless they record their own observation of it |
| Sun documents and software | a witness for the front end | S4MPG, SUNOS414 | the front end's hardware and kernel interfaces | anything on the CM side |

Two patterns run through the tables:

- **The chip.** Facts about the processor chip rest mostly on one
  witness, TMC's statements: the chip specification and its revision.
  What corroborates them is the shipped microcode's use, where a record
  documents it, and, where the sequencer forms a field, the sequencer
  schematic. TMC's assembler run under QEMU reproduces the words that
  use them, but that shows the tools agree with each other, not what
  the chip does.
- **Drawn and undrawn parts.** The sequencer is where the most kinds of
  evidence meet: a schematic, the vendor data sheets, the assembler's
  definitions and the image. Even there the drawings omit the PAL
  equations, behind which most of the sequencer's open questions sit.
  The processor boards, the Nexus and the FEBI, of which no drawing was
  found, are known through TMC's statements, the software that drives
  them and, for the FEBI and the processor boards' front edges,
  photographs.

## 2. Organization, partitions and the Nexus

How processors group into chips, nodes, sections and machines, how
sections gang into partitions, and the Nexus that switches front ends
to sequencers: [manual §3](cm2-manual.md#3-physical-organization). The
Nexus's clocks are in section 9 and its revisions in section 14.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A chip holds 16 bit-serial PEs and one router node; two chips share a node's memory, a 32-bit word with one bit per PE | TS90 pp. 92, 95 | used by the 1991 slice reads, which build a node's word from two chips' 16-bit READs, and by the router microcode, whose messages name a chip's router node by 12 cube-address bits and a processor by 4: one use; also: BETA pp. 4-5, CMIS p. 7, TS87 p. 24 | Corroborated | §2.2; §16 f. 11; §19 f. 11 | §3.1, §4.1, §5.1 |
| Sections and machines: a section is what one sequencer controls, 8K or 16K PEs with their own router and NEWS grid; the CM-2 has 16K, 32K or 64K processors in up to four sections, the CM-2a 4K or 8K; the attachable partitions follow each machine size and sequencer count | TS87 pp. 11-12, 29-30; TS90 p. 12 | none; also: TS90 p. 23 (partitions by machine size alone), PARIS60 p. 23, register 2's sequencer-ID and processors-per-sequencer fields (note 1) | Single source | §2.1; §13 | §2.2, §3.1, §3.2, §21 |
| Ganged sequencers run the same microcode in lockstep, and the front end's FIFO writes reach them all | derived from TS87 p. 12 (ganged sections behave as one sequencer) and rev-4-uwdefs (ENC FLD B) | none; two dispatch-cycle variants compare registers across the sequencers (comp. §4.4) (note 2) | Inference | §24 f. 11, 15 | §3.2; Q18 |
| The Nexus switches any front end to any section or valid gang, through one read port per host and one write port per sequencer in its register R0 | ARC611 `sys/nexus-code.h` | none; the driver's use bears on the write ports alone (next row); also: TS87 p. 12; P627 (note 3) | Single source | §16 f. 17 | §3.3 |
| A host's writes reach each sequencer whose R0 write port names that host with its disable bit clear | ARC611 `sys/nexus-code.h` | used by the driver, which claims sequencers by pointing their write ports at its host (`sys/cm.c`) | Corroborated | §16 f. 17, 19 | §3.3 |
| The 1991 software reaches one member of a gang: it reads one by pointing its read port at it with the direct bit, and writes one by naming its host in that member's write port alone, the other members' ports moved to an unused host with the disable bit set, then writing R0's port bits back; its attach leaves the requested write ports naming the host and the read port on the lowest member without the direct bit, while the driver's claim leaves there the OR of the claimed sequencers' numbers | ARC611 `etc.sun4/coldboot-paris`, `bin.sun4/cmattach`, `sys/cm.c` (static analysis) | none; also: the documentation strings of FIND-UNUSED-HOST, SET-NEXUS-UCC-PORTS and DO-FOR-EACH-UCC-WRITING (tape 2 `nexus-code.sbin4`) | Direct | §52 f. 1-6, 14, 20 | §3.3, §16.4 |
| Without the direct bit, the read port's sequencer field selects nothing | derived from the driver and the loader, which leave the field at different values for the same gang (ARC611 `sys/cm.c`, `etc.sun4/coldboot-paris`) | none | Inference | §52 f. 14, 20 | §3.3; `nexus-signal-path` |
| The sequencer board stores a 2-bit QTR beside the upper half of each output-FIFO word and returns it with the word; its QTR PAL drives QTR and MEM QTR<1:0>, the latter to the GBUS connector beside the Nexus's FIFO lines, and takes among its inputs delayed chip-select bits 11:8, UC ID, BOARD CONFIG, the oldest word's QTR and the FIFO's strobes, which of them each output uses being undrawn; register 2's bits 1:0, 4:2 and 6:5 drive UC ID, DIM ENA and BOARD CONFIG | SEQSCH sheets 3, 6, 34, 42 | none; the PALs' equations are not drawn | Single source | §19 f. 13; §52 f. 18, 19, 21 | §3.3, §5.8, §10.3; comp. §2.10 |
| Without the direct bit, a gang's POP returns the word of the sequencer whose section the word's QTR names, so a read of a chip or board that one section holds returns that section's word | derived from the QTR path (previous row) and the documentation string of SET-NEXUS-FRONT-END-PORT, by which the sequencers decide (tape 2 `nexus-code.sbin4`) | none; cold boot's chip and memory sizing and its board and memory checks read every chip and board this way, and would size a gang of four 16K sequencers as 16K under a lowest-member rule (note 7) | Inference | §52 f. 11, 12, 16 | §3.3, §16.4; Q6 |
| Without the direct bit, a register read on a gang answers from its lowest member | - | none; the 1991 loader reads a gang's registers member by member, with the direct bit, where they can differ, and the driver's time-sharing suspend polls a gang's status register 0 and UCCSA without it and decides on their time-sharing bits and address, which members in lockstep share (*inference*; ARC611 `sys/cm.c`); other registers can differ among members, register 2's IDs among them | Inference (cm2) | §52 f. 16, 24 | `nexus-read-arbitration` |
| A host read removes a word from every member of the read group | derived from cold boot's scratch-RAM sizing, in which every member answers each round while the host reads one word, and the SPRINT configuration read that follows it | none; under a read of the source alone that read would return a scratch-RAM count (note 7) | Inference | §52 f. 6, 23 | §16.4 |
| R0's other fields, the direct bit among them; R1-R3 through the shadow register: R1 storage the software uses as a lock, R2 the NVRAM port, R3 error, thermal and clock bits | ARC611 `sys/nexus-code.h`, `sys/cm.c`; tape 2 `test-rev-3-nexus.lisp` (R2, R3) | none; also: `nexus-code.sbin4` documentation strings, ARC611 cm-required `patch/paris/f6104/nexus-clock-patch.lisp` (note 4) | Single source | §16 f. 16-19 | §3.3 |
| On a rev 3 Nexus, R2 bits 15:9 read back what was written and have no known function | tape 2 `test-rev-3-nexus.lisp` (TMC diagnostic expects: the R2 walk's mask, and the NVRAM write that carries the bits over) | none | Single source | §26 f. 2 | §3.3; Q6 |
| R3 bit 31: writing 1 with the NVRAM selected and its write enable set starts an NVRAM write; it reads 0 while the write is in progress and 1 when idle | tape 2 `test-rev-3-nexus.lisp` (`write-nexus-nvram`; a commented-out clock setter that clears the bit before writing back) | none; also: the driver's error reset and the live Lisp writers never write the bit as 1 (ARC611 `sys/cm.c`, `nexus-clock-patch.lisp`); the same diagnostic's error-bit helpers write it back as 1, one of them in a listed test with the write enable clear, which the manual's inference that such a write does nothing covers (note 5) | Single source | §26 f. 7 | §3.3 |
| The registers at power-up: R0 zero apart from the host port, R1 zero, R2 bits 31:8 zero, R3 bits 30:0 zero | tape 2 `test-rev-3-nexus.lisp` (`test-nexus-powerup-state`, TMC diagnostic expects) | none; nothing in the archives calls the test, which reads the registers as it finds them (note 5) | Single source | §26 f. 6 | §3.3 |
| A write of R0 bit 30 breaks another host's claim on the access field | ARC611 `sys/nexus-code.h` (the bit acts when written); tape 2 `test-rev-3-nexus.lisp` | none; also: ARC611 `sys/cm.c`, whose recovery path writes it | Single source | §16 f. 17; §26 f. 8 | §3.3 |
| The access field written together with bit 30 ends as written, so one write breaks a claim and installs the writer's own | ARC611 `sys/cm.c` (`cm_write_nexstat` called from `rnr123` or `wnr123`, which writes bit 30 with its own claim and checks that the claim reads back; its calls from `UCCSet_Grab` and `UCCSet_Free` fit either reading) | against, by a name only: tape 2 `test-rev-3-nexus.lisp` (`clear-nexus-busy-bits` writes bit 30 with the foreign claim it read; its only caller, a lockout test in no test list and with no caller, never checks the result); the manual adopts neither reading and lists the question (note 6) | Conflicting | §26 f. 8 | §3.3; Q6 |
| VMEbus timeouts cannot be handled safely on a Sun 4/600 | RN611 p. 13 | none | Single source | - | §3.4 |
| A Sun 600-series front end needs the "Rev A7 VBI" board, without which the system panics | TB92 p. 1 | none | Single source | §37 f. 7 | §3.4 |
| "VBI" is TMC's name for the VME FEBI board | derived from RN611 p. 13 (`vbutil`'s test 19 is the VMEFEBI test), BUG612 TMCaa01724 (a front end with two VBIs) and TB92 p. 1 | none | Inference | §37 f. 7 | §3.4 |

Note 1. Only TS87 gives the sequencer counts; TS90 p. 23 has no row
for a 32K machine with two sequencers (manual §3.2). Register 2's
fields (tape 2 `ucc-defs`) allow up to four sequencer IDs, and its
processors-per-sequencer code also has a value for 4K [survey §13];
they are TMC statements. The four write ports of R0 are corroborated
by use in the write-port row. *Inference* (manual §2.2): a CM-2a has one
sequencer, since TS90 p. 23 lists only whole-machine partitions for
it.

Note 2. TS87 p. 12 says only that ganged sections behave as one
sequencer; lockstep is the manual's inference. Ganged sequencers can
take different branches on their own section's data, as cold boot's
chip-offset probe makes them do (design-array.md §16.3 question 2).
TMC's 1987 software wish list planned that software would keep the
data the sequencers read for control identical everywhere, so that all
take the same path, and wished for a Nexus check of their step (DEF5
p. 24); a December 1986 design review says that a microword parity
error traps all four sequencers, the faulty one a word earlier (DEF5
p. 30). Both fit lockstep, but they are a wish and a statement about
an earlier design, so they are not counted [survey §24 f. 11, 15].

Note 3. That the host-to-array switch of P627 and P865 is the Nexus is
an inference: the patents do not name it [survey §16 f. 17]. Like the
other TMC statements, the patent counts with the primary source.

Note 4. The driver, the Nexus diagnostic and the power-up patch are
TMC programs of one family. R0's four host read ports and 2-bit host
ID allow one to four front ends, possibly of different types, as TS87
p. 12 and TS90 pp. 21-22 also say. R0 bit 31, the channel error, is this
host's HBUS parity error by a documentation string of `nexus-code`.
Which sequencer answers a host's read without the direct bit is, for a
POP, the inference of the QTR rows below, and for a register read
unknown; the Nexus's logic for both is in section 10's Unknown row.

Note 5. The R2, R3 and power-up rows rest on the expected values of a
tape 2 diagnostic, TMC statements in executable form, and on no use. The
NVRAM routines that give R3 bit 31's sense also read the NVRAM with R2
bits 31 and 30 both 0 and write it with bit 31 set and bit 30 clear,
which fits the manual's inference that both enables are active low
[survey §26 f. 7]. The same diagnostic's helpers for the error bits
write R3 back as read, so with the NVRAM idle they write bit 31 as 1;
its listed reset test reaches one of them on every run just after
writing R2 as 0, with the write enable clear. The row therefore states
the write only for the condition the NVRAM routine sets up; that a
write of 1 does nothing with the write enable clear or the part
deselected is the manual's *inference* (§3.3), and the question is in
the Unknown row of section 10's list (manual §22 Q6). The power-up test reads the registers as it finds
them and has no caller in the archives, so it records an expectation,
not an observation; with the active-low inference it implies that the
NVRAM is selected until software writes R2 (manual §3.3).

Note 6. Both programs are TMC's own and agree that bit 30 overrides a
foreign claim. Neither writes the bit as 0 everywhere: the driver's own
R0 writer does outside the override, but a driver request passes a
caller's word to R0 unchanged; several of the diagnostic's R0 writes
mask the bit out, but its listed GBUS tests write R0 back as read, so
from hosts 2 and 3 they write it as 1, after writing the access field
as 0. If those
tests passed from those hosts, such a write still takes effect in its
other fields (an *inference*; no record shows a run from them). The
disagreement is narrower than the two programs. On the driver's side
only the recovery path of `rnr123` and `wnr123` installs its own claim
with bit 30; its port paths write the foreign claim back with bit 30,
as the diagnostic does, and check only the ports, so they fit both
readings. That path is taken only after two failed writes, so no record
shows a visible failure that would make it a use. On the diagnostic's
side the reading rests on a routine's name: its only caller is in no
test list, has no caller and passes whatever the routine does. The
driver's side is therefore the stronger, but neither is a use and
nothing settles the case [survey §26 f. 8].

Note 7. Both inferences rest on what cold boot needs on a gang. Under a
lowest-member rule a gang of four 16K sequencers would size as 16K, and
cold boot would warn that the probed size differs from the configured
one; another rule, such as an AND of the members' words, would size the
machine as well, so that use would support only that a read of a chip
one section holds returns that section's word, not the QTR mechanism.
Under a read of the source alone, step 8's SPRINT configuration read
would return a scratch-RAM count and every later reply would come late.
The record derives both failures from the program, and no record shows
a ganged machine's cold boot, so the uses are noted and not counted,
and the rows stay inferences [survey §52 f. 11, 12, 23]. The drawing
shows a path by which each sequencer can tell the Nexus its oldest
word's tag, not what the Nexus does with it.

**Where cm2 depends on it.** design.md §9.2 rests on the lockstep
inference: its Nexus model steps every section of a ganged partition
in the same cycle. design-array.md §16.3 question 2, and the
ganged-sequencer risk in its §16.1, mark where that inference stops
covering control flow. design.md §9.4 takes its `processors` and
`sequencers` values from the single-source sections row. The Nexus
status and shadow registers of the FEBI model (design.md §9.1) expose
the single-source R1-R3 layout. In `design-febi.md`,
`nexus-access-control` rests on the conflicting bit-30 row,
`nexus-nvram-enable` and `nexus-r3-storage` on the R2 and R3 rows, and
`nexus-power-up` on the power-up row. design-frontend.md invariant I10, and
the alternative its §16.2 rejects, rest on the single-source statement
that a 4/600 cannot handle VMEbus timeouts. design-partitions.md derives
its groups from the write-port row, models the 1991 software's
regrouping on the Direct row of its access to one member, takes a
gang's POP without the direct bit from the QTR inference
(`nexus-read-arbitration`, which also covers the register-read row) and
a read's effect on every member from the last row (`nexus-gang-read`).
If the QTR inference is wrong, a ganged cold boot sizes the machine
otherwise only under a rule that does not return the holder's value,
such as a lowest-member rule; under another rule that does, such as an
AND of the members' words, it sizes the machine as the QTR reading
does (note 7).

## 3. The processor chip

The processor chip, the Beta chip: its ALU, latches, flags and
nanoinstructions, as [manual §4](cm2-manual.md#4-the-data-processor)
describes them.
[Companion §3.11](cm2-manual-microcode.md#311-array-fields-and-the-nanoinstruction)
gives the cycle-by-cycle bit layout. Most rows rest on one witness, the
Beta chip specification of January 1987 [BETA] with its 1991 revision;
what corroborates them is the shipped microcode's use. How the sequencer
forms the instruction bits is in section 8.3.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The chips that ran the 1991 microcode behave as BETA revision 139 specifies, in every detail | - | none; use corroborates the parts the microcode exercises (rows below) | Unknown | §16 f. 49; §19 | §4.3; Q3 |
| The ALU takes three one-bit inputs (A, B, a flag) and gives two outputs (sum to memory, carry to a flag), each from an 8-bit truth table | BETA pp. 4-5 | used by the image's arithmetic, whose LOADA and LOADB words carry the tables (comp. §3.11; manual §4.4); also: TS90 p. 91, HA88 p. 5 | Corroborated | §2.2; §14 | §1.3, §4.1, §4.4 |
| Truth-table index 4A + 2B + F; table bit n is the output for index n | BETA pp. 4-5 | none; also: the 1991 table utility `aluf.lisp`, the 1991 definitions (note 1) | Single source | §16 f. 49 | §4.3; comp. §3.11 |
| LOADA, LOADB and STORE make one operation; a processor whose condition is 0 keeps its memory bit when the STORE writes back to the A address | BETA pp. 4, 7-8 | used by the 1991 multiply, which adds the multiplicand under the test flag and stores back to its A address, so processors whose bit is 0 must keep their memory (manual §4.4); also: TS90 pp. 91, 93, TS87 p. 25, CMIS pp. 8, 14 | Corroborated | §2.2; §14 | §1.4, §4.2, §4.4 |
| A processor whose condition is 0 writes its C latch, the bit its LOADA read, back to the STORE's address, and writes no flag | BETA pp. 4, 7-8 | none; the 1991 multiply shows neither part (note 2); also: CMIS pp. 8, 14, 17, HA88 p. 15 | Single source | §2.2 | §4.2, §4.4 |
| CM opcodes 0-7 and the INSTR bit layout of each cycle, ROUTE's fields included | BETA p. 7 | SEQSCH sheet 31 forms INSTR from the microword's FLAG, ALU and PMODE literals; used by every array word of the image; also: BETA-FEB, the 1991 definitions | Corroborated | §15 f. 13; §16 f. 11, 49; §19.1 | §4.3; comp. §3.11 |
| Flag addresses: 0-3 general, which the hardware treats alike; 4-5 reserved and unwritable; 6 the router's request and grant (Com-E); 7 reads 0 and ignores writes. CARRY, CONTEXT, TEST and OVERFLOW, numbered 0-3, are the software's names | BETA p. 5 | none; also: the 1991 definitions, which also give the names (`chip-specification.sbin4`), CMIS p. 8 (the four names, and a ZERO or SINK selector, unnumbered) (note 3) | Single source | §16 f. 49 | §4.1, App. A; comp. §3.11 |
| A STORE that writes flag 4 or 5 leaves flags 0-3 unchanged | tape 2 `diagnostics/chip/f6102/contract-flagtest.sbin4` (TMC diagnostic expects, static analysis: all ones, then all zeros, written into each of flags 4-7 under a COND of 1; flags 0-3 checked after each write; flags 4-7 never read) | none; also: BETA p. 5 (4 and 5 not writable, the effect of a write undefined), the 1991 definitions (4 writable flags of 8, `constant.lisp`); the image's PHYSICAL-OFFCHIP-SWAP-ALWAYS writes flags 5 and 4 in its STOREs for cube dimensions 2 and 3, and 10 and 11 on machines of 2,048 chips or more, a use that shows the writes happen but not what they do (note 3a) | Single source | §61 f. 1-4 | §4.1 |
| A write of flag 4 or 5 changes no state beyond flags 0-3 either | derived from the row above and from BETA p. 5 (not writable) | none; no read of either flag is known: no LOADA or LOADB of the 6.1.04 image names one in its literal, and the 143 that take their flag from data were not followed | Inference | §61 f. 3-5 | §4.1; `reserved-flag-write` |
| What a read of flag 4 or 5 returns | - | none; no LOADA or LOADB of the image names either flag in its literal (the 143 that take their flag from data were not followed), and the chip test never reads them; BETA p. 29 lists the I/O pin as LOADB's input for the flag read | Unknown | §61 f. 4-5 | §4.1 |
| `bsel`: LOADA also loads B, from the router bus when Which-Dims-Send is 19 and from the cube-in latches otherwise | BETA pp. 7, 16, 23 | used by the 1991 router microcode for every received bit and by the I/O microcode to receive (note 4); also: BETA-FEB p. 17, the 1991 definitions | Corroborated | §15 f. 11; §16 f. 11, 49 | §4.3, §7.2, §11.1 |
| A READ drives a selected chip's unpermuted memory word on its instruction pins | BETA p. 8 | used by the 1991 slice reads, which build a node's word from two chips' READs | Corroborated | §19 f. 11-12 | §4.3; comp. §3.11 |
| A READ changes no state of the chip | BETA p. 8 | none; no record shows a result that a changed latch or flag would alter | Single source | - | §4.3; comp. §3.11 |
| LOADI loads A from the instruction pins, forces the sum table to pass A, and sets the condition from the chip-select pin | BETA pp. 8, 29 | none; also: CMIS pp. 8, 19 (the constant goes to A; nothing on the condition) | Single source | - | §4.3; comp. §3.11 |
| LOADI loads the C latch from memory, not with the constant | BETA pp. 8, 12 | for: the comments of the 1991 routine CMIS-SELECT-PROCESSOR-INTERNAL, TMC's statements too, which count on it, and the slice write that a shipped IMP runs, which meets CMIS p. 21's one-section effect only under it, an inference (note 5); against: CMIS pp. 8, 19 (the constant into A and C), whose own drawing takes Load I to A only (p. 12) | Conflicting | §28 f. 7; §30 f. 1-2 | §4.3; comp. §3.11, §8.4; Q19 |
| Processor i of a chip takes LOADI bit i | derived from the 1991 routines that select one processor (tape 2 `mi-read-write.lisp`, processor-to-mask-and-chip, called by CMIS-SELECT-PROCESSOR and CMIS-SELECT-PROCESSOR-INTERNAL), which shift a one to the processor's position within its chip and pass it to a LOADI as data | none; no file of ARC611's run-time libraries, programs and microcode directories, or of tape 2's cm-optional tree, names the routines except where they are defined (note 5); also: CMIS p. 20, which states their effect, the context flag of one processor set and every other cleared, an effect they meet only under this order, though it states no order | Inference | §30 f. 1-2 | §4.4; comp. §3.11; `loadi-bit-order` |
| ROUTE's ODD bit picks which half of the memory pins feeds the router and which it drives; ROUTE always runs in parity mode | BETA pp. 8-9, 21 | none; the router microcode's delay-line buffers toggle the odd flip-flop at each wrap, which reaches ODD only through `instr-route-odd` (section 8.3), and no use bears on parity mode; the Beta checkout log records a route cycle that failed parity in ECC mode and worked in parity mode, which the log calls a possible chip problem without saying whether the test or the chip was at fault, so it bears on neither reading (BETA-NB p. 64) | Single source | §15 f. 12; §16 f. 11; §24 f. 16 | §4.3, §7.2; comp. §3.11 |
| WE LO enables memory pins 0-7 and WE HI pins 8-15 of every chip | derived from rev-4-uwdefs (WE CNTL), SEQSCH sheet 29 and ROUTE's pin halves (BETA p. 9) | none; DEF5 p. 11 calls them the write enables of the memory's high and low bytes, which fits but names neither pins nor chips; 294 of 298 ROUTE words use the setting this reading pairs with ROUTE's halves (note 6) | Inference | §19 f. 5; §24 f. 14, 16 | §4.3; comp. §3.11 |
| RUG-R-A reads a register into A, not C; the RUG reads also load ALU-SUM and COND | BETA pp. 6, 9 | against: BETA p. 12 (into C), p. 13 (RUG-W-A where RUG-R-A fits), and the designers' note on p. 9 that doubts the ALU-SUM and COND loads | Conflicting | - | comp. §3.11, §8.4 |
| What the chips do with RUG operation 6, which BETA reserves and 58 words of the image issue, and with the must-be-0 INSTR bits that 73 words set | BETA pp. 7, 10 (reserved, must be 0) | none; every word that sets must-be-0 bits also issues a SPRINT operation (section 6) | Unknown | §19 f. 1-3 | §4.3; Q3; comp. §3.11 |
| Instruction parity: I16 is even parity over I0-I15, checked in every cycle but NOP and READ | BETA pp. 7, 21 | against: BETA p. 7's text, which exempts only NOP, and p. 21's opening sentence, which exempts only NOP and an unselected READ (note 7) | Conflicting | §14 | §4.3; comp. §3.11 |
| Parity mode is selected by a cycle's PMODE bit or the RUG's Parity-p bit; READ and LOADI follow Parity-p alone | BETA pp. 7-9, 16 | for: CMIS p. 14 (PMODE in LOADA, LOADB and STORE); against: BETA p. 21, whose parity section names only Parity-p and ROUTE (note 8) | Conflicting | §2.2 | §4.3; comp. §3.11, §8.4 |
| The RUG's flipper and cube-control registers: the addresses and the fields the 1991 microcode loads | BETA pp. 15-18 | used by the 1991 microcode's flipper loads and cube-control settings in global operations and scans (the NEWS and routing settings are corroborated in the `bsel` row and section 7.3); also: the 1991 map | Corroborated | §16 f. 15, 44; §19 f. 8 | §4.3 |
| The rest of the RUG map: the status, error and router registers, the fields the microcode does not load, field sizes and types, register 30 (illegal) and 31 (a sink) | BETA pp. 15-18 | none; also: the 1991 map (note 9) | Single source | §19 f. 8 | §4.3 |
| RUG writes set the status register's input and global latches | tape 2 `defs/beta/f6101/interpret-rug.lisp` (the 1991 write mask, which covers spy fields) | for: BETA p. 15, which types both latches as spy fields, as the 1991 specification does; against: BETA p. 16, which calls the register read-only except Parity-p, a sentence no record shows the 1991 specification dropping; the mask is a TMC statement of the same 1991 definitions, not a witness of another kind, so nothing settles it; cm2 takes the writable reading, `rug-spy-writable` | Conflicting | §19 f. 8 | `rug-spy-writable` |
| Power-up contents of latches, flags, RUG registers and memory | - | none; the software initializes the RUG and the flags, and cold boot clears memory | Unknown | - | `power-up-zero` |

Note 1. TS90 p. 91 indexes the table by the three inputs read as a
3-bit number but does not say which input is the high bit. The add
tables (0x96 and 0xE8) are symmetric and do not test the order. The
1991 utility `aluf.lisp`, whose header credits a file vouched for by a
BETA author, computes the microcode's tables in this order, but no
record reads the table bytes of the image's asymmetric subtract or
compare words, which would make the use a witness (section 15).

Note 2. The 1991 multiply stores each sum back to its A address,
where writing the C latch back and keeping the word cannot be told
apart; the two differ only on a store to a third address [manual
§4.2; CMIS p. 17]. It clears the carry flag before each pass (tape 2
`multiply-uc.lisp` lines 97-102), so whether a deselected processor
writes its flag does not show either.

Note 3. That the names are the software's is a Direct fact about the
1991 definitions. No record counts the image words that read flag 7
or name flag 6; such a count would make the use a witness.

Note 3a. The routine's STOREs take their instruction's low bits from
the cube dimension it is given, through an argument-slot mix-up (survey
§61 f. 1-2): they write a 0 into flag 7 XOR (dimension AND 7), so
flag 6 for dimensions 1 and 9, flags 5 and 4 for 2, 3, 10 and 11, and
flags 3 to 0 for 4 to 7, and for 8 to 11 they also set a must-be-zero
instruction bit. Paris loads the flags
it uses from memory, so none of those writes need disturb a result,
and the use is not a witness to what a write of flag 4 or 5 does.

Note 4. The router case is in survey §15 f. 11 and §16 f. 11. The I/O
microcode's use of the cube-in path is cited in manual §11.1 from tape
2 `cmioc-ucode-very-new.lisp`; no dated record holds it.

Note 5. CMIS-SELECT-PROCESSOR-INTERNAL in tape 2
`cmis/uc/f6101/mi-read-write.lisp`, a routine that writes a mask into
one processor, issues a LOADI at the address of a slice of zeros and
then a STORE at another address, and its comments count on the
deselected chips writing back the zeros the LOADI put in C (manual
§4.3); were C loaded with the constant, every chip would write the
mask. The comments are TMC's statements, like BETA and CMIS;
design-array.md §16.2 cites them, and survey §30 f. 1-2 records the
reading. No file of ARC611's run-time libraries, programs and microcode
directories (the IMP libraries among them), or of tape 2's cm-optional
tree, names either routine that selects one processor except where it is
defined [survey §30 f. 2], so no use in normal operation is shown; the
Lisp images of `archive/bands-sun4/unpacked/` and tape 1's run-time
libraries were not searched for callers (check 10). A front-end program
that ran one would settle the conflict (manual §22 question 19). The
slice write CMIS-WRITE-CHIP-SLICE-%P3-%A3 issues a LOADI and a STORE
with one chip selected, the FPU-utilities library ships an IMP that runs
it, and TMC's Lisp host calls that IMP through the exported accessor
U-WRITE-SLICE (tape 2 `imps/f6102/memory-accessors.lisp`) [survey §28 f.
7]; *inference* (manual §4.3): the other chips keep their memory only
under BETA's version. It is TMC's software design again, not a use shown
in normal operation.

Note 6. The Beta checkout log records that a write-read test of the two
enables could not work in ECC mode and was changed to force parity
mode (BETA-NB p. 68), an observation that fits any reading in which
each enable writes part of a word. *Inference* (manual §4.3): a write
of half a word cannot keep the word's check bits right [survey §24
f. 16]. That the check lanes are written with either enable is cm2's
own reading (design-array.md, `partial-write`); no source places the
check bits.

Note 7. BETA p. 7's cycle table marks every instruction pin, I16
included, high-impedance in READ; p. 21's paragraph on instruction
parity errors exempts READ and NOP. The manual adopts "every cycle but
NOP and READ" and records the disagreement (§4.3, *Note*). The even
polarity rests on BETA alone.

Note 8. Companion §8.4 lists the disagreement. CMIS p. 14 sides with
the cycle definitions for LOADA, LOADB and STORE; that READ and LOADI
follow Parity-p alone rests on the cycle definitions alone.

Note 9. The 1991 router fields are sized for the Beta kind's router
(5 buffers, 4 injectors, 4 combining buffers), where BETA's comments
assume 7 and 6 (survey §19 f. 8; section 7.2). Registers 30 and 31
rest on BETA pp. 17-18.

**Where cm2 depends on it.** The array's step implements every row:
design-array.md §6.2-§6.4, §6.8 for READ and LOADI, §5.4 for the RUG
registers, and design.md §5.3 for the processor state. The weaker rows
are registered in design-array.md §16.2:

- the Unknown and Inference rows as `power-up-zero`,
  `instr-unused-bits-ignored`, `rug-reserved-no-op`, `loadi-bit-order`
  and `partial-write`;
- the RUG and status details as `rug-read-side-effects`,
  `rug-spy-writable`, `illegal-rug-read`, `status-cs-sense` and
  `rug-unused-bits`, and instruction parity as `parity-error-executes`;
- the Conflicting rows in its lists of BETA's disagreements with itself
  (items 4, 5 and 12), of the 1991 definitions' departures from BETA,
  and of CMIS's disagreement over LOADI's C latch.

The Single source rows rest on BETA and its revision. The last risk of
design-array.md §16.1, that the 1991 software's model of the chip
differs from the chips, covers them, as do design.md §16 and manual
§22 question 3; the first row of the table states that question.

## 4. Memory

How each processor's memory is organized and addressed: from the 20-bit
bit address, through the sequencer's MADDR register under each
memory-size code and SPRINT's row and column, to the DRAM pins; pages
and refresh; bounds checking; and chip select with the matrix boards.
The facts are in [manual §5](cm2-manual.md#5-memory), especially
[§5.3](cm2-manual.md#53-addressing) and
[§5.8](cm2-manual.md#58-chip-select-and-the-matrix-boards), in
[companion §2.8](cm2-manual-microcode.md#28-memory-address-and-bounds)
and in the memory probe of [manual §16.4](cm2-manual.md#164-booting).
[Survey §23](research-survey.md#23-the-memory-address-mapping) is the
record of the address mapping. The node's 32-bit word is in section 2,
ECC in section 5, fieldwise and slicewise access in section 6, and the
formation readings that concern MADDR (`maddr-same-word`) in section
8.3.

### 4.1 Organization

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The bit address is 20 bits wide, and the sequencer's MADDR broadcasts it to every node; memory per PE is 65,536, 262,144 or 1,048,576 bits | CMIS p. 7; rev-4-uwdefs; PARIS60 pp. 700-701 (the sizes) | SEQSCH sheets 29, 35 (20 MADDR lines driven to the boards); used by cold boot's memory probe, which tells the three sizes apart and sets the machine up for the one it finds (ARC611 `etc.sun4/coldboot-paris`); also: TS90 p. 12, the 1991 definitions (notes 1, 2) | Corroborated | §2.1, §2.2; §22 f. 4; §23 f. 1, 3, 6 | §5.1, §5.3 |
| A node word's bits 15:0 are the even chip's memory pins and bits 31:16 the odd chip's | tape 2 `cmis/uc/f6101/mi-read-write.lisp` (the slice reads and writes) | used by the same routines' round trip, and by `common-ucode-uc.lisp` EXECUTE-READ-32: one use | Single source | §19 f. 11 | §5.2, §5.7 |

Note 1. CMIS p. 7 lists 65,536 and 262,144 bits per PE, and TS90 p. 12
up to 128 KB. The DRAM part sizes, 256K, 1M and 4M bits, rest on
TMC's statements alone: PARIS60, and DEF5 p. 23, which gives a page
length for each [survey §24 f. 14].

Note 2. TMC's memory tester (tape 2
`diagnostics/chip/f6102/memory-tester.sbin4`, static analysis) puts each
chip's 16 data bits on four RAM parts and a node's 12 check bits on two,
six bits each [survey §23 f. 10; manual §5.1]. A TMC seminar slide of
the node draws eight data chips and three ECC chips, with 16 + 6 memory
bits to each processor chip and 32 + 12 to SPRINT (R5SLIDES p. 3)
[survey §24 f. 17]. Both are TMC statements, one witness, which agree on
eight data parts per node and disagree on the check parts, two against
three; manual §5.1 records the conflict. *Inference* (manual §5.1): the
data parts are four bits wide, and the two describe different memory
options, the slide eleven 64K x 4 parts on a machine of 65,536 bits per
processor. The width of the check-bit parts on the larger memories is
unknown (manual §22 question 17).

### 4.2 Addressing and the memory-size code

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Sequencer register 2 bits 9:8 hold the memory-size code: 0, 1 and 2 for 64K, 256K and 1M bits per PE | tape 2 `ucc-defs` (the field) | SEQSCH sheets 6, 29 (bits 9:8 drawn as PM COMP into the MADDR and new-page PALs); used by cold boot, which writes the code for the size its probe finds (ARC611 `coldboot-paris`, static analysis); also: TMC diagnostic expects (tape 2 `uc-maddr` tests) (note 3) | Corroborated | §13; §16 f. 24; §22 f. 3-4; §23 f. 2-3, 9 | §5.3, §10.3 |
| The sequencer rearranges the address onto the MADDR lines according to the code, in three PALs that take the code and the address bits | tape 2 `diagnostics/microcontroller/f6100/uc-maddr.sbin4` (TMC diagnostic expects, static analysis) | SEQSCH sheet 29 (the three MADDR PALs take PM COMP and the address bits) (note 4) | Corroborated | §23 f. 2-3 | §5.3 |
| Which address bit each MADDR line carries under each code: the line table of manual §5.3 | tape 2 `uc-maddr.sbin4` (TMC diagnostic expects, static analysis) | none; each MADDR PAL takes exactly the address bits the table routes to its outputs, which rules out only assignments that draw on other bits (note 4) | Single source | §23 f. 2, 6, 11 | §5.3 |
| Under the 256K code, line 18 carries address bit 18 on some sequencers and bit 9 on others, bit 9 being a later change | derived from tape 2 `uc-maddr.sbin4`, which accepts either | none; also: tape 2 `boot/beta/f6101/init.lisp` mentions a changed ("ECO'd") sequencer for mixed memory sizes | Inference | §23 f. 2, 8 | §5.3, §21 |
| SPRINT forms a 10-bit row and column in its RAS-CAS register; under the matching size setting the column is the address's low 8, 9 or 10 bits | 1991 definitions (`sprint-chip-specification.sbin4`) | none; also: TMC diagnostic expects (tape 2 `diagnostics/sprint/f6100/indirect-address-tests.sbin4`); CMIS p. 23 (the size field) | Single source | §22 f. 5; §23 f. 1 | §5.3, §6.4 |
| The processor boards wire MADDR lines 8-15, 17 and 19 to the DRAM row pins and 0-7, 16 and 18 to the column pins, smaller parts using the low pins; in indirect addressing SPRINT drives the DRAM address pins in place of the MADDR lines | derived from the sequencer and SPRINT tests and SPRINT's pins (`sprint-chip-specification.sbin4`) | none; no processor-board drawing was found; two hints for SPRINT: one package lacks address outputs 8-9, and `cmis/uc/f6101/mi-ia.lisp` resynchronizes MADDR after indirect cycles (note 5) | Inference | §23 f. 1, 4, 11 | §5.3 |
| What each memory ignores: under its own code it decodes the address one to one below its size; under the 1M code 262,144 bits ignore bits 19 and 9, and 65,536 bits ignore 19, 18, 9 and 8 | derived from the line table and the premise that a memory of 2^m bits decodes MADDR lines 0 to m - 1 | none; cold boot's probe answers 0x100 for 262,144 bits only under this reading (ARC611 `coldboot-paris`) | Inference | §22 f. 4; §23 f. 5-6 | §5.3, §16.4 |
| Whether any cold-boot step before the probe relies on addresses that alias on a smaller memory | - | none | Unknown | §23 f. 5 | §16.4; Q17 |

Note 3. The drawing shows bits 9:8 and their role, not which value
means which size; the values come from TMC's software, whose
definitions and cold boot's use are the two witnesses. The tape 2
tests set the code through the same family's `ucc-code`. What the
MADDR PALs drive under code 3, which the loader never writes, is
unknown [survey §23 f. 9; manual §22 question 14].

Note 4. The tests' expected values give the line table, and survey §23
f. 2 calls the rearrangement established. Each MADDR PAL takes exactly
the address bits that the table routes to its outputs, so the drawing
rules out only an assignment that routes a bit from outside a PAL's
inputs to one of its outputs. Which of its inputs each output carries
under each code is in the PAL's equations, which are not drawn, so it
rests on the tests. The trap PAL of section 8.5 takes every trap source
and both gates, which any gating rule fits, so there the drawing adds no
witness. Cold boot's probe checks the 1M code's lines only through the
premise of the "what each memory ignores" row.

Note 5. Survey §23 f. 4 gives the derivation and the three premises no
source states; f. 11 says which checks of it are genuine.

### 4.3 Pages, refresh and bounds

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A read on a new DRAM row is a page fault and takes 8 ticks instead of 4; IMP gives pages of 256 bits with 64K memories and 1,024 bits with 1-megabyte memories | IMP p. 19 | none; also: CMIS p. 42 (a same-page cube swap); DEF5 pp. 22-23 (pages of 256, 512 and 1,024 bits for 256-Kbit, 1-Mbit and 4-Mbit parts) | Single source | §2.5; §24 f. 14 | §5.4, §9.2 |
| Under the matching code a DRAM row holds 256, 512 or 1,024 consecutive addresses | derived from the inferred board wiring | none; also: IMP p. 19's two figures and DEF5 pp. 22-23's three, TMC's statements of the page lengths, not of the mapping that makes a page consecutive addresses; tape 2 `defs/beta/f6101/memory.lisp` keeps the 512-bit router area within one DRAM page | Inference | §23 f. 7; §24 f. 14 | §5.4 |
| How the new-page PALs decide a new page, and whether a change in a bit above the installed size counts | - | none; for the row lines: TMC's page-mode test changes MADDR bit 10 and expects a fault on every load in normal mode (tape 2 `uc-performance-monitor.sbin4`), which does not test a bit above the installed size (note 6) | Unknown | §23 f. 7; §33 f. 9 | §5.4; Q14, Q17 |
| The microcode sets the page mode: normal, always a fault, or never a fault | rev-4-uwdefs (ENC FLD A) | none; SEQSCH sheet 29 shows the page mode entering the new-page PALs, not what each setting does; the image sets a page mode in 9 words, and no record shows a normal path that depends on one [survey §21 f. 5]; also: tape 2 `diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4` (TMC diagnostic expects, static analysis: counted in the monitor's sticky page-fault mode, 2,000 MADDR loads alternating between two rows give exactly 2,000 faults in normal mode, none in "fault never", and some in "fault always" with one address repeated) | Single source | §21 f. 5; §23 f. 7; §33 f. 9 | §5.4; comp. §2.8, §3.8, §3.9 |
| Bounds: two windows (user or VP, and scratch) with 16-bit limits on bits 19:4 of the address being loaded, before the code's rearrangement; the limits load from the ALU output; an error latches only when BOUND-CHK asks | rev-4-uwdefs (LD MADDR, BOUND CHK) | SEQSCH sheets 22, 29, 30 (two Am29337 checkers on the ALU output); AMD88 pp. 3-104 to 3-107 (the part); also: OS88 p. 10 | Corroborated | §2.7; §15 f. 1, 7; §16 f. 34 | §5.6; comp. §2.8 |
| For an address loaded into MADDR every bound is inclusive, so a bound admits its whole 16-address block; the three errors are below the user window, between the windows and above the scratch window | rev-4-uwdefs (LD MADDR) | none; against: the March 1987 design, with one window, flags an address at or above the upper bound (DEF5 p. 7), the earlier revision of the same field text, which rev-4-uwdefs revises; also: tape 2 `boot/beta/f6101/init.lisp` (1990; a comment: the rev 4 upper bound is inclusive), tape 2 `diagnostics/microcontroller/f6100/uc-maddr.sbin4` (TMC diagnostic expects, static analysis, MADDR loads only: with the scratch window's upper bound at B, B + 15 passes and B + 16 sets the above-window error; with every bound but the user window's lower one at 0xFFFFF, 0xFFFF0 passes; with the user window's lower bound at B, B passes and B − 1 fails; no probe of the user window's upper bound); SEQSCH sheet 30 gives both checkers one PAL's inclusive-or-exclusive inputs, so the two windows follow one rule in a given word, and the part takes the choice on those inputs (AMD88 p. 3-109); mixed: every caller's user upper bound of 0x600 and the timesharing daemon's scratch lower bound one below the process's limit fit exclusive bounds too; cold boot's memory check and the timesharing daemon's scratch windows rely on inclusive upper bounds, noted, not counted (note 7) | Conflicting, resolved | §24 f. 2, 19; §36 f. 7; §38 | §5.6; comp. §2.8 |
| Whether, and how, the checkers flag the ALU output of a word that asks for the check without loading MADDR: the dispatch-table words, which load nothing, and checked bound loads | SEQSCH sheets 22, 30 (errors gated by BOUND-CHK alone; U292 decodes LD-MADDR into the checkers' edge inputs) | none; against comparing a checked bound load with the bound it replaces: tape 2 `diagnostics/microcontroller/f6100/uc-maddr.sbin4` (TMC diagnostic expects, static analysis: no above-window error after a checked load raises the scratch upper bound) (note 7) | Unknown | §21 f. 7; §38 f. 4, 6 | §5.6; comp. §2.8, §3.10; Q14, Q21 |

Note 6. *Inference* (manual §5.4): the PALs compare each row bit with
the MADDR line that holds it and ignore column bits, from their inputs
on SEQSCH sheet 29 [survey §23 f. 7].

Note 7. For the window row, the checkers' inclusive-or-exclusive inputs
are in the full record that survey §24 f. 19 summarizes: on SEQSCH sheet
30 they come from PAL U292, whose equations are not drawn, and the
Am29337 takes the choice for each bound from them (AMD88 p. 3-109,
Tables 1-2). Cold boot's dependence is not counted as use because the
failure it would show, a CM exception during the memory check, rests on
cm2's composite-error reading (`seq-composite-error`) as well as on the
bound; the timesharing daemon's is not, because no record shows a
process reaching the last block of its window [survey §36 f. 7; §38].
Every confirming source in that row is TMC's, and the rule is shown only
for words that load MADDR; other words are the next row. For the next
row, manual §5.6 and companion §3.10 state the question, manual §22
question 21 lists it, and it is design-microword.md §16.3 question 2,
from survey §21 f. 7; cm2 models it as the reading `seq-bounds-model`.
The cold boot, Lisp boot and timesharing daemon windows all have a user
lower bound of 0, so the dispatch words' check is unobservable if their
lower bound is inclusive too [survey §38 f. 4] (check 14).

### 4.4 Chip select, other paths and the matrix boards

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Chip-select values are physical chip numbers: the chip's index plus a chip offset that cold boot finds and keeps in scratch RAM | tape 2 `cmis/uc/f6101/mi-read-write.lisp` | used by the 1991 slice reads and cold boot's chip-offset probe: one use; also: `shuffle-and-transpose-uc.lisp`, and the slice write, which adds the offset at scratch location 941 to twice the section number (survey §28 f. 7) | Single source | §19 f. 11; §22 f. 10; §28 f. 7 | §5.7, §14.3, §16.4 |
| The microcode can use CM memory as scratch through a direct read and write function (CM-RW); how it works is not described | rev-4-uwdefs (ENC FLD B) | none; the image issues it in 12 words (note 8) | Single source | §19 f. 4 | §5.7, §5.8; comp. §3.9 |
| The chip-select register has 13 bits, loaded from the Y bus and readable on the D bus | rev-4-uwdefs (DBUS SRC SEL) | for: SEQSCH sheet 33 (a latch for bits 12 and 7:0, the CHIPSEL PAL for bits 11:8); against: SEQSCH sheet 43, a block diagram that draws 12 bits; rev-4-uwdefs, a witness of another kind than the drawings, settles it | Conflicting, resolved | §19 f. 13 | §5.8 |
| The sequencer drives bits 4:0 to the processor boards as a chip address, bits 8:5 as a board address and bit 12 as REG0 | SEQSCH sheet 36 | none | Single source | §19 f. 13 | §5.8 |
| How the processor boards decode these lines into each chip's select pin and into the matrix RUG, and what bits 11:9 select | - | none | Unknown | §19 f. 13 | §5.8; Q15 |
| Which tag an I/O register read's word takes, and so which member of a gang of 8,192-processor sections answers the host's read after it: TMC's framebuffer read routine puts the board's backplane pair in chip-select bits 11:10, which a tag from bits 10:9 would not follow, and IORD among the QTR PAL's inputs is a lead to another rule | - | none | Unknown | §58 f. 4; §52 f. 19 | §5.8, §11.3; Q15 |
| A section's value selects that section's chip with that physical address, and a value that names none of its chips selects nothing, with the sequencer IDs and board configurations that the 1991 loader writes into register 2 | derived from how the 1991 routines compute values (tape 2 `mi-read-write.lisp`, `common-ucode-interface.lisp`) | none; cold boot's chip-offset probe works only this way, and the slice reads take all ones from the other sections; the CHIPSEL and QTR PALs take register 2's ID and configuration lines, so the decode may depend on them (survey §52 f. 17, 21) | Inference (cm2) | §19 f. 11-13; §52 f. 17, 21 | `chip-select-decode`, `chip-select-unmatched`; Q15 |
| Each processor board has a register block, the matrix RUG, reached by READ or LOADI with chip-select bit 12: register 0 status, 1 the configuration EEPROM, 2 a bus-parity clear | 1991 definitions (`matrix-board-specification.sbin4`); tape 2 `common-ucode-interface.lisp` | none; also: TR88 p. 7, which calls the processor boards matrix boards (note 9) | Single source | §19 f. 13; §22 f. 10; §25 f. 13 | §5.8, §16.4 |
| Board status register: cube-dimension parity errors 6:0, thermal warning 8, instruction, I/O and MADDR parity 11:9, memory-part code 14:12, busy 15; bit 7 has two names | 1991 definitions (`matrix-board-specification.sbin4`, bit definitions) | against: the same file's register map (note 10) | Conflicting | §19 f. 13 | §5.8 |

Note 8. No record identifies the routines of the 12 words, so whether
a normal path uses CM-RW is not recorded. CM DRW, an input of the
CHIPSEL PAL, is read as the CM-RW strobe from its name alone
(*inference*, manual §5.8).

Note 9. Cold boot clears every board's bus parity through register 2, a
write whose effect nothing in cold boot observes, so it is not use. Its
hot-board check reads bit 8 of each board's register 0 [survey §22 f.
10]; a board without the register would leave the bus undriven and look
hot, but no record shows that failure, so the read is not counted.
Register 1, the configuration EEPROM, rests on the definitions alone;
configuration tools, not cold boot, use it. A matrix board is a
processor board: TR88 p. 7, a paper by TMC authors, calls each of a
subcube's 16 processor boards, with 32 processor chips, a matrix board
(manual §5.8) [survey §25 f. 13]. TR88 is a TMC statement like the
definitions, so it settles what the software's name means but adds no
witness to the register block. *Inference* (manual §5.8): the five low
chip-select bits number a board's 32 chips; the 1991 fault-finding code
agrees, marking board b by writing chips 32b to 32b + 31 (tape 2
`hardware/error/f6101/find-cm-error.lisp`) [survey §25 f. 15], but a
fault-finding tool is not the product, so this is not use. *Inference*
(manual §5.8): REG0 makes a board answer with its register block; the
March 1987 definition describes such a bit, REG SEL, which with the
five-bit chip address reads registers on the matrix board, and gives
that address 32 chips to a board (DEF5 pp. 11-12) [survey §24 f. 14].
Survey §19 f. 13 calls the register block established.

Note 10. The register map gives every status field one bit, the part
code included, and names bit 7 a dimension-control parity error; the
bit definitions, which the status printer uses, give the part code
3 bits and define both names at bit 7. The manual adopts the bit
definitions. design-array.md's `board-status` reads bit 7 as 0, as
TMC's status tester expects of a working board [survey §39].

**Where cm2 depends on it.**

- **Node words.** design.md §5.1 and design-array.md §5.5 rest on the
  node word order, a Single source row known by use.
- **Address to row.** `memory_row_index()` (design-array.md §5.5) masks
  the address to the installed size, which rests on the "what each
  memory ignores" Inference, drawn from the single-source line table,
  and, before the probe, on the alias Unknown; that is the inference
  `memory-address-alias`, design.md §5.2, design-array.md's refusal of
  262,144-bit machines, the MADDR risk of its §16.1 and its §16.3
  questions 5 and 6. The inferred board wiring bears on pages (the DRAM
  model) and on agreement with SPRINT, not on the row index [survey §23
  f. 5].
- **Chip selection.** `selected_chip()` (design-array.md §6.8) rests on
  `chip-select-decode`, `chip-select-unmatched` and `undriven-bus-ones`,
  and through them on the chip-offset row, the unknown board decode and
  the REG0 inference. design-partitions.md's quarter tag takes the same
  section bits (its invariant M8), so it rests on the same rows.
- **Matrix boards.** The bounded matrix-board part (design-array.md
  §7.2) and `board-status` rest on the register-block and status rows,
  as do the §16.1 risks for cold boot's bus-parity clear and its write
  on a 128-board section; `board-status-loadi`, the model of that
  write and of the LOADIs `cmverify`'s hot-board check leaves addressed
  to a board's register 0, rests on the two rows for those LOADIs'
  effect (section 13.2) and on the diagnostics row for the check
  (section 13.4).
- **Pages and bounds.** The page rows feed the DRAM model, which
  design-microword.md assigns to `design-timing.md` (its §16.3 question
  3 carries the page mode there). The bounds Unknown is
  design-microword.md §16.3 question 2.
- **CM-RW and the board's other registers.** The single-source CM-RW
  row and the definitions-only EEPROM register are behind
  design-array.md §16.1's high-likelihood risk that `cmverify` stops on
  the direct path, the configuration EEPROM or forced board parity.

## 5. ECC and the flipper

Memory checking, [manual §5.5](cm2-manual.md#55-error-checking), and the
chip's permutation network, the flipper
([manual §7.3](cm2-manual.md#73-news-grids)). Both come from BETA. TMC's
1991 tables reproduce BETA's and count with it as one witness;
[survey §19](research-survey.md#19-the-1991-beta-definitions-and-the-6104-image-checked-for-the-array)
compares them and computes what the tables imply. The RAM parts that
hold the check bits are in section 4.1, note 2.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The code: six check bits per chip's 16 data bits, each the parity, or its inverse, of 8 data bits; each data bit enters three checks, with distinct columns; single errors are corrected, even syndromes are uncorrectable | BETA pp. 21-22 | none; also: the 1991 table, TMC's ECC model `ecc.lisp`, TS90 p. 92 (16 data and 6 check bits per chip) | Single source | §19 f. 7 | §5.5 |
| In parity mode ECC pin 0 carries the even parity of the 16 data pins and pins 1-5 copy data pins 1-5; an error loads the syndrome and a code into the RUG error register, and a corrected error reaches the error pin only with Signal-All-Errors set | BETA pp. 14, 16, 21-22 | none; also: `ecc.lisp` (parity mode) | Single source | §19 f. 7 (parity mode only) | §5.5 |
| Check bits 0-3 are inverted | BETA p. 22 (the table) | for: the 1991 model, which inverts 0-3; against: BETA p. 22's note (bits 0-2); manual §22 Q3 keeps the question open | Conflicting | §19 f. 7 | §5.5; Q3 |
| Error codes: a corrected single-bit error is code 3, an uncorrectable error code 4 | BETA p. 14 (the table) | for: the 1991 definitions, which keep the table; against: BETA p. 14's text, which calls the corrected error code 4; the later 1991 definitions settle it | Conflicting, resolved | §19 f. 8 | §5.5 |
| Every cycle that reads memory into the chip checks it, LOADI included; STORE checks nothing | BETA p. 21 | against: BETA p. 29's pin table, which lists memory errors for STORE and only instruction errors for LOADI (note 1) | Conflicting | - | §5.5; `memory-check-in-loadi` |
| The chip delivers the corrected word, READ included, but does not write it back; the bit stays wrong until rewritten | derived from BETA pp. 8, 14, 21 (the memory pins are undriven in LOADA, LOADB and READ) | none | Inference | - | §5.5 |
| An odd syndrome that matches no column is uncorrectable | derived from BETA p. 22, which guarantees only even syndromes, and from the 1991 syndrome table | none | Inference (cm2) | §19 f. 7 | `uncorrectable-syndrome` |
| A mode change needs a word whose check bits match in both modes; 205 is the lowest | BETA p. 21 (the rule) | for: the table's rows, under which the 1991 model's search also finds 205; against: BETA p. 22's note, under which the lowest is 130 (the check-bit conflict above), and BETA's example, 16, which fits no convention tried | Conflicting | §19 f. 7 | §5.5; Q3 |
| The error pin signals a cycle's error in the following cycle | BETA pp. 21, 29 | against: BETA p. 28's pin table ("during current cycle") | Conflicting | - | `error-sense-path` |
| Flipper: four stages of eight exchangers, stage s pairing outputs 2^s apart, each Flip0 or Flip1 bit swapping one pair; it permutes the 16 sums before a STORE writes them | BETA pp. 8-9, 16, 19-20 | used by the 1991 global add and count, by scans, and by the 24 words that load flipper settings; also: the 1991 control-bit table (note 2) | Corroborated | §16 f. 15, 44; §19 f. 6 | §7.3 |
| A setting's entry i names the processor whose sum goes to pin i, with the stages applied in order | derived from BETA p. 20 and the 1991 table | none; the reading fits all 25 BETA rows and all 41 settings of 1991, the inverse reading only 7 and 23 of them | Inference | §19 f. 6 | §7.3 |

Note 1. The manual states only that every memory read is checked;
cm2 follows p. 21 (design-array.md §16.2, BETA item 9 and
`memory-check-in-loadi`).

Note 2. That RUG reads also pass through the flipper rests on BETA
p. 9 alone. BETA's Table III and the 1991 table give seven named
settings (WEST, EAST, NORTH, SOUTH, X, Y, Z) different permutations,
each consistent with its own processor numbering [survey §19 f. 6;
manual §7.3]; cm2 models the network and uses no names.

**Where cm2 depends on it.** design-array.md uses these rows in four
places: §5.5 computes check bits with the table's rows 0-3 (a conflict
that manual §22 question 3 keeps open); §6.6 changes modes at word 205,
which follows from the same rows; §6.5 builds the flipper from Flip0 and
Flip1 with no named settings; §6.7 records errors. The inferred and
conflicting rows are registered in design-array.md §16.2 as
`uncorrectable-syndrome`, `read-data-corrected`,
`memory-check-in-loadi`, `route-check-lanes`, `error-register-contents`,
`error-pin-enables`, `pending-error-any-opcode` and `error-sense-path`,
and settled in its list of BETA's disagreements with itself (items 1-3
and 9-11). The unit tests that reproduce the 1991 tables
(design-array.md §11.2) show that cm2 matches the software, not the
chips. design-array.md §16.1's risk that the error latency of 3 is wrong
by a cycle rests on the error-pin row and on the sequencer's error lines
(section 8.1).

## 6. SPRINT and the FPUs

SPRINT, the two Weitek FPUs, SPRINT indirect addressing and the
fieldwise and slicewise layouts:
[manual §6](cm2-manual.md#6-floating-point-sprint-and-the-weitek-fpu).
The microword's floating-point fields are in
[companion §3.6](cm2-manual-microcode.md#36-the-literal-and-its-overlays).
No SPRINT specification was found [survey §14], so SPRINT rests on TMC's
statements and the 1991 software. The WTL3164 rests on Weitek's data
sheet [survey §57], with two vendor documents that describe it from
outside. SPRINT's
row and column are in section 4.2, and cold boot's FPU probe in section
13.2.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Each node of 32 PEs has a SPRINT chip between its memory and its FPU (the no-FPU row covers nodes without one); SPRINT moves the node's 32-bit word whole (slicewise), where each PE takes one bit (fieldwise) | CMIS pp. 7-8 | used by the image's floating-point words, in which SPRINT operations read and write memory; also: TS90 pp. 92-93, HA88 p. 11, TGF p. 3, P547 FIGS. 3-5 | Corroborated | §2.2, §2.3; §19 f. 2, 5 | §5.2, §6.1, §6.2 |
| SPRINT is present on machines without an FPU | CMIS pp. 7, 9 | none (note 1) | Single source | §22 f. 5 | §3.1, §16.4 |
| SPRINT's devices: 32 x 32 transposers with self-advancing pointers, A-C and a fourth, D, on later chips; a bypass register; a conditionalization register; a 32 x 13 status transposer | CMIS pp. 8-9, 11 | none; also: HA88 pp. 10-12 (three transposers), FPALG p. 5 and P547 FIGS. 4-5 (four); cold boot's probe tells three from four (note 2) | Single source | §2.3; §14; §22 f. 5 | §6.2, §21 |
| A clear condition bit takes float-bus reads from the bypass and writes from the companion transposer; FPU status enters the status transposer a fixed number of cycles after each dynamic instruction | CMIS pp. 9, 23 | none; also: HA88 p. 15 (the purpose) | Single source | §2.3 (the transfers only) | §6.2, §6.3 |
| WTL3132 status slices: the zero flag in the slice after FPEX's, FPCN in the next; status pins 2 and 3 unconnected | used by Paris's WTL3132 comparisons (tape 2 `wtl3132-vp-macros.lisp`, `wtl3132-uc.lisp`) | against: VAS87 p. 3 and CMIS p. 37, TMC's statements, which put FPCN on status pin 0 and the zero output on pin 1, if the slices take the pins in order, as the 1991 code reads the WTL3164's four status bits (tape 2 `mi-w64-pipes.lisp`); the use settles the slices for the boards that ran the 1991 code (note 9) | Conflicting, resolved | §44 f. 5 | §6.3; `wtl3132-status-wiring` |
| SPRINT forms the status transposer's eight decoded bits itself, from FPEX and the four status pins | derived from P547 col. 7 (a decoder in front of the status array) and the 1991 definitions' pinout (no other status inputs) | none | Inference | §44 f. 5 | §6.2 |
| How SPRINT decodes those eight bits | - | none; no microcode routine that tests captured bits reads their slices, and a diagnostic and time sharing's save copy them to memory (note 10) | Unknown | §44 f. 5 | §6.2; `sprint-decoded-status` |
| A 3-bit SPRINT opcode in microword bits 85-87 | ARC611 `mop/beta/f5300/sprint-macros` (field names); rev-4-uwdefs | SEQSCH sheet 27 places the field; used by the image's SPRINT operations (note 3) | Corroborated | §13; §15 f. 13, 15; §19 f. 2, 5 | §6.2 |
| SPRINT takes its controls from the same 16 instruction bits as the processor chips | derived from the SPRINT words that carry instruction bits, and from the SPRINT macros, which name FLAG, ALU and PMODE fields and check collisions with Beta fields | none | Inference | §19 f. 1-2 | §4.3; comp. §3.11 |
| Ten SPRINT registers reached by SPRINT-RUG; register 4 is the configuration register (memory size, even and odd, enables) | 1991 definitions (`sprint-chip-specification.sbin4`) | none; also: CMIS p. 23; cold boot writes all ten and sets register 4 (note 4) | Single source | §22 f. 5; §23 f. 1 | §6.2, §16.4 |
| SPRINT's pins: the memory bus in two 16-bit halves with six check-bit pins each, ten address outputs, the float bus, FPEX and four status pins, the instruction and opcode pins, an error output and a global pin; none for the cube wires, the router or NEWS, so data that changes nodes crosses the chips' cube wires | 1991 definitions (`sprint-chip-specification.sbin4`, the pinout) | none; also: VAS87 p. 3 (the same buses); the image's cube swaps pass words between SPRINT and the chips over the memory bus (note 12) | Single source | §44 f. 9, 10 | §6.2 |
| Words that SPRINT stores carry the processor chips' check bits for their data, and SPRINT checks the words it loads with the same code | used by the 1991 code, in which the chips load, in ECC mode, words that SPRINT drives (31 literal words of each layout, in cube swaps and the router's backward pass) and read SPRINT's stores in ECC mode, and SPRINT takes in words that a chip STORE drives (42): one use | none; also: VAS87 p. 10 (SPRINT corrects single-bit and detects double-bit errors), tape 2 `ecc-tests.sbin4`, tape 2 `find-cm-error.lisp` (SPRINT's syndromes decoded with the chips' table) | Single source | §19 f. 5; §44 f. 9, 10 | §5.5 |
| SPRINT itself drives those check bits, on six check-bit pins per half joined to the ECC pins of that half's processor chip | derived from the 1991 definitions' pinout (`sprint-chip-specification.sbin4`) and VAS87 p. 3 | none; the processor board or the chips could drive the bits instead (note 5) | Inference | §44 f. 10 | §5.5; Q20 |
| A node's FPU is a WTL3132 or a WTL3164 | CMIS p. 9 | used by the image's two layouts, each driving one FPU, which cold boot chooses by its FPU probe; also: UG61 p. 22 | Corroborated | §6; §16 f. 39; §22 f. 6, 8 | §6.3, §10.3 |
| A node may have no FPU | CMIS p. 9 | none; cold boot's probe has an outcome for it, but what a node without an FPU answers is unknown (next row) | Single source | §22 f. 6 | §6.3 |
| What a node without an FPU returns to cold boot's probe, and so which answer a machine without FPUs gets | - | none | Unknown | §22 f. 6 | §6.3, §16.4; Q16 |
| WTL3132: denormals flushed, NaN and infinity operands undetected, round to nearest only, multiply-accumulate unrounded | WTL3132 p. 43 | none; also: WT3X64 p. 6 (the same vendor) (note 6) | Single source | §7 | §6.3 |
| WTL3132 mode register: 13 bits, M0 to M12, that fmode loads from its instruction word, with the meanings and forbidden pairs manual §6.3 tabulates | WTL3132 pp. 37-39 | none | Single source | - | §6.3 |
| The 1991 initialization loads the WTL3132 mode register with 0x5B8: input and output bypass on, FPEX enabled and active high, fix toward negative infinity | tape 2 `wtl3132-init-uc.lisp` | the image's fmode word unpacks to the same value under the 1991 field lists | Direct | §44 f. 12 | §6.3 |
| WTL3164: single and double precision, divide, square root, conversions, integer and logical operations, 32 registers; doubles cross the 32-bit bus in two halves | CMIS p. 9 | WTL3164 pp. 1-5, 15, 152-155 (the vendor data sheet); also: WT3X64 pp. 13-18 and NS32580 pp. 4, 6, 11, 20-23, vendor documents of the same kind | Corroborated | §2.3; §14; §57 f. 1-4 | §6.3 |
| FPU instruction: a 9-bit static part and a 24-bit dynamic part, one per cycle, the static part latched on the boards; for the WTL3164 the static part holds the function code and four input selects, the dynamic part four register addresses and XCNT | CMIS p. 9; TGF p. 4; ARC611 `wtl3164-macros` (the WTL3164 fields) | none; also: rev-4-uwdefs's static and dynamic overlays [survey §13]; WTL3164 pp. 6-7 and NS32580 pp. 20-21 give the chip's fields, of which the CM-2's are the 33 bits with the C and D addresses as one, a match the manual draws by inference (note 7) | Single source | §2.3, §2.5; §13; §14; §57 f. 1 | §6.3; comp. §3.6 |
| On the 1991 WTL3132 boards the instruction formed in a word executes only if the next word is dynamic, and the dynamic latch holds its value through the other words | derived from the image (the multiply pass's extra word, cold boot's FPU probe), VAS87 p. 22, and TMC's comments on a matrix-board stall bug (tape 2 `ucmacros.lisp`, `mi-fpu-pipes.lisp`) | none; the image rules out the documented rule of WTL3132 p. 30 and VAS87 p. 22, and one other timing fits the same code (note 11) | Inference | §44 f. 13 | §6.3 |
| WTL3164 functions and operand selects: the function codes; a compare's operands from MAIN and MBIN, AAIN and ABIN choosing FPCN's condition; the monadic groups, the multiplier groups taking the MAIN operand and the ALU groups the AAIN operand; the concurrent and chained multiply-adds | WTL3164 pp. 109-140, 152-155 | TMC's statements: the 1991 compare and square-root statics (tape 2 `compares.lisp`, `sqrts.lisp`) and the stencil code's comments (`mi-general-stencil-2.lisp`); used by Paris's square roots, whose shipped IMP takes the operand through MAIN (note 14) | Corroborated | §57 f. 3, 4, 7, 21, 22 | §6.3 |
| The WTL3164 pipeline: a result written two cycles after issue; a chained multiply's product feeds the add of the chained instruction issued two cycles later, whose sum lands two cycles after that; so the convolution compiler multiplies at k, adds at k + 2 and stores at k + 4 | TGF p. 4 | WTL3164 pp. 50-53, 61-63, 119-121 (the vendor data sheet); also: WT3X64 p. 16; TMC's stencil comments (tape 2 `mi-general-stencil-2.lisp`) | Corroborated | §2.3; §57 f. 6, 7 | §6.3 |
| WTL3164 status registers SR0 to SR2: fast mode, rounding, internal NEUT, FPEX pulsed or sticky, the multiplier's latency mode, the I/O mode, FPEX delay, bypass, six trap enables and the denormal and underflow controls, as manual §6.3 tabulates | WTL3164 pp. 66-67, 71-73 | against: WT3X64 p. 24 and NS32580 p. 22, vendor documents of the same kind, which make SR2 bits 2 and 4 trap enables, and NS32580 p. 22 at SR0 bits 3 and 5; the manual adopts the data sheet (note 13) | Conflicting | §57 f. 10, 11 | §6.3 |
| WTL3164 status registers SR3 to SR11: the sticky flags; the units' destinations and unit status codes, the carry, the last compare, divide in progress and FPEX taken, which the chip writes as results land | WTL3164 pp. 66-69, 76-83 | none; also: WT3X64 p. 24, a vendor document of the same kind, which agrees | Single source | §57 f. 11, 14 | §6.3 |
| WTL3164 exceptions: NaN, denormal, division by zero and invalid are source exceptions, detected in a unit's first stage, and overflow, integer overflow, underflow and inexact result exceptions; FPEX signals an enabled one, undelayed at the end of the cycle that detects it | WTL3164 pp. 52, 57, 64, 71-75 | none; also: WT3X64 p. 18 and NS32580 p. 22, vendor documents of the same kind | Single source | §57 f. 6, 8, 9 | §6.3 |
| WTL3164 status codes: the sixteen 4-bit codes in the order of TMC's status decoding, from +0 to NaN, the higher code winning; TMC's second set is the unit status of SR6, SR10 and SR11 | tape 2 `wtl3164-spec.sbin4` | WTL3164 pp. 64, 77 (the vendor data sheet); used by the 1991 compare routines, which test codes 0, 4, 5 and 15 for equal, greater, less and unordered (tape 2 `mi-w64-pipes.lisp`) | Corroborated | §57 f. 8, 14 | §6.3 |
| The 1991 set-up issues a RESET and loads SR1 with 0x48, SR0 with 0x01 and SR2 with 0x28, the words cold boot's WTL3164 test expects to read back, in steps numbered as Weitek's suggested start-up and taken in another order; by the SR0 to SR2 row, operand bypass, I/O mode 8, fast mode, rounding to nearest even, the two-cycle latency mode, denormal operands read as zero, and traps for division by zero and overflow only | tape 2 `wtl3164-init-uc.lisp` | ARC611 `etc.sun4/coldboot-paris` (the expected words; static analysis); also: WTL3164 pp. 140, 156 (RESET and the suggested steps) | Direct | §22 f. 6; §57 f. 20 | §6.3, §16.4 |
| WTL3164 results with traps disabled: underflow judged after rounding, 0 in fast mode and, with UNF CONTROL 0, an unrounded normalized number in IEEE mode; denormal operands read as zero or raising the denormal exception, by SR2 bit 4; invalid for the standard's invalid operations, with a NaN result, the chip's own being the default NaN; overflow to infinity or the largest finite value; single-precision FLOAT truncating | WTL3164 pp. 67, 71, 73, 130-133, 159-161 | none | Single source | §57 f. 4, 11-13 | §6.3 |
| WTL3164 status timing: a code valid from the second half of w + 2, a concurrent pair's two codes in that cycle, code 4 in a stalled slot, a source exception's FPEX in the issue cycle | WTL3164 pp. 64-65, 74-75, 84, 167 | none | Single source | §57 f. 8, 9 | §6.3 |
| WTL3164 divide and square root: latencies of 10, 17, 16 and 30 cycles at twice CLK and 17, 31, 28 and 57 at once CLK; the unload waits for a free multiplier cycle; a second operation issued too early is ignored | WTL3164 pp. 58, 60 | TMC's statements: the 1991 pipe source's latencies, 10, 16, 17 and 30 (tape 2 `mi-w64-pipes.lisp`); also: WT3X64 p. 16 | Corroborated | §57 f. 18 | §6.3 |
| The CM-2's boards clock the WTL3164's divide unit at twice CLK | used by the 1991 delay pipes and Paris's tangent and logarithm routines, which issue divides and square roots at the twice-CLK latency less one, the earliest WTL3164 p. 60 accepts, the double divide's pipe at the latency plus one, so that at once CLK the chip would ignore them and Paris's divides would go wrong (ARC611 `paris-ucode.cs`, `math-library.ilb`) | none; also: CMIS pp. 31-32, whose waits fit the twice-CLK latencies and fall far short of the once-CLK ones, and the 1991 pipe source's latencies (tape 2 `mi-w64-pipes.lisp`); the manual labels it an inference | Single source | §57; §62.1 | §6.3 |
| The 1991 delay pipes issue the next long operation at the latency less one, the double divide's, three instructions after a wait of the latency less three, at the latency plus one; each collects status at the latency plus one; Paris's tangent and logarithm routines start four divides at the latency less one, or at the latency where the microcode loop that steps through the routine closes between two | ARC611 `paris-ucode.cs`, `math-library.ilb`; tape 2 `mi-w64-pipes.lisp`, `defs.lisp`, `trig-imps.lisp`, `scaling-imps.lisp` | the pipe source's own cycle comments count the same | Direct | §62.1 f. 3-8 | §6.3 |
| What an enabled overflow delivers on a WTL3164 machine | PARIS60 p. 707 (the "biased" result) | against: WTL3164 pp. 110-134, 161, whose maps do not mark the overflow enable as changing a result and whose overflow rule gives infinity or the largest finite value; Paris's 1991 routines store the chip's result untouched and rescale nothing (tape 2 `basics.lisp`, `defs.lisp`, `sprint-init.lisp`), so the conflict is about the chip; nothing settles it, and the manual leaves it unknown | Conflicting | §57 f. 13; §62.2 | §6.3; Q8 |
| Whether a NaN operand sets the invalid flag as well as the NaN flag, which WTL3164 p. 161 lists among the invalid operations while pp. 64, 67-68 and 115 give it an exception of its own; what IEEE mode delivers for an underflow with UNF CONTROL 1; the sign and flags of fast mode's underflowed zero; an out-of-range conversion's value; what the inexact enable changes; whether the boards stall the chip in a word without a dynamic part that another such word follows, the 1991 pipelines showing that they hold no STALL- before a dynamic word | - | none | Unknown | §5; §14; §44 f. 14; §57; §62.1 f. 11 | §6.3; Q8 |
| Indirect addressing: per-node offsets from a transposer are added to a base, SPRINT register 0 (VP base) | CMIS pp. 38-39; tape 2 `paris/hardware/sprint/f6100/aref-aset-uc.lisp` (register 0) | used by `cmverify`'s indirect-addressing test (RN611 pp. 30-31) and by the 1991 array-reference routines, which load VP base with the array's offset: one use (note 8) | Corroborated | §2.3; §22 f. 5 | §6.4, §16.4, §18 |
| Each offset is checked against a bound, SPRINT register 1 (VP size) | CMIS pp. 38-39; tape 2 `aref-aset-uc.lisp` (register 1) | none; the array-reference routines load VP size with the user's memory limit less the offset, but no record shows an access reaching the bound, so the load is not use (note 8) | Single source | §2.3 | §6.4 |
| On WTL3132 nodes, single-precision divide and square root are not IEEE-compliant | PARIS60 p. 702 (the 6.1 release notes) | for: WTL3132 p. 41, consistent (its divide sequence gives about 22 bits); against: PARIS60 p. 35 (correct rounding in all cases), earlier than the release note; the later release note settles it | Conflicting, resolved | - | §6.3, §19.5 |
| Without FPUs, Paris's multiply and divide round by adding the first discarded bit with no sticky bit, so an exact tie rounds up; the add rounds to nearest even | ARC61 tape 2 `beta-float-ops.lisp` (ROUND-RESULT-AND-MOVE-WITH-OVERFLOW-CORRECTION-INTERNAL, ROUND-LARGEST-FIELD), compiled unchanged into the 6.1.04 image | against: PARIS60 p. 702 (accurate and, where IEEE defines the result, compliant), which the source contradicts for ties; cm2's runs of the image round one halfway product up, the same artifact run rather than a second witness | Direct | §18.2-18.3; §66 f. 3 | §19.5 |
| Without FPUs, the add's alignment leaves one bit per pass out of the sticky bit, so a sum just above a tie can round down | derived from ARC61 tape 2 `beta-float-ops.lisp` (UNSIGNED-SHIFT-RIGHT-WITH-STICKY-BIT-COMPUTED); the scan and move macros it calls are defined in no recovered source | none; cm2 gives 78 of 8,192 single sums one unit low, which does not separate TMC's code from cm2's execution of it | Inference | §66 f. 3 | §19.5 |
| Without FPUs, a zero divisor gives a zero signed by the exclusive OR of the operands' signs and sets overflow; an overflowing result becomes an infinity and an underflowing one zero | ARC61 tape 2 `beta-float-ops.lisp` (IF-ZERO-OPERANDS-CLEAR-RESULTS-INTERNAL, SET-TO-INFINITY-IF-OVERFLOW, CLEAR-IF-UNDERFLOW-IN-THE-EXPONENT) | for: PARIS60 p. 707 (division by zero sets the test and overflow flags; underflow gives zero); against: PARIS60 p. 707 (0.0 or a quiet NaN on overflow without 64-bit FPAs), which the source contradicts | Direct | §66 f. 2, 3 | §19.5 |

Note 1. Cold boot sets up and probes SPRINT on every machine, but it
has no outcome for a machine without SPRINT, an argument from silence
that does not count as use [survey §22 f. 5].

Note 2. HA88 (April 1988) gives three transposers, FPALG (July 1987)
plans four, and P547, which continues an application filed in April
1988, describes four. *Inference* (manual §6.2): SPRINT was built first
with three transposers and later with four. Cold boot's probe would
report three on a chip without D, so it is not use.

Note 3. The opcode's values, SOP, ISOP, SPRINT-RUG, LBL and LBH among
them, rest on the macros and rev-4-uwdefs alone: the drawing places
the field, and the image, which issues each kind of SPRINT operation,
shows that the codes work as used, not what each does. *Inference*
(manual §6.2): LBL and LBH load the bypass register's low and high
halves from the instruction stream; only their names support it.

Note 4. No record shows what a SPRINT that missed cold boot's set-up
would do, so the writes are not counted as use.

Note 5. In the image every word with CM opcode 0 that writes memory
issues SOP, ISOP or SPRINT-RUG [survey §19 f. 5]. The use in the row
above shows that the stored check bits are the chips' code, not who
puts them on the check lanes. Manual §5.5 states the inference, manual
§22 question 20 keeps the driver open, and design-array.md §16.3
question 3 takes its answer from design-sprint-fpu.md §6.7.

Note 6. PRN51 p. 14 concerns Paris 5.1 on whatever FPU is installed,
not the part, and CMIS p. 9 refers the reader to Weitek's manual. CMIS
p. 9 and UG61 p. 22 call the chip IEEE compliant; the vendor's list of
deviations is the specific statement, and design.md §6 and
design-fpu.md §6.3 follow it. Whether Paris uses the multiply-accumulate
is unknown (manual §19.5).

Note 7. *Inference* (manual §6.3): the 9-bit static and 24-bit dynamic
parts are the WTL3164's code word with the C and D addresses as one, as
the NS32580 drives it, so the vendor sheets are not counted. No record
documents a dependence of the floating-point words on the split, so they
are not counted as use either. No record reads `wtl3164-macros`; survey
§14 records the NS32580 fields and survey §57 the chip's.

Note 8. The manual cites the register change log and the loads from the
file; no dated record holds them. That deselected stores go to a
scratch address rests on CMIS p. 38 alone, and that register 2, VP
scratch address, is that address is an *inference* from its name: the
file never loads it.

Note 9. VAS87 and CMIS are one witness. They disagree with the 1991
code only if the status transposer takes the pins in order on WTL3132
boards, as the code reads the WTL3164's status bits; nothing found
gives the order (manual §6.3). Paris's comparisons would give wrong
results with the two signals swapped, so the slices' reading is use
[survey §44 f. 5]; which pin carries which signal stays unknown. That
pins 2 and 3 read 0 is cm2's reading of an unconnected input,
`wtl3132-status-wiring`.

Note 10. cm2 reads the eight decoded bits as 0,
`sprint-decoded-status`, a stand-in for the unknown decoding that is
recorded wherever a captured slice that depends on it is read
(design-sprint-fpu.md §6.6).

Note 11. Under the documented rule, the word that latches a static part
cancels its own instruction [WTL3132 p. 30; VAS87 p. 22]. The image's
multiply pass rules that out, and cold boot's probe rules out a rule
that cancels the next word's instruction [survey §44 f. 13]. The other
timing that fits the code is the documented rule with the static part
reaching the chip one word ahead of the dynamic part (manual §6.3).
TMC's code assembles the extra dynamic word for the WTL3132 only, and
its WTL3164 pipelines say they run on boards without the bug, so the
row concerns WTL3132 boards.

Note 12. VAS87 and the 1991 definitions are TMC's statements and count
once. The cube swaps show the memory-bus path working, not that SPRINT
lacks other pins, so they are not counted as use [survey §44 f. 9;
manual §6.2].

Note 13. At SR0 bit 3 Weitek's data sheet and slides name an internal
NEUT switch and the controller data sheet an internal abort. At bit 5
Weitek's data sheet reserves the bit, the slides give 0 and the
controller data sheet an interlock enable. The slides and the controller
data sheet make SR2 bits 2 and 4 the underflow and denormal enables,
which Weitek's data sheet makes controls and describes at length
[WTL3164 pp. 67, 73]. The 1991 set-up clears all four bits, so the
CM-2's setting is known under every reading; under the data sheet's it
reads denormal operands as zero. Vendor documents are one kind of
witness, so nothing outside them settles the disagreement; the manual
follows the data sheet, Weitek's own and fullest account (manual §6.3).
TMC's field names may follow Weitek's own documents, so they are not
counted as a witness.

Note 14. The bring-up run of survey §57 f. 22 recorded the guest's
Paris square roots on a WTL3164 machine. The shipped IMP issues FSQRT
with MAIN 1 and AAIN 0, its operand in the register AADD names and X
never loaded, so Paris's square roots depend on the multiplier groups'
taking the MAIN operand: use. The run's results, +0 for every square
root, are cm2's model's, which takes the AAIN operand, not the
machine's.

**Where cm2 depends on it.**

- **SPRINT model.** `design-sprint-fpu.md` builds SPRINT from CMIS's
  single-source devices and conditional-transfer rows, and takes the
  SPRINT revision from the devices row. Its stores carry the chips'
  code by the two check-bit rows (`sprint-check-bits`), and its status
  lines follow the WTL3132 slice row (`wtl3132-status-wiring`) and give
  the decoded slices 0 (`sprint-decoded-status`).
- **FPU models.** `design-fpu.md` builds them on the single-source FPU
  instruction row. Its WTL3132 executes by the STALL row
  (`wtl3132-stall`, recorded in every dynamic word). It builds the
  WTL3164 from Weitek's data sheet as TMC's boards wire it (survey §§57,
  62), labelling what the sheet leaves open, the enabled-overflow result
  first among them (`wtl3164-trap-results`, recorded at every overflow
  with the enable set). Its host floating-point fast path, `fpu-host`,
  takes only operations whose Weitek behaviour the model pins as IEEE
  arithmetic, is defined as equal to the SoftFloat path, and leaves the
  rest, such as the Weitek's NaN results, on that path; host
  measurements §9 records the host's controls it relies on. The
  WTL3164's tininess, judged after rounding, is the data sheet's
  (WTL3164 p. 161; survey §57 row 59). The WTL3132's data sheet does
  not say whether that chip judges tininess before or after rounding
  (WTL3132 p. 43), so the WTL3132 model's after-rounding test is a
  reading, `wtl3132-underflow`, recorded at every nonzero exact result
  below 2^-126. The FPU models run per node within the array's shards.
- **The first machine.** design.md §9.4's first machine has no FPU,
  which the single-source no-FPU row allows. Whether cold boot completes
  there rests on the unknown answer of a node without an FPU (manual §22
  question 16; plan gate G2b). Its SPRINT is `version-1`, a placeholder,
  since no source says which version such a machine had, and it does not
  decide plan gate G2b, since cold boot's revision probe records either
  (plan, target machine 1 and the research track); `version-2` is also
  supported, and the `sprint` key has no value for a machine without
  SPRINT, following the single-source "SPRINT is present" row.
- **SPRINT stores.** design-array.md's low-rated §16.1 risk and its
  §16.3 question 3 rest on the inferred check-bit row, and its
  `instr-unused-bits-ignored` on the inference that SPRINT takes its
  controls from the instruction bits.
- **Owners.** `design-sprint-fpu.md`, `design-fpu.md` and
  `design-timing.md` own these questions.

## 7. Communication

The hypercube wires, the router, NEWS grids, cube swaps, scans and the
global result: [manual §7](cm2-manual.md#7-communication). The chip's
side comes from BETA. The router's detail comes almost entirely from
TMC's 1991 router microcode and diagnostics (survey §16, track A, and
§40). The heart diagnostic's recorded outputs, which it calls observed
and which a data-gathering mode, kept in the file as commented-out
code, reads back from a chip or from TMC's gate-level simulator, count as
TMC's statements, since no record says which of the two produced them;
survey §40's scripts, which reproduce them, are measurements of the
files. The Technical Summaries, COMM and RTR89 describe the design in
prose, and RTR89 describes the CM-1 router. HIL85, libcm and the
Oxford report (survey §20) give no CM-2 evidence here. ROUTE's memory
halves are in section 3, the flipper in section 5, and the I/O use of
the global pin in section 11.

### 7.1 The hypercube, cube wires and cube swaps

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The chips' router nodes form a Boolean 12-cube; two nodes are joined when their addresses differ in one bit | TS90 p. 95 | used by the 1991 router microcode, whose messages carry relative cube addresses; also: COMM p. 15, CMIS p. 42 (notes 1, 2) | Corroborated | §2.4; §16 f. 11 | §7.1 |
| One set of 12 cube wires per chip serves the router, NEWS and scans; Which-Dims-Send 18 and 19 drive all 12 at once | BETA p. 23 | used by the 1991 NEWS, scan and router microcode; also: TS90 p. 96 (NEWS and the router share the wires) (note 3) | Corroborated | §15 f. 11; §16 f. 15 | §7.1, §7.3, §7.4 |
| The microword's CUBE-CNTL field drives four signals, send and latch for the even and the odd chips | rev-4-uwdefs (CUBE CNTL) | SEQSCH sheet 18 draws the four signals (note 4) | Corroborated | §13 | §7.1; comp. §3.11 |
| The chips CUBE-CNTL calls even and odd are those with an even and an odd number of 1s in their physical address, the even-parity and odd-parity groups, not a node's even and odd chip by index | derived from BETA p. 24 (the NEWS cycle pairs even and odd) and tape 2 `news-uc.lisp` (sends from the even group to the odd, then back, each chip on the wire where its Gray-coded address along the axis and its successor's differ, so that neighbours along every axis must lie in different groups) | none; the NEWS code always runs both phases, so it shows neither which parity class is called even nor whether the physical or the relative address counts; the only words with codes 5 and 6, a diagnostic that makes a chip send to itself, fit the grouping without settling it | Inference | §30 f. 3-5, 7 | §7.1; comp. §3.11; `cube-chip-parity` |
| Which latch values a send and a latch in the same cycle see: those the cycle itself loads | derived from BETA pp. 24-25 and tape 2 `news-uc.lisp` (the NEWS loop) | none; BETA pp. 12, 24-25 give the standard NEWS sequence and an unclocked LATCHR (note 5) | Inference (cm2) | §30 f. 6 | `cube-transfer-post-load` |

Note 1. TS87 p. 25 prints a formula that also pairs nodes differing
in two bits, and TS90's printed formula is garbled; only TS90's words
state the rule (manual §7.1, *Note*). HIL85 p. 75, on the CM-1, is
where the formula comes from: history, not CM-2 evidence.

Note 2. Per processor the cube has 16 dimensions, 4 on the chip and
12 between chips, the lowest of the 12 joining a node's two chips:
CMIS p. 40 alone (manual §7.1). With the XOR rule and a node's chips
numbered as an even-odd pair [survey §19 f. 11], dimension 0 would
join them: consistency, not a second witness.

Note 3. Cube swap, by CMIS p. 42 alone (manual §7.4): processor p of
chip c goes to processor p of chip c XOR 2^p, for p from 0 to 11, and
processors 12-15 receive undefined values. BETA pp. 23-24 (send and
receive value 18: processor p on wire p) is the chip's side of it, and
loads 0 into processors 12-15, which does not conflict with
"undefined". Survey §16 f. 15 records only that the 1991 microcode
writes the cube wires directly; no record documents the cube-swap
microcode's use. That cube swaps use these wires therefore rests on
TMC's statements alone (TS90 p. 96, CMIS p. 42).

Note 4. The field's table and SEQSCH sheet 18 spell the third signal
LATCHREVN and the code mnemonics LATCHREVEN (manual §7.1, *Note*). No
drawing shows how the four signals reach each chip's SendR and LatchR
pins [BETA p. 23]. Which combination each of the field's eight codes
gives rests on rev-4-uwdefs alone, since no record reads the decode
from the drawing.

Note 5. The question is design-array.md §16.3 question 4, for
`design-router.md`. Survey §30 f. 6 records the 1991 NEWS loop's
shape, one STORE that loads Cube-Sel and sends and latches per
processor and then one send-only word, evidence for the question but
not an answer. design-router.md §6.2 answers it with the reading the
loop needs, a STORE that loads Cube-Sel sending and latching with the
value it loads, and registers it as `cube-transfer-post-load`; no
source states it.

### 7.2 The router

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Routing: XOR the source and destination addresses, cross free wires whose bit is 1, and deliver into the destination processor's memory at zero | COMM p. 15; TS90 pp. 95-96 | used by the 1991 router microcode, which carries relative addresses, checks them for zero and checks the bank bits at delivery; also: RTR89 pp. 4, 17 (note 6) | Corroborated | §2.4; §16 f. 11 | §7.2 |
| When the buffers are full a message is referred over any free wire; a petit cycle is a fixed run of ALU and ROUTE cycles, after which an undelivered message waits in its node | COMM p. 15; TS90 pp. 95-96 | none; the microcode enables desperation routing per row and issues a fixed schedule each petit cycle, which shows that they work as used, not what they do; also: RTR89 pp. 4, 17 | Single source | §2.4; §16 f. 11 | §7.2 |
| Combining by max, add, OR or overwrite, with AND and min built by inverting the data: add is serial, low bit first; max takes the stream with a 1 at the first differing bit; OR is bitwise; XOR is never combined | TS90 p. 96; tape 2 `diagnostics/router/component/f6101/function-box-tester.lisp` (TMC diagnostic expects) | used by the 1991 router microcode, which maps the Paris combiners onto router-mode codes 0-3 and bit-reverses data for max (note 7) | Corroborated | §2.4; §16 f. 10, 12 | §7.2 |
| Match boxes and injection: a match box compares two rows' address bits, and on a match the higher row folds into the lower, so overwrite keeps the lower-numbered row; injection grants rows in ascending processor order, up to the free rows; two rows delivering to one processor are ORed | tape 2 `match-box-tester.lisp`, `function-box-tester.lisp`, `grant-tester.lisp`, `ejector-tester.lisp` (TMC diagnostic expects) | none for the CM-2; also: P235 cols. 9-11, RTR89 p. 7 (the CM-1) (note 8) | Single source | §16 f. 11-12 | §7.2 |
| The match-box register's numbering: with K combining rows, the box that compares rows i < j is bit T(K − 2 − i) + (j − i − 1), where T(n) = n(n + 1)/2 | 1991 definitions (`constant.lisp`, one location table per chip kind) | none; also: tape 2 `match-box-tester.lisp`, whose own simulation names each box's rows from the same tables | Single source | §40 f. 5 | §7.2 |
| Backward routing: the match boxes fan one reply out to every requester combined on the way in | TS90 p. 96 (a `get` returns one value to many requesters) | used by the 1991 backward pass, which replays each petit cycle's saved registers in reverse, the match boxes among them, and issues a match at the first ROUTE of each petit cycle, which its change log records as a fan-out fix; its trace table's comment says the boxes act as fan-out nodes (tape 2 `paris/hardware/router/f6102/backward.lisp`, `router-uc.lisp`); also: P235 cols. 10, 20 | Corroborated | §16 f. 11; §40.1 f. 14 | §7.2 |
| Values of ROUTE's snarf (8) and check (4) codes and of STORE's message-parity codes (1-7) | 1991 definitions (`router-utils.sbin4`) | none; the router testers and schedule use the codes, which shows they work, not what each does | Single source | §16 f. 10; §40 f. 5 | §7.2 |
| Three snarf actions: latch cell address loads a row's 4-bit cell address from the last three bits that left the heart and one bit still in it; reset the zero detectors arms a row's detector when the row's eject-p is 1; latch deliver sets deliver-p to message-present out of the combiner AND the detector's output | tape 2 `snarfifier-tester.lisp` (the diagnostic's comments) | none; the 1991 schedule issues the actions in every petit cycle, which shows that they work as used, not what each does | Single source | §40 f. 5 | §7.2 |
| Latch deliver also sets empty-p, to the detector's output OR NOT message-present | tape 2 `snarfifier-tester.lisp` (the diagnostic's header comment) | against: the 1991 schedule latches deliver at cycles 44 and 46, while a message longer than 45 bits that waited in a row's buffer still has bits to enter from it, which a change of empty-p would cut off (under design-router.md §6.6's row inputs); the diagnostic reads empty-p only after a latch empty-p, whose expected values fit the same formula, so its sequences do not tell | Conflicting | §40 f. 5; §40.1 f. 17 | §7.2; Q4; `router-snarf` |
| Empty-p is 1 for an empty buffer row | tape 2 `heart-tester.lisp`, `snarfifier-tester.lisp`, `grant-tester.lisp` (the diagnostics' set-up comments: a write of 0 marks every buffer full so that a ROUTE reads them all; ones make buffers look empty) | none; the snarfifier diagnostic's error messages word the values the other way, against its own set-up comment; also: cold boot's constant, all ones written to the empty-p register of an idle router (manual §16.4) | Single source | §40 f. 5; §40.1 f. 17 | §7.2 |
| Message-parity codes 1 and 2 going forward: code 1 clears the forward generator and code 2 the forward checker; the generator keeps its sum in the field TMC names backward parity and the checker in the one named forward parity, and each unit has a second latch that LOADA loads from its field | derived from tape 2 `msg-parity-tester.lisp` (TMC diagnostic expects) and the 1991 definitions (`router-utils.sbin4`) | none; the 1991 forward schedule, code 1 at cycles 1-12 and code 2 at cycle 37, fits it under the forward path's timing, a use of the codes as scheduled, not of what each does; also: the comments in `router-uc.lisp` that the commands' names say forward and mean backward | Inference | §16 f. 10; §40 f. 7, 9 | §7.2; `router-parity` |
| Message-parity codes going backward: TMC's backward router diagnostic clears generation with code 2, selects with 4, clears the checker with 1 and checks with 6, as the forward reading predicts | tape 2 `backward-router-tester.lisp` (TMC diagnostic expects) | against: tape 2 `backward.lisp`, whose `BWD-LLSR` issues code 1 for both clears and code 2 to select; the manual leaves open which the chips follow; no 1991 routine tells them apart, since in a 1991 get no backward message-present bit is set and the backward check cannot raise | Conflicting | §40 f. 8; §40.1 f. 15 | §7.2; Q4 |
| The ejector: three latches per combining row between the combiner's output and the route bus, which only ROUTE moves, so a bit that leaves the heart in one ROUTE reaches B five llsrs later, at the LOADA that follows the fourth ROUTE after it, counting llsrs as issued | derived from tape 2 `router-uc.lisp` and `sprint-router.lisp` (the send schedules) and `ejector-tester.lisp` (TMC diagnostic expects four ROUTEs between its heart-out write and its read) | used by the 1991 send and by SPRINT's send in each of its three schedules, which receive every bit five llsrs after it leaves the heart, across RUG cycles and LOADB, LOADA and STORE runs without a ROUTE; `function-box-tester.lisp` expects the combined value in the buffer word of the next ROUTE, which puts the latches after the combiner's output to memory; none for where deliver-p acts on the latches or whether a backward ROUTE moves them; also: an inline comment in both sends puts the parity bit in the llsr of cycle 28, where this delay gives 27, on llsrs that discard B either way, and a comment in SPRINT's last phase reports a first llsr that delivers only zeros without a register computation that issues no ROUTE, which the ROUTE count does not explain; with this reading built, Paris sends deliver on the full system and cmverify's basic routing passes at VP ratios 1 and 2 (survey §50) | Inference | §48 f. 4; §49 f. 1-3, 5, 9, 10; §50 f. 1-2 | §7.2; `router-eject` |
| In the llsr after a latch deliver the processors receive the deliver-p the latch replaced | tape 2 `sprint-router.lisp` (a comment on latch deliver and a note beside it by another hand) | used by both sends, which take message-present in the llsr after their second latch deliver and discard the llsr after their first; SPRINT puts two zero bits on the two llsrs whose bits the presentations replace; every routine latches deliver twice with one value, so "old" rather than the latched value rests on the comment alone | Single source | §40.1 f. 16; §49 f. 4 | §7.2; `router-eject` |
| A forward parity check compares the checker's second latch alone, the checking ROUTE's bits reaching it only through the next LOADA | derived from tape 2 `router-uc.lisp` (the check at cycle 24, the first ROUTE at which the second latch holds the sum through the parity bit; the Boxer comment, whose false error after a load needs it) and `msg-parity-tester.lisp` (TMC diagnostic pumps the parity through the checker before it checks) | none; the diagnostics hold 0 in heart-out at each check and cannot tell it from a check that XORs the checking ROUTE's bits; that reading raises the error in every 1991 send from its second petit cycle under design-router.md's grant at cycle 63 (survey §48 f. 6), a grant no diagnostic contradicts; with this reading built, the full-system sends of survey §50 raise no parity error | Inference | §48 f. 6; §49 f. 6; §50 f. 1-2 | §7.2; `router-parity` |
| In the 1991 forward schedule, message parity covers the bank bits, the processor bits and the data, not the cube address | derived from tape 2 `router-uc.lisp` (the cycles of the parity codes) and the forward data path below | none; BETA p. 21 says the mechanism could also protect the address | Inference | §40 f. 9 | §7.2 |
| A Boxer raises the message-parity error in the cycles after the enabling STORE, not in the ROUTE | tape 2 `router-uc.lisp` (a comment) | none; the software adds a STORE after the checking cycle to cancel the check, which would be harmless on a chip without the fault | Single source | §40 f. 9 | §7.2; `router-parity-boxer` |
| The router takes its message-parity command from CUBE<2:0> of the STORE's CUBE field and ignores CUBE<3>, so codes 8 to 15 act as 0 to 7 | derived from the 1991 definitions (`router-utils.sbin4`, eight parity encodings) and tape 2 `sprint-router.lisp` and `instr-bits.lisp` (SPRINT's overwrite send routes after STOREs whose CUBE field is 8 or 9; there one word is both the STORE and a SPRINT operation, `store-to-TA` puts the parity code in CUBE<1:0> only, and CUBE<3> is SPRINT's post-add bit) | used by SPRINT's overwrite send, TMC's default overwrite send from VP ratio 4 up, whose cycle-24 check passes only if 9 acts as 1; none for 10 to 15, which no ROUTE of the 6.1.04 image follows within six words of its STORE in its routine (a host-issued ROUTE can follow any STORE), for a further router effect of CUBE<3>, or for the command coming from the CUBE field rather than the Cube-Sel latch, which differ only while Cube-Sel-Xor is nonzero; also: with this reading built, one cmverify run of basic routing ran without error at VP ratios 1 to 64 on the full system (survey §51 f. 6) | Inference | §51 f. 1-6 | §7.2; `router-parity-cube3` |
| ROUTE cycle 2d + 1 makes heart column d decide, 61 all columns at once, 62 is idle; xor names dimension k at cycles 2k and 2k + 13 | tape 2 `router-uc.lisp`, `heart-tester.lisp` (TMC code and diagnostic expects) | none; the router microcode issues this schedule in every petit cycle, which shows that it works, not what each value means, and cycle 61 has only diagnostic use; also: P235 cols. 17-18 (the shape) | Single source | §16 f. 11; §40 f. 4 | §7.2 |
| The heart's decision rule: in each column a grant enters at the top unless the wire is marked bad and passes down until a row valves; full passes down while each row above holds a message and does not valve; a row with the grant valves when its message is present with address bit 1, or when its desperation enable is set and full reaches it; the first row that is empty or valves, and every row below it, merges | derived from the 1991 definitions (`router-utils.sbin4`, the decision table, without named inputs) and tape 2 `heart-tester.lisp` (TMC diagnostic expects) | none; also: RTR89 p. 9 (the same algorithm for the CM-1, desperation always in the bottom row); the table has 38 rows, 14 and 24 in its two forms, which give 115 completions, and survey §40's script reproduces all of them and every hold, merge, desperation and bad-wire pattern on both kinds as the diagnostic runs them; two assignments of the table's columns fit, related by the rule's symmetry, and the diagnostic's named patterns pick one; for 3 of the 32 input combinations neither form gives every output | Inference | §40 f. 1; §40.1 f. 11, 12 | §7.2; `router-heart-decision` |
| The heart's forward data path: two latches per cell; column d holds while the previous ROUTE's cycle is 2d + 2 to 2d + 12, releases at 2d + 13 and shifts otherwise; a valved row's output goes to the wire, complemented on release; merging rows take the row below, the bottom row the cube-in bit; LOADA latches the exit bits into heart-out and copies RBP into the heart's input latch | derived from tape 2 `heart-tester.lisp` (TMC diagnostic expects: the forward switch tests' recorded heart-out and cube-out values, and the flush and hold-merge sequences, whose LOADAs TMC comments prime the heart) | none; the 1991 check schedule tests the message-present bit and each address bit in the cycle in which this path brings it out of the heart, a use that bears on the path's delay only (survey §40 f. 4); BETA p. 8 gives the copy into the input latch to STORE, which the switch steps also issue before each ROUTE, but the flush and the hold-merge test issue none and need the copy at the LOADA; TMC's function-box diagnostic comments that a RUG write or a LOADA loads heart-out; also: RTR89 p. 13 (the CM-1's heart: two bits per message in each column, two bit-times per column, the address rotated); survey §40's script reproduces all 1,536 values with the patterns run in order, and each of nine deliberately wrong variants fails | Inference | §40 f. 2, 4; §40.1 f. 11 | §7.2; `router-heart-path`, `router-transfers` |
| The heart's backward data path: an entry latch loaded through the rows' cell addresses; one latch per cell, crossed from the last column to the first; a valved row takes what arrived on its wire at the previous ROUTE; wire d carries the bottom row of what would enter column d + 1 next; the route bus reads the first column | derived from tape 2 `heart-tester.lisp` (TMC diagnostic expects: the backward switch tests' recorded heart-out, cube-out and delivered values) | none; the switch tests leave out the entry from the buffers, the fan-out to combined rows and the router output; TMC's backward router tester and the 1991 get schedule their buffer words so that a buffered reply re-enters on time only if the router output is the bits leaving the first column in the writing ROUTE and the entry is the word the LOADA copies from RBP, and the full system's gets at 8,192 and 65,536 processors come out intact under that reading and wire 11 carrying RBP (survey §59); the 1991 backward pass sets the cell addresses so that combining row r names processor r and replays 17 saved registers, not the cell addresses (survey §40.1 f. 14); also: survey §40's script reproduces all 1,584 values, and each of seven deliberately wrong variants fails. Weakest point: the model shifts every column in a backward ROUTE whatever the previous `cycle` field, and no source covers it; the switch tests run at `cycle` 62, and a 1991 get's replies come out alike under every reading in which held columns keep stale bits | Inference | §40 f. 3; §40.1 f. 14; §59 | §7.2; `router-heart-backward` |
| Router sizes: the Beta has 5 buffer rows, 4 injectors, 4 combining rows and 6 match boxes; the Boxer and Stud 7, 6, 6 and 15; the RUG's router fields follow them | 1991 definitions (`constant.lisp`) | none; also: BETA p. 21 and P235 cols. 8-11, which describe a 7-row design (note 9) | Single source | §16 f. 9; §19 f. 8 | §4.3, §7.2, §21 |
| Message stream: a present bit, 12 relative cube-address bits low first, 2 bank bits, 4 processor bits, data, parity | used by tape 2 `router-uc.lisp`, whose ROUTE macro packs every message so | none; also: RTR89 pp. 4, 6 (the same leading fields for the CM-1) (note 10) | Single source | §14; §16 f. 11 | §7.2 |
| During a ROUTE a chip's global pin signals that one of its buffers holds a message | BETA pp. 9, 29 | used by the 1991 router microcode to test that every buffer is empty, with two idle words for the line's pull-up | Corroborated | §16 f. 11, 13 | §7.2, §7.6 |
| Two runs of one send leave the same router state in every chip at every petit cycle | tape 2 `verifiers/router/f6103/router-utils.lisp` (the verifier expects it) | none (note 11) | Single source | §16 f. 11 | §7.2 |
| What the selection table beside the decision table describes; what xor does; where deliver-p acts on the ejector's latches and whether a backward ROUTE moves them; whether ROUTE loads the request register; the heart's backward entry from the buffers, its fan-out, the registers the chips' mapping of replies to processors uses, and its output; the order in which three or more messages combine | - | none; the selection table names no columns; the heart diagnostic's switch tests issue xor 15 throughout and exercise none of the backward cases named; no routine read changes deliver-p or a cell address while a bit it keeps is in the ejector's latches, so a gate at the second latch, the third or the bus fits all of them (survey §49); BETA p. 15 lets route operations load the request register, and the grant diagnostic expects it unchanged after its ROUTE (survey §49 f. 7) | Unknown | §14; §16 f. 12; §40; §40.1 f. 14, 16; §48 f. 4; §49 | §7.2; Q4 |

Note 6. The relative addressing and the delivery are what the use
needs. Which free wire a message crosses is the heart's decision, in
the decision-rule row; TS90 p. 95 says only that dimensions may be
taken in any order. The order LOADB, LOADA, STORE, ROUTE that receives
each bit is cited in the manual from `router-uc.lisp`; no dated record
holds it.

Note 7. The code numbers (0 max, 1 add, 2 OR, 3 overwrite) are stated
by the 1991 definitions, and the router microcode's mapping of the
Paris combiners onto them is the use behind them: a Paris max that
reached another code would give wrong answers. BETA, an earlier
revision of the same file, calls code 0 "pass A".

Note 8. P235 col. 9 says the last delivered message survives; the two
agree if the lower-numbered row always holds the later message, which
is unknown. P235 describes a design, not the 1991 chips. A Paris send
accepts any survivor, so the microcode's use of overwrite does not
show which. design.md §7 fixes a deterministic rule as cm2's own
inference. Each vector of the ejector test holds a single 1, so the
test alone does not tell OR from exclusive OR (manual §7.2, *Note*).

Note 9. The 7-row figure is the Boxer's and the Stud's; the Beta's
smaller counts have no second source. BETA's RUG comments assume the
larger counts, so the 1991 field widths differ from BETA's for the
Beta kind (survey §19 f. 8; manual §22 question 3). The router
initialization configures each kind, which shows only that the
counted rows exist.

Note 10. *Inference* [survey §16 f. 11; manual §7.2]: the eighth bit
of each half makes the half hold an even number of 1s, so the parity
bit is always 0, derived from BETA p. 21, which keeps the halves to an
even number of bits.

Note 11. `cmverify` runs router verifiers [RN611 pp. 30-31], but no
record ties them to this file, so its expectation is a TMC statement.
That an emulator must reproduce the arbitration is the manual's
inference.

### 7.3 NEWS grids

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| NEWS moves between chips use Gray-coded cube wires; in NEWS mode (Which-Dims-Send 0-11) a chip sends one processor's bit on the named wire, picked by the Cube-Sel latch, which each STORE loads with CUBE XOR Cube-Sel-Xor | TS90 pp. 96-97; BETA pp. 8, 16, 23-24 | used by the 1991 NEWS microcode, one STORE per processor that faces the neighbouring chip (note 12); also: the 1991 encodings | Corroborated | §2.4; §19 f. 8; §30 f. 3-4 | §7.3 |

Note 12. Survey §30 f. 3-4 records the use in tape 2 `news-uc.lisp`:
one STORE per processor that faces the neighbouring chip, each loading
Cube-Sel, and each chip's wires computed from its own address along
the axis, read as a Gray code and converted by the routine of
`vp-mechanism-uc.lisp`. TS90 pp. 96-97
describes the whole method: memory rearrangement within a processor,
the flipper within a chip and cube wires between chips. The flipper's
part rests on TS90 and on the comments of `news-uc.lisp`, both TMC
statements; the routine also loads flipper settings, but no record
documents that dependence, so it is noted, not counted. The 1991
two-dimensional layout is a software fact; how other geometries assign
axis bits is unknown (manual §7.3).

### 7.4 Scans and global results

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The 1991 microcode builds global add and count from per-processor adds, four flipper steps, a bit-serial pipeline over the cube wires and a read of one processor (number n - 1 for n dimensions between chips, 11 on a full machine), and scans from ALUs, the flipper and cube writes | tape 2 `global-count-enum-uc.lisp`, `cube-ops-uc.lisp` | none; STEELE86 pp. 5, 9, 21 describes the same method in 1986 (note 13) | Direct | §16 f. 15 | §7.5 |
| On a STORE a chip drives its global pin with the NOR over its processors of their carries (the condition term is the next row) | BETA pp. 8, 16-17, 28-29 | used by the 1991 microcode, whose IMP context test makes carry the context flag and stores (note 14) | Corroborated | §16 f. 13 | §4.3, §7.6 |
| The chip's global includes the condition latch: the NOR of (COND AND carry) | BETA p. 16 | for: TMC diagnostic expects (`global-tester.sbin4`); against: BETA pp. 8, 29 (the carries alone) | Conflicting | §16 f. 13 | §4.3, §7.6 |
| The chips share a pulled-up line, so the line is the OR over chips | derived from BETA p. 28 (open drain) and router-microcode comments that blame a weak matrix-board pull-up | none | Inference | §16 f. 13 | §7.6 |
| The sequencer sends the array's global or its shift-register bit 0 to the Nexus; the bit that returns enters shift-register bit 31 and the saved-global latch; the shift register has 32 bits shifting toward bit 0, its end bits branch conditions 2 and 3 | SEQSCH sheets 8, 16, 42 | TMC's statements: rev-4-uwdefs (ENC FLD B, BR CNTL), tape 2 `uc-shift-register-ucode.lisp` (the global-output selection) and tape 2 `diagnostics/microcontroller/f6100/uc-shift-register.sbin4` (TMC diagnostic expects, static analysis: the shift toward bit 0, the SR0 and SR31 conditions, and, with the shift register selected, UCSR0 bits 26 and 25 both following SR bit 0); no running test checks the entry at bit 31 (note 15) | Corroborated | §16 f. 14, 37; §33 f. 2-4 | §7.6, §8.2; comp. §2.11 |
| The bit that returns is the OR over a gang's sequencers | derived from P627 FIG. 5, cols. 7-8 and the 1991 microcode's reliance (tape 2 `common-ucode-uc.lisp`) | none; that file's 32-shift broadcast, multi-sequencer sync check and OR of I/O error bits rely on it on ganged partitions, but no record shows what a gang would do without it, so by the rule that doubt rounds down the use is not counted (note 16) | Inference | §16 f. 14; §33 | §7.6 |
| The 1991 microcode samples SAVE-GLOBAL two words after the STORE or ROUTE, stretching the word between to 11 ticks (9 in one IMP routine) | tape 2 `paris/hardware/common/f6101/execute-nano-instr.lisp`; `imps/f6102/mi-control.lisp` (the 9 ticks) | none; in the image 42 of the 55 SAVE-GLOBAL words sit two words after a STORE with an 11-tick word between and 7 two words after a ROUTE, and 6 fit neither | Direct | §16 f. 14 | §7.6 |
| How a sequencer combines its two backplane global lines, and how many ticks the line needs | SEQSCH sheets 38, 40-41 (the two lines) | none | Unknown | §16 f. 14 | §7.6, §8.5; Q9 |

Note 13. That no unit serves only scans, and that TS90 p. 87's
"special hardware" is the flipper and the RUG mode that drives all 12
wires, is the manual's *inference* (§7.5). STEELE86, a 1986 design
report, cannot attest what a 1991 program does.

Note 14. That the pin is active low and open drain, and that the
RUG's global-enable bit gates it, rests on BETA pp. 16-17, 28-29
alone: the IMP context test's result depends on neither.

Note 15. That the bit that returns never drives the array is a
reading of the drawing alone, which draws no path from it into the
array [survey §16 f. 14]. The row's part on shift-register bit 31,
that the returned bit enters there, is single source: SEQSCH sheet 16
alone, since no running test checks the entry [survey §33 f. 4]. By
the rule for merged rows that weaker part goes to this note.

Note 16. The drawing shows the path on the sequencer board; the OR over
a gang rests on the patent, a TMC statement about a switch not named the
Nexus, and on the microcode written to rely on it. The diagnostic
microcode for the shift register, read in full for survey §33, says
nothing about gangs or an OR; it gives only the global-output selection
[survey §16 f. 14]. On one sequencer the broadcast and the checks pass
whatever the Nexus does, and no record shows a failure they would meet
on a gang, so their use is not counted. That the Nexus forms the OR is
the manual's *inference*; the patent describes a host-to-array switch
that is not named the Nexus (section 2, note 3).

**Where cm2 depends on it.**

- **Cube wires.** In design-array.md §6.9 only the chips learn their
  SENDR and LATCHR from CUBE-CNTL, through `cube_group()`, which
  applies the address-parity inference, registered as
  `cube-chip-parity` in its §16.2; the cube-wire part resolves the
  pins from the chips' drives and never sees the groups. Cold boot's
  self-address cube swaps rest on that inference, since no CUBE-CNTL
  code lets both groups send, so plan gate G2b passes only with the
  strict switch off. design.md §7 labels as an inference that the four
  CUBE-CNTL signals reach the chips' SendR and LatchR pins, which no
  drawing shows (note 4), registered as `cube-cntl-pins` in
  design-router.md §16.2. design-router.md §6.2 answers the timing of a
  same-cycle send and latch (design-array.md §16.3 question 4) with
  `cube-transfer-post-load` (note 5).
- **Global lines.** The global lines of design-array.md §6.10 rest on
  the wired-OR inference, on the condition term taken from conflicting
  BETA passages (§16.2, BETA item 7), on `global-line-timing` (the 1991
  microcode's sampling distance), on `section-halves` (section 8.1) and
  on `io-pin-released` (section 11). design.md §7 tests router
  completion through the global result and labels the machine-wide OR
  of the chips' pins an inference (manual §7.6), the wired-OR row.
- **Router.** design.md §7 gives the router to `design-router.md`. It
  takes the ROUTE interface and message format as known from the 1991
  software, and the polarity of empty-p, the snarf actions and the
  match boxes' numbering from TMC's diagnostics and definitions (the
  Single source rows above). Where the snarfifier diagnostic's comment
  has latch deliver also load empty-p, design-router.md reads latch
  deliver against the comment, from the 1991 schedule (the Conflicting
  row, `router-snarf`). The heart rests on the three Inference
  rows, registered in design-router.md §16.2 as
  `router-heart-decision`, `router-heart-path` and
  `router-heart-backward`; what LOADA does to the heart's latches on
  `router-transfers`; the parity units on the forward Inference row and
  the second-latch check on its own, as `router-parity`; the parity
  command's width, CUBE<2:0>, on its own row, as `router-parity-cube3`;
  and the ejector on the ejector and latch-deliver rows, as
  `router-eject`. Where TMC's sources conflict on the backward
  parity codes, design-router.md follows the diagnostics, and it checks
  message parity in the ROUTE on every chip kind, against the Boxer
  comment (`router-parity-boxer`); no 1991 routine tells either choice
  from its alternative. Its readings of what the switch tests leave
  out, the backward entry, the fan-out through match boxes that stop
  comparing at the match (a choice for simplicity, which no 1991
  routine tells from boxes that go on comparing), the mapping of replies
  to processors and the router output, whose timing TMC's buffer
  schedules and the full system's gets support (survey §59), and of the
  combining order and where deliver-p acts on the ejector, are its own
  inferences
  (`router-heart-backward`, `router-combine`, `router-eject`); design.md §16 lists none of them
  as blocking. The overwrite survivor rests on the test vectors alone,
  and design.md §7's deterministic arbitration is cm2's own inference,
  consistent with the verifier's single-source expectation.
  `route-check-lanes` (design-array.md §16.2) rests on the eighth-bit
  inference (note 10), and the router's RUG field widths
  (design-router.md §5.4) on the per-kind sizes of one 1991 file.
- **Gangs.** The gang OR is an inference. How a sequencer combines its
  two lines, and the Nexus a gang's, belong to `design-sequencer.md` and
  `design-febi.md`.

## 8. The sequencer and the microword

The sequencer's parts, the 128-bit microword, how the sequencer forms
the nanoinstruction, how a FIFO word reaches its routine, and traps. The
manual outlines them in [manual §8](cm2-manual.md#8-the-sequencer); the
companion states them in full in
[companion §2](cm2-manual-microcode.md#2-the-sequencer-hardware) to
[§5](cm2-manual-microcode.md#5-two-control-store-layouts) and
[§7](cm2-manual-microcode.md#7-dispatch-codes). Two cautions:

- The companion's confidence table,
  [companion §8.2](cm2-manual-microcode.md#82-confidence-by-topic),
  calls "established" also what one primary source states; it does not
  mean Corroborated.
- TMC's tools run under QEMU check our reading of the fields
  ([provenance §8](microcode-provenance.md#8-what-the-rebuild-is-used-for));
  they show nothing about the hardware.

Bounds checking is in section 4.3, the global path in section 7.4,
cycle lengths in section 9, and the loading of the control store in
section 10.

### 8.1 Components

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The sequencer takes macroinstructions from its input FIFO, answers through its output FIFO, broadcasts one nanoinstruction and memory address per cycle, and computes the addresses | IMP pp. 5-6 | SEQSCH sheets 1-2, 29, 31 (the FIFOs, MADDR, the instruction PALs); also: TGF p. 4 | Corroborated | §2.5, §2.6; §14; §16 f. 33 | §8.1 |
| The 1987 drawings and the 1991 assembler describe one sequencer: where the records compare them, the pipeline register carries the assembler's fields at the assembler's bit positions, bit 89 aside | SEQSCH sheet 27 | rev-4-uwdefs field positions (note 1) | Corroborated | §13; §15 f. 3, 8, 13, 15; §16 f. 36 | §8.2, §8.3; comp. §8.1 |
| Whether the boards that ran the 1991 microcode match the 1987 drawings beyond the known changes | SEQSCH (dated 1987) | none (note 2) | Unknown | §15 f. 3; §16 f. 50; §22 f. 10 | §8.2; Q22 |
| Control store: 65,536 words of 128 bits, which the host writes through its control-store address and data registers | SEQSCH sheets 7, 23-25 | TMC's statements: rev-4-uwdefs, tape 1 `configuration/sample-configuration.lisp` (the size) and tape 1 `vmefebi-low-level.c` (the host's control-store registers); also: cold boot writes every address, and the image puts its trap vectors at 0xFFF0-0xFFF7 | Corroborated | §6; §16 f. 16, 27, 30 | §8.2; comp. §2 |
| Micro-address bits 17:16 reach only the host's address register and select no control-store word | SEQSCH sheets 7, 21, 23-25 | TMC's statements: ARC611 `sys/cm.c` (an 18-bit micro-PC) and tape 2 `uc-traps.sbin4`, which expects the host to read 0x3FFF0 + n for trap n while the word at 0xFFF0 + n runs (note 3) | Corroborated | §16 f. 5, 30 | §8.2; comp. §2.4 |
| The microsequencer is an IDT49C410A and the ALU two IDT49C402A slices (a 32-bit 2901-style ALU with 64 registers and Q); the microword's SEQ-I and ALU fields are those parts' instruction codes | SEQSCH sheets 10, 21 | rev-4-uwdefs (names the parts, the 33-word stack and 6-bit register selects); IDT410 pp. 1-6, IDT402 pp. 1, 5-8 (the parts; AM2910 and AM2901 count with them); used by every word of the image; also: IMP p. 11 (note 4) | Corroborated | §2.5; §13; §14; §15 f. 16, obs. 2; §16 f. 29 | §8.2; comp. §2.2, §2.6, §3.4, §3.7 |
| Branch conditions: 16 inputs in code order; a test passes when the selected condition, inverted if INVT-BR is set, is high; the ALU-status conditions test the previous word | SEQSCH sheets 10, 21 | rev-4-uwdefs (code order, BR-CNTL); IDT410 pp. 2, 8 (CC, CCEN); AS851 pp. 1-2; used by microcode that branches on ADDR-ZERO one word after its ALU operation | Corroborated | §14; §16 f. 29, 31 | comp. §2.2, §2.3 |
| Conditions 6 and 7 are signals the Nexus returns, not the board's own FIFO flags: the output chips' half-full and empty flags reach only the flag PAL U186, whose outputs leave for the Nexus as UC OFIR and GBUS OFOR; the Nexus's lines NEXUS OFIR and NEXUS OF EMPTY come back through inverters as NEX OFHF and NEX OF EMPTY, which U124 registers as OFIR and OF EMPTY, multiplexer inputs 6 and 7; the host reads the registered OFIR and OF EMPTY as UCSR0 bits 24 and 23 | SEQSCH sheets 2, 3, 4, 21, 38, 42 | none; also: DEF5 p. 16, which calls UCSR0 bit 24 the composite output-FIFO half-full signal and bit 23 the composite output-FIFO empty signal of all the sequencers, statements about the status bits that fit returned signals, and DEF5 p. 21, whose wish list asks for each board's FIFO ready bits in place of the composite one from the Nexus (note 5) | Single source | §15 f. 4; §24 f. 7, 19 | §8.3; comp. §2.3 |
| Condition 6 is true when the Nexus reports the output FIFO half full | SEQSCH sheets 2, 21, 38 (input 6 is OFIR H, U124's register of NEX OFHF H, the inverted NEXUS OFIR) | tape 2 `uc-fifo.sbin4` (TMC's 1991 branch test, which expects the branch named OFIR, condition 6 inverted by the assembler's naming rule, taken only below 257 words; static analysis); also: DEF5 p. 16 and the 1991 name of UCSR0 bit 24, the same net, rev-4-uwdefs's mnemonics (OF-FULL, OF-HF, OF-HALF-FULL) and the wait loops; the label OFIR is the net's name (note 5) | Corroborated | §15 f. 4, 18; §24 f. 6, 7; §31 f. 5 | §8.3, §10.2; comp. §2.3, §8.4 |
| Condition 6 turns on at 257 words in the output FIFO, and condition 7 only with no word, in TMC's diagnostic set-up | tape 2 `uc-fifo.sbin4` (TMC diagnostic expects; static analysis), read for condition 6 through the inference that the name OFIR is condition 6 inverted (note 5) | none; IDT7201 pp. 4, 8 give the chip's own half-full count, the same, but U186 and the Nexus stand between (note 5) | Single source | §31 f. 5 | §8.3; comp. §2.3 |
| Which sequencers' output FIFOs conditions 6 and 7 cover when several are ganged, and the threshold the Nexus applies then | SEQSCH sheets 2, 42 (U186 and the Nexus lines; no equations drawn) | none (note 5) | Unknown | §24 f. 7; §31 f. 5 | comp. §2.3; Q14, Q18 |
| A branch decided by a word takes effect at the next word, with no delay slot | derived from IDT410 p. 5 (examples with an external pipeline register) and SEQSCH sheet 27, which draws that structure | none | Inference | §14 | comp. §2.5 |
| A word's nanoinstruction runs on the array in the next cycle, and the word's CLK-CNTL sets that cycle's length | SEQSCH sheets 20, 27, 31 (registered instruction PALs, and CLK-CNTL registered a second time before the clock logic, so the drawn structure fixes the delay) | the comment of ARC611 cm-required `patch/paris/f6104/ucode-timing-patch.lisp`, a TMC statement made for the CM-200 | Corroborated | §16 f. 28; §18.3 | §9.1; comp. §2.5, §3.8 |
| The register file does not rotate, and in the March 1987 design Q does not either: both shift plainly | DEF5 p. 20 (plain shifts from late February 1987, where a November 1986 review had planned an end-around rotate, p. 27) | SEQSCH sheet 10, for the register file only: the SFTALU PAL sees neither register-file end bit (note 6) | Single source | §16 f. 37; §24 f. 8 | comp. §2.6; Q14 |
| The ALU's shift ends on the boards: the fill of a down shift and of an up shift, whether Q rotates, and whether Q's end bit feeds the register file's shift end | SEQSCH sheet 10 (the SFTALU PAL's feedback on Q's end pins allows either) | none; DEF5 gives no fill and no link from Q to the register file (note 6) | Unknown | §16 f. 37; §24 f. 8 | comp. §2.6; Q14 |
| MADDR loads from the ALU output, not the Y bus, so a word can load MADDR while the bypass drives the Y bus | SEQSCH sheets 10, 12, 29 | none (note 7) | Single source | §15 f. 1; §21 f. 6 | comp. §2.1, §2.8 |
| Scratch RAM with its own address counter, which steps without the ALU | IMP p. 21 (the RAM), p. 16 (the counter register); TGF p. 4 | SEQSCH sheet 13 (the counter); also: rev-4-uwdefs (note 8) | Corroborated | §2.5; §15 f. 17; §22 f. 10 | §8.2; comp. §2.9 |
| A word that writes the scratch RAM and increments the counter writes at the counter's value before the step | tape 2 `diagnostics/microcontroller/f6100/uc-scratch-memory.sbin4` (TMC diagnostic expects, static analysis: the range fill, whose data bypass the ALU) | none; also: the same file's data-equals-address fill, which agrees given the 2901's RAMA destination; a decrement or a load in a writing word is not tested (note 8) | Single source | §33 f. 5 | comp. §2.9 |
| The scratch counter is 14 bits wide on a 16K sequencer and 16 on a 64K one, reads 0 above its width and steps by one; a step below 0 or past the top latches underflow or overflow (status register 1 bits 13 and 12), even with the sequencer error masked | tape 2 `uc-scratch-memory.sbin4` (TMC diagnostic expects, static analysis) | none; also: the two sizes in the 1991 definitions (`constant.lisp`) and the latch bits in `ucc-defs`, TMC statements (note 8) | Single source | §33 f. 6, 7 | comp. §2.9 |
| The scratch counter's value after a step past either end | - | none; TMC's tests skip both boundaries | Unknown | §33 f. 6 | comp. §2.9 |
| Input FIFO: 512 words of 32 bits and a parity bit; reading the head word does not pop it, only ENC-FLD-A's pop does | SEQSCH sheet 1 | tape 1 `vmefebi-code.lisp` (512 words) and rev-4-uwdefs (32-bit words; ENC-FLD-B's forced input-FIFO parity error); used by the dispatch cycle, which reads the head in one word and pops it in a later one (note 9) | Corroborated | §14; §16 f. 23, 33; §24 f. 7 | §8.2, §12.1; comp. §2.10 |
| The input FIFO prefetches its head word into a holding register, so the host can place 513 words; UCSR0 bits 16-18 read the chips' full, half-full and empty states, the register not counted | tape 2 `diagnostics/microcontroller/f6100/uc-fifo.sbin4` (TMC diagnostic expects; static analysis) | none; SEQSCH sheet 1 and IDT7201 pp. 4, 10 give the structure the prefetch needs (note 9) | Single source | §31 f. 2 | §10.2, §12.1; comp. §2.10 |
| A push to a full output FIFO is kept and read after the 512 words before it | tape 2 `uc-fifo.sbin4` (four TMC diagnostics expect it; static analysis) | none; SEQSCH sheet 3 shows the PAL that could defer the write, U216, which takes the chips' full flags and makes their write strobe (note 9) | Single source | §31 f. 4 | comp. §2.10 |
| Time-sharing register: bits 1:0 are the state the host reads in UCSR0 bits 28:27, and bit 2 selects which request bit, 29 or 30, condition 14 tests | tape 2 `common-ucode-uc.lisp` (the comments where it is loaded); SEQSCH sheet 4 (the register and its outputs) | used by the suspend and resume handshake between the driver (ARC611 `sys/cm.c`) and the microcode | Corroborated | §16 f. 35 | §8.2, §17; comp. §2.10 |
| The time-sharing register loads from the D bus | SEQSCH sheet 4 | against: rev-4-uwdefs (the Y bus); and the six loads of the 6.1.04 image that put 0 on the Y bus while the D bus carries the input FIFO's head word, which the source writes as zero onto the Y bus, two of them under comments that call the load clearing the in-dispatch bit (note 10) | Conflicting | §16 f. 35; §24 f. 9; §27 f. 5 | §8.2; comp. §2.10, §4.4, §8.4 |
| Field maps of status register 1 (errors, each latched until the host clears it) and of registers 2-3 (sequencer ID, memory size, EEPROM interface) | tape 2 `hardware/beta/f5300/ucc-defs.sbin4` | SEQSCH sheets 4-6 draw the same bits; also: TMC diagnostic expects status-1 values after forced errors (tape 2 `uc-traps.sbin4`) (note 11) | Corroborated | §16 f. 2, 24, 50 | §8.5; comp. §2.11 |
| RDATA latches the instruction bus, on which a selected chip drives the data a READ reads | SEQSCH sheet 31 | BETA p. 8; used by the 1991 slice reads (tape 2 `cmis/uc/f6101/mi-read-write.lisp`) (note 12) | Corroborated | §19 f. 11-12 | §5.7; comp. §2.11 |
| How many cycles after a READ its word reaches RDATA, and whether RDATA keeps it over cycles that are not READs | - | none; the 1991 routines sample at two words and at three, and TMC comments point both ways | Unknown | §19 f. 12; host measurements §3 | comp. §2.11; `read-data-timing` |
| A section whose chips do not drive the instruction bus reads 0xFFFF | derived from comments in tape 2 `mi-read-write.lisp` (all ones) | none; cold boot's chip-offset probe relies only on a nonzero word | Inference | §19 f. 12 | comp. §2.11 |
| A sequencer's two CM error lines and two global lines each serve half its section, split by bit 9 of the chip index; the error lines carry a bundle's errors three cycles after it is issued | derived from SEQSCH sheets 5, 34, 38, 40-41 and BETA pp. 21, 29 | none; `ucc-defs` names the lines upper and lower; against the latency: BETA p. 28 ("during current cycle") | Inference (cm2) | §16 f. 2, 14; §19 f. 13 | §8.5; `section-halves`, `error-sense-path` |

Note 1. The records document the naming pattern of the register's inputs
and outputs and the bits they examine; no record holds a full bit-by-bit
comparison, and companion §8.1 item 4 lists the bits compared. The
linker's and loader's patching of the next address and parity at the
assembler's bits [survey §13] checks the assembler against the image,
not against the drawing. That the fields tile all 128 bits rests on
rev-4-uwdefs and the assembler (section 8.2).

Note 2. The known differences from the 1987 drawings: bit 89 (section
8.2); a "REV 5" sequencer with 64K words of scratch RAM in the 1991
constants (section 14); the time-sharing register's bus (note 10). No
later drawing or change list survives.

Note 3. The bits come from the BANKSW PAL (sheet 21), and the dispatch
register drives them as zero, its side of the bus tied to ground: both
are details of the drawing alone. BANKSW's equations are not drawn; a
trap sets bits 17:16 to ones and a literal branch loads them from the
literal, and the rule for other transfers is unknown.

Note 4. The stack and counter edges rest on the data sheet alone
(IDT410 pp. 2-3, 5; also AM2910 p. 3) [survey §14, §16 f. 29;
companion §2.2]: a push onto a full stack overwrites the top, a pop
from an empty one gives undefined data, and a loop loaded with N runs
N + 1 times. SEQSCH sheet 21 holds RLD inactive.

Note 5. The drawing shows where conditions 6 and 7 come from, not what
the Nexus puts on its lines: U186's equations and the Nexus are not
drawn [survey §24 f. 7]; condition 7's path is in the full record that
survey §24 f. 19 summarizes. The drawing gives condition 6 the half-full
sense: the line at input 6 is registered from NEX OFHF (SEQSCH sheets 2,
21, 38). TMC's 1991 branch test agrees and puts the threshold at 257
words, provided the name OFIR is condition 6 inverted. The assembler's
naming rule makes it so, and three other names in the 6.1.04 image show
that rule [survey §31 f. 5]. A design review of November 1986 agreed to
use the output FIFO's half-full flag where OFIR, the not-full flag, had
been (DEF5 p. 27). The label is the net's name; *inference:* the
decision kept it. DEF5 and rev-4-uwdefs count once
([Counting once](#counting-once)). The December 1986 review adds that
each FIFO's flags ("4 each") are combined because the parts are
asynchronous, which supports the inference that U186 derives the board's
signals from the chips' flags, and that some signal names to and from
the Nexus were changed to make their meaning clearer (DEF5 p. 30, items
1 and 2), which fits the mixed names but names none of them. U186's
output is also the bit the host reads as output half full, UCSR0 bit 20
(SEQSCH sheets 2, 4; manual §10.2). The data sheet gives the chip's
flag, active above 256 words, the same count as the test.
Survey §15 f. 4 notes that the one-word wait loops give the same sense,
but no record checks that each of the 122 words that test the condition
would hang under the ready reading, so by the rule that doubt rounds
down the loops are not counted as use.

Note 6. The register-file part of the first row is Corroborated: the
drawn PAL sees neither register-file end bit, so it can neither rotate
the register file nor keep the sign [survey §16 f. 37; companion
§2.6], and DEF5 p. 20 states plain shifts. That Q does not rotate
rests on DEF5 alone, for the March 1987 design; on the drawing the
PAL's feedback from Q's end pins allows a rotate, and whether later
boards kept plain shifts is not stated [survey §24 f. 8]. *Inference*
(manual §22 question 14): a down shift fills with 0, since microcode
halves values with down shifts [survey §16 f. 37].

Note 7. 2,623 of the 19,489 words that load MADDR put the bypass on
the Y bus [survey §15 f. 1], which shows the case occurs, not that
those words need the ALU's result.

Note 8. The drawing shows the RAM and its counter, not the size. The
size, 16K words, rests on TMC's statements alone: IMP p. 21 and the
1991 definitions (`constant.lisp`, 16,384). Cold boot's autosize
accepts 16K or 64K words [survey §22 f. 10], so it is not use. TMC's
scratch-memory diagnostic expects a 14-bit counter on a 16K board and a
16-bit one on a 64K board, and its expected values are TMC statements
too [survey §33 f. 5-7]. RN612 p. 5 gives 16K words to a rev 4
sequencer and 64K to a rev 5, another TMC statement [survey §37 f. 9].

Note 9. The loader's free-slot counts (510 and 250) come from the Paris
library's `_CMI_wait_for_room_in_ififo`, which `coldboot-paris` links
from ARC611 `lib.sun4/libparis2-6104.a` (manual §12.1); no dated record
holds them. The D bus reads the head word from registers clocked by
the chips' read strobe, which comes from a PAL, U140, whose inputs
include the Nexus's NEX IF EMPTY and which also drives condition 5,
IFOR (SEQSCH sheets 1, 38; companion §2.10); so condition 5 may
depend on the Nexus, and the PAL's logic is unknown. A 7201A drives its
outputs only while that strobe is active and advances its read pointer
on every read (IDT7201 pp. 4, 10), so the repeatable read needs those
registers [survey §24 f. 7; companion §2.10]. They form a prefetched
holding register. TMC's 1991 FIFO test finds the chips empty after one
word written to a sequencer that pops nothing, and full only after 513
[survey §31 f. 2]. *Inference* (companion §2.10): the register is
refilled when it is empty and after each pop; its timing is manual §22
question 14. A word written to a full input FIFO is lost (section 10,
note 4). A low-half or high-half write to the output FIFO pushes once
the other half is written [rev-4-uwdefs]. On the board the output FIFO's
write strobe comes from a registered PAL, U216, whose equations are not
drawn [survey §24 f. 12]. TMC's 1991 diagnostics expect a word pushed
while the output FIFO is full to be kept [survey §31 f. 4].

Note 10. Of the image's 23 loads, 17 put a constant on both buses and
fit either description. In the other six, in the word each dispatch
cycle's wait falls through to and in the timer loop, the ALU puts 0 on
the Y bus while the D bus carries the input FIFO's head word; loaded
from the D bus, the register would take the low bits of the
macroinstruction's argument instead of 0 [survey §27 f. 5].
*Inference* (companion §2.10): the boards that ran the 1991 microcode
load from the Y bus. The
drawing is the only witness for the D bus, and what the Nexus does with
the time-sharing lines is unknown (SEQSCH sheet 42). The March 1987
definition has no time-sharing register: its Y-bus destination 9 is a
two-bit configuration register, and UCSR0 bits 30:27 hold Nexus
dimension enables and the sequencer's ID (DEF5 pp. 6, 16) [survey §24
f. 9], so it cannot settle the bus. *Inference* (companion §2.10): the
register was added between March 1987 and the drawing.

Note 11. In two places `ucc-defs` gives combined fields that
contradict its own single-bit fields; the single-bit positions agree
with the drawing [survey §16 f. 50].

Note 12. No record checks the sheet 31 latch; the companion cites the
drawing directly.

### 8.2 The microword's fields

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A microword is 128 bits, which the tools handle as four 32-bit words; where the records compare them with the drawing, its fields sit at the assembler's positions and widths | rev-4-uwdefs; tape 2 `minimum-assembler.lisp` | SEQSCH sheet 27 (note 1); also: the image decodes under this layout and fails under seven bit-permuted ones (our check) | Corroborated | §6; §13; §15 f. 3 | §8.3; comp. §3.1-§3.3, §8.1 |
| The field codes the image uses (bus selects, LD-MADDR, ENC-FLD-A's pops and odd and page controls, WE-CNTL) do what rev-4-uwdefs says | rev-4-uwdefs | none; the image's dispatch cycle and routines use only defined codes, which shows that the codes work as used, not what each does (note 13) | Single source | §13; §19 f. 4; §21 | comp. §3.3-§3.11 |
| cm2's field table encodes every field and bit as TMC's assembler does | TMC's assembler in the `lisp-paris` band, run under QEMU: the round trip | none (note 14) | Direct, run | §17.5; §18.4 | comp. §8.1 |
| ALU destination code 1 (DFA) puts the A port, not F, on the ALU output | IDT402 p. 8 | used by the two words that issue it, which need A on the output (tape 2 `bit-reversal-ucode.lisp`, `cmis/uc/f6101/mi-fft.lisp`); against: rev-4-uwdefs, which describes it like code 0, as the earlier DEF5 pp. 4-5 does (one witness); the data sheet and the use, witnesses of other kinds, settle it | Conflicting, resolved | §15 f. 2; §16 f. 46; §24 f. 10 | comp. §2.6, §3.4, §8.4 |
| LIT-VERT divides the literal into seven formats; the next address and the dynamic FP part share bits; format 4 latches the FP static part | rev-4-uwdefs | none; also: TGF p. 4 (the static part latched on the boards, one part per cycle, the dynamic fields overlapping the next address) (note 15) | Single source | §2.5; §13; §24 f. 10 | §8.3; comp. §3.6 |
| Outside format 3 the branch-address bus takes LIT<17:0> (`next-address-every-format`) | used by the 101 reachable branch words outside format 3, in the bit-reversal, permutation-table, shuffle and transpose routines, whose targets lie in the literal (note 16) | none; SEQSCH sheet 22 fits it, its trap-mux PALs taking LIT<17:4> without LIT-VERT, but their equations are not drawn | Single source | §13; §14; §18.4; §21 f. 4, 11 | §8.3; comp. §3.6, §4.2; Q23 |
| Outside format 3 the counter loads from the branch-address bus (`count-every-format`) | derived from the row above and IDT410 pp. 5-8 (the counter loads from the same D inputs as a branch address) | none; 29 counter loads in formats 0 and 1 need it, but no record states what another reading would break (note 16) | Inference | §21 f. 3, 11 | §8.3; comp. §3.6, §4.2; Q23 |
| In format 0 INSTR<11:4> takes bits 56-63 (`alu-byte-every-format`) | used by the 28 format-0 LOADIs that carry nonzero bits 56-63, among them those of `PHYSICAL-FLIP-SLICEWISE-16`, whose immediates 0x00FF, 0xFF00 and 0xFFFF would become 0x000F, 0xF000 and 0xF00F with bits 11:4 forced to zero (note 16) | none; rev-4-uwdefs's equation for INSTR<11:4> has no LIT-VERT term, but its documentation names the ALU byte under formats 1-6 only | Single source | §21 f. 2, 11 | §8.3; comp. §3.6, §4.2; Q23 |
| Cube and I/O controls are NOP in the formats the documentation names as not carrying them | rev-4-uwdefs | none (note 17) | Single source | §21 f. 1, 11 | comp. §2.12, §3.6 |
| Fields the tools derive: BOUND-CHK forced to no check when LD-MADDR is 0; CLK-CNTL, WCS-SP-1 and REF-CNTL set by the assembler's cycle-length rule and the linker's post-link passes | ARC611 `uc-assembler/beta/f6101/cm-asm.sbin4`, `compute-length-of-cycle` (static analysis); tape 2 `link-paris.lisp` (the passes) | the round trip shows the assembler forcing BOUND-CHK and REF-CNTL; the image's counts fit the rules | Direct, run | §13; §16 f. 41-42; §18.4 | §9.1; comp. §3.8, §3.10 |
| Each microword has odd parity, which the board checks and reports to the trap logic | rev-4-uwdefs | SEQSCH sheets 22, 28 (the parity tree and the trap logic's bad-parity input); used by the image, every word of whose pool is odd (note 18) | Corroborated | §6; §13; §15 f. 9 | comp. §3.12 |
| Bits 110 and 124: whether boards later than 1987 use either; on the 1987 board both reach only the parity tree, and nothing found in the 1991 microcode or runtime reads bit 124 | SEQSCH sheets 27, 28, 35, 36 (the 1987 board only) | none (note 19) | Unknown | §15 f. 8; §16 f. 36, 42-44; §30 f. 8-10 | §8.3; comp. §3.12; Q1 |
| Bit 89, STATIC-FPARG-INSTR, is a sequencer change made after the 1987 drawings, which the microcode tests for at run time | rev-4-uwdefs (the 1991 name) | none; SEQSCH sheet 27 shows the bit as a spare in 1987, which fits a later change but does not show one; also: the test routine and its host caller (tape 2 `hodgepodge-uc.lisp`, `hodgepodge.lisp`), which cold boot runs after loading (note 20) | Single source | §15 f. 3; §16 f. 45, 50; §24 f. 1 | §8.3, §21; comp. §3.12, §8.4 |
| STATIC-FPARG-INSTR has no effect on a CM-2 sequencer; only CM-200 sequencers have the change | derived from ARC611 `coldboot-paris` (its warning calls a machine that passes the test a CM-200 sequencer) | none; the host caller ties the change to CM3 machines, and CMIS uses the bit only in its `:SEQ-CM3` configuration | Inference | §16 f. 45 | comp. §3.12; `static-fparg-absent` |

Note 13. The drawings check some codes, and those rows say so: the
bounds codes (section 4.3), the instruction formation (section 8.3)
and DFA (below). Codes that no normal path uses, such as the
forced-parity-error codes, the performance-monitor modes and the
reserved destinations, rest on rev-4-uwdefs alone. The image issues
CM-RW in 12 words, which no record identifies.

Note 14. Survey §17.5 compares `lfasl.rb`'s reading of the field
definitions with Lucid's load of the same file; the table was
transcribed from that reading, so the comparison validates the reader,
not the table, and is partly circular [provenance §8.1]. Only the
round trip tests the fact, and it shows nothing about what the
hardware does with any bit.

Note 15. The image's floating-point words follow the formats, but no
record documents their dependence on format 4 or on the overlap, so
they are not counted as use. STALL in every format but 5 and LD STAT
in format 4 rest on TMC's statements alone: rev-4-uwdefs and the
earlier DEF5 pp. 3, 12, one witness, which defines formats 0-5 and
reserves 6 and 7 [survey §24 f. 10]. FPARG-INSTR's XOR rests on
rev-4-uwdefs alone.

Note 16. In the formats the documentation names, these are its
statements [survey §21 f. 1]. Outside them the companion (§3.6) and
manual §22 Q23 label them inferences, and design-microword.md §16.2
registers them; the map counts two of them as Single source by use.
Survey §13 criterion 3 records that the microcode relies on the branch
reading: every target of the 101 words lies inside the branching word's
routine, in the literal's low 16 bits. Survey §21 f. 2 records what the
ALU byte changes, the LOADIs' immediates. The counter loads of §21 f. 3
set loop counts or addresses that their routines jump through, but no
record states what another reading would break, so they are not counted;
the counter reading follows from the branch reading and the sequencer
chip's data sheet. The linker's fix-ups show what TMC's tools assume,
not what the board does [provenance §8.3]; TGF p. 4 says a word cannot
branch while issuing a dynamic FP part, which fits. The assembler
accepts the ALU field only in formats 1-6 (1-5 by the field's own
documentation) [survey §21 f. 11], which is a rule of the tools, not a
statement about the board.

Note 17. Ungated controls would send, latch and drive the I/O boards
in most FP loops [survey §21 f. 1], but no record shows that this
would change a result or stop the product, so it is not counted as
use. The FP-NULL format, which no word uses, is covered
only by the companion's *inference* (§2.12, §3.6);
design-microword.md §5.2 reserves its bits.

Note 18. *Inference* (companion §6): the loader fills unused
addresses with zero words, so a branch to one raises a microword
parity error.

Note 19. That TMC's tools set bit 110 to mark a computed cycle length
and bit 124 on an ALU-SIMP constant from 64000 to 65534 is Direct
[survey §16 f. 42-44]. No reader of bit 124 was found in the 1987
drawing, in the microcode, whose views of microword fields on the D-bus
cannot carry it since on SEQSCH it reaches only the pipeline register
and the parity tree [survey §16 f. 36], or in the code of the C and
Lisp runtimes that handles microwords, which moves and compares whole
words [survey §30 f. 8-10]. That bounds what the 1991 software does,
not what a later board does. The other spares are set by source on
the dispatch-cycle words and on one light-blinking word; that they are
triggers for test equipment is an inference (manual §8.3). It fits the
"mark" bit that the March 1987 hardware wish list asks for as a
trigger (DEF5 p. 21) [survey §24 f. 14], and TMC's control-store
utilities and diagnostic microcode call other spare bits triggers, the
diagnostic's being scope loops for the clock system [survey §30
f. 11]: corroboration by analogy, since neither names the
dispatch-cycle spares.

Note 20. Bit 89 is a spare in the February 1989 field list too
(`hardware/beta/f5300/ucc-defs`); that the change was made after that
date is an *inference*, since the list may lag [survey §16 f. 50].
Cold boot's use of the test shows only that CM-2 sequencers answer it
nonzero; what the answer means rests on TMC's comment (section 13.2),
so the use counts for neither row. In the March 1987 definition bit 89
is a one-bit stretch of the CM clock, UW XTND CLOCK (DEF5 p. 8), the
field that rev-4-uwdefs says CLK-CNTL replaced [survey §24 f. 1];
that fits a bit freed and later reused, but dates neither step.

### 8.3 Forming the nanoinstruction

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The OP field carries the CM opcode in BETA's numbering; INSTR<15:0> is formed from FLAG, the ALU byte and PMODE; parity generators on the board form INSTR<16> | rev-4-uwdefs | SEQSCH sheet 31 (the instruction PALs and the parity generators); used by every LOADA, LOADB and STORE of the image; also: BETA p. 7 (note 21) | Corroborated | §15 f. 13; §16 f. 49 | §8.4; comp. §3.11 |
| ARG-INSTR combines FLAG, the ALU byte and PMODE with the Y bus by XOR | rev-4-uwdefs (the field's equations) | against: the field's one-line summary, which says "Or"; no record checks a word that would tell the two apart; also: DEF5 pp. 2, 7, 23, the earlier text, which has the XOR equations with the symbol defined, no "Or" summary, and a wish for a multiplexer passing PMODE or its XOR with an argument: it explains the summary as a later addition but, as TMC's text too, does not settle it | Conflicting | §15 f. 5; §24 f. 3 | §8.4; comp. §3.11, §8.4 |
| In ROUTE, INSTR<15> comes from the odd flip-flop, reading the documentation's "OP6" as CM opcode 6 | derived from rev-4-uwdefs (the "OP6" condition) | none; BETA p. 7 (ROUTE's bit 15 is ODD), DEF5 p. 11 (the same opcode table) and SEQSCH sheet 31 (the PAL forming INSTR<15:12> takes the odd flip-flop and the opcode and has a ROUTEOP output) support it; DEF5 p. 7's equation also requires ARG-INSTR, which the 1991 ROUTE words almost never set, so the equation changed after March 1987, an inference | Inference | §15 f. 13; §21 f. 9; §24 f. 4 | §8.4; comp. §3.11; Q23; `instr-route-odd` |
| A word's MADDR load applies to that word's own nanoinstruction | derived from SEQSCH sheets 29, 31 (both outputs registered at about the end of the word's cycle; the clock program that sets the edges is not drawn) | none; `EXECUTE-READ` and `EXECUTE-LOADI` load MADDR from a FIFO address in the word that issues their single access, but neither decides between same-word and next-word timing (note 22); also: 11,471 words of the image load MADDR while issuing their memory or RUG operation, a count that fits either timing | Inference | §15 obs. 4-5; §16 f. 38; §21 f. 6, 11 | comp. §2.5, §8.2; Q23; `maddr-same-word` |
| A word's own chip-select load applies to its own access | derived from tape 2 `common-ucode-uc.lisp` (EXECUTE-READ-32 loads the next chip's number in the word of its second READ) and SEQSCH sheets 29, 31 (registered outputs) | none; 25 READ and 19 STORE words load chip select in their own word, but no record shows which run in normal operation, and whether `EXECUTE-READ-32`'s result would change under a load applying from the next word depends on the RDATA latency, which is unknown, as for the MADDR row (note 22) | Inference | §21 f. 6, 11 | comp. §2.5; Q23; `chip-select-same-word` |
| A word's own page mode applies to its own access, while its own change to the odd flip-flop applies from the next word | derived from SEQSCH sheets 29, 31 (registered outputs) | none; the manual leaves both unknown, and no word of the image depends on either | Inference (cm2) | §21 f. 5, 11 | comp. §2.5; Q23; `page-mode-same-word`, `odd-before-change` |
| Whether the CM and SPRINT opcodes reach the boards unchanged when a bounds comparison fails | SEQSCH sheet 32 (the opcode PAL takes the bound errors without BOUND-CHK) | none: the PAL's equations are not drawn | Unknown | §16 f. 34 | comp. §2.8; Q14; `opcode-ignores-bound-error` |

Note 21. No record holds the parity generators of sheet 31; companion
§3.11 states them from the drawing. The chip's side, the even polarity
and which cycles are checked, is in section 3. That ENC-FLD-A code 14
forces INSTR<16> wrong rests on rev-4-uwdefs alone (note 13).

Note 22. No document states this timing, so the manual and
design-microword.md label it an inference, drawn from the registered
outputs [survey §16 f. 38]. Companion §2.5 says the microcode relies on
the pairing and cites the two front-end routines, which load MADDR from
a FIFO address in the word that issues the access [survey §15 obs. 5];
neither decides the timing, so by the rule that doubt rounds down they
are not counted as use. `EXECUTE-READ` issues a second READ of the same
chip two words later, which a load applying from the next word would
reach, so whether its result would change depends on the RDATA latency,
which is unknown [survey §19 f. 12]. `EXECUTE-LOADI` (tape 2
`execute-nano-instr.lisp` lines 205-227) issues only the LOADI, whose
memory read reaches nothing but the C latch, so a change would show only
through a later STORE's write-back of C, which rests on the conflicting
LOADI row (section 3). The single write, `EXECUTE-WRITE` (tape 2
`common-ucode-uc.lisp`), is the same: its STORE, the word after its
LOADI, gets the new address under either timing. Survey §21 f. 6's
counts fit either timing too.

### 8.4 Dispatch

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A computed branch goes through the dispatch register, which loads from the Y bus and drives the branch-address bus when BR-BUS-SRC-SEL is set | rev-4-uwdefs | SEQSCH sheet 21 (the register loads the Y bus and drives the bus); used by every dispatch (note 3) | Corroborated | §14; §16 f. 30 | comp. §4.3 |
| The fixed low addresses set the sequencer up and jump through address 13 to one of six dispatch-cycle variants at 14-19; each loads the dispatch register from input-FIFO bits 31:20 while it waits, calls through it and pops the FIFO | the decoded image and its source, tape 2 `common-ucode-uc.lisp` | none; also: IMP p. 7 (a front-end dispatch table) (note 23) | Direct | §13; §15 f. 6, obs. 13; §16 f. 47 | §8.5, §12.1; comp. §4.4, §4.6 |
| A dispatch code is the control-store address of a table entry that jumps to the routine in the loaded layout; the table fills addresses 50-1,299, the codes in use run from 51 to 1,155, and unclaimed codes and empty slots force a trap | the decoded image (each coded entry jumps to the symbol file's first address) | none; also: the linker's templates and the host error handler (note 24) | Direct | §13; §15 obs. 15; §16 f. 6, 39, 41 | §8.5; comp. §4.5, §7 |
| The sequencer's counter can be loaded from the dispatch register: LDCT and PUSH load it from the branch-address bus, which the register drives when a word selects it | IDT410 pp. 5-8 (the counter loads from D); SEQSCH sheet 21 (the register drives the bus) | the 1991 microcode depends on it: 90 counter loads in the tape 2 sources and 2,369 words of the 6.1.04 image's primary layout (2,812 of the alternate) | Corroborated | §71 f. 1, 2, 4 | comp. §4.2 |
| In the 6.1.04 image only the six dispatch cycles load the dispatch register from input-FIFO bits 31:20, and their six calls through it, the words WCS-SP-4 marks, are the only front-end dispatch; the register's other transfers start IMP steps, call computed addresses or index jump tables, and none lies in the trap vectors, the fixed low addresses or the table | the decoded image, every mapped word of both layouts | tape 2 `common-ucode-uc.lisp`, `imps/f6102/executor.lisp`, `ucmacros.lisp`, `mi-control.lisp` (the same uses in the source) | Direct | §13; §71 f. 1, 2, 5 | §13.2; comp. §4.3 |

Note 23. `coldboot-paris` rewrites address 13 to choose among the
variants at 14-18, five of the six (section 10).

Note 24. The linker's templates (tape 2 `cm-link.lisp`) build the
table, and the host error handler reports a trap inside it as an
undefined function (tape 2 `ucc-error.lisp`, `software-error.lisp`).
*Inference* (companion §7): nothing on the dispatch path checks the
code.

### 8.5 Traps

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Trap vectors at 0xFFF0-0xFFF7: 0 the Nexus error line, 3 the forced trap, 4-7 the host's requests through UCSR0 bits 12:10; 1 and 2 reserved | tape 2 `diagnostics/microcontroller/f6100/uc-traps.sbin4` (TMC diagnostic expects, static analysis) | none; SEQSCH sheets 4 and 22 imply the assignment only by inference [survey §16 f. 32]; also: DEF5 p. 18 (the same numbering, at hex 100-107, in the March 1987 design), the product microcode's handlers and comments; the loader requests traps 4-7 on its error-report path (note 25) | Single source | §13; §14; §16 f. 1, 3, 32; §24 f. 11 | §8.5, §10.3; comp. §4.7 |
| Host traps are taken whatever the error mask and trap enable say; parity traps only with the mask clear and traps enabled | tape 2 `uc-traps.sbin4` (TMC diagnostic expects) | none; SEQSCH sheet 22 shows the mask and the enable entering the trap PAL, not its equations | Single source | §16 f. 3 | comp. §4.7 |
| The forced trap is not gated by the error mask or the trap enable | tape 2 `uc-traps.sbin4`, whose code expects the trap in all three configurations | also: a companion test restarts from 0 after forced traps under the mask; against: the test's documentation string, which says the mask or the disable stops it | Conflicting | §16 f. 4 | §8.5; comp. §4.7, §8.4 |
| A trap enters through the sequencer's ordinary branch input, one registered PAL holding the vector, the bus select and the request clear and another substituting the instruction; it sets micro-address bits 17:4 to ones, so the host reads 0x3FFF0 + n while the control store fetches 0xFFF0 + n | SEQSCH sheets 21, 22; tape 2 `uc-traps.sbin4` (the addresses) | none (note 26) | Single source | §14; §16 f. 5, 30, 32; §24 f. 11 | §8.5; comp. §2.2, §2.4, §4.7 |
| The untested errors also trap through vector 0 and set status bits 0 and 31, by a round trip through the Nexus; an error or forced trap, vector 0 or 3, disables traps until a handler enables them | derived from SEQSCH sheet 22 (latched errors reach the trap PAL only as NEXUS ERROR) | none; diagnostics show the status bits for the forced trap and two parity errors only; vector words 4 and 5 enable traps, 0-3 do not; the March 1987 design states the disable for vectors 0 and 3 (DEF5 p. 18), a design whose vectors sit at other addresses (note 27) | Inference | §15 obs. 17; §16 f. 2, 8, 32; §24 f. 11 | §8.5; comp. §4.7 |
| The priority among simultaneous trap sources; whether a host trap disables traps; whether vectors 1 and 2 ever occur; whether the CM and I/O error masks gate traps | SEQSCH sheet 22 (one PAL sees every source) | none: no PAL equations survive; the March 1987 design lists the composite error first and has host traps leave the trap enable alone (DEF5 p. 18), an earlier design (note 27) | Unknown | §14; §16 f. 8, 32; §24 f. 11 | comp. §4.7, §8.5; Q13 |

Note 25. That vectors 1 and 2 are reserved rests on TMC's naming
alone. A host trap that went elsewhere would break the loader's error
reports, a path that normal operation does not take, so the requests
are not counted as use.

Note 26. The drawing gives the mechanism and the diagnostic the
addresses; each is one witness of its own part. *Inference*
(companion §4.7): a trap is decided in one cycle, takes effect in the
next, and substitutes a jump. *Inference* (companion §4.7): a host
request is consumed when its trap is taken; the December 1986 design
review says that in its design the signal that puts the vector on the
branch bus also clears the trap bits the host sets (DEF5 p. 30)
[survey §24 f. 11], a TMC statement about an earlier design.

Note 27. DEF5 p. 18 describes the March 1987 trap scheme: eight vectors
at hex 100-107 in priority order, the composite error first; vectors 0
and 3 clear RUN and the trap enable and save the error state, and host
traps change neither [survey §24 f. 11]. It is TMC's statement about an
earlier design, whose vector addresses differ from the drawn board's, so
it is not counted for the later boards
([Counting once](#counting-once)); the companion keeps the disable for
vectors 0 and 3 an *inference* and the host-trap case *unknown* (§4.7).
The host-trap rule fits the vector words: a host that finds a sequencer
stopped by an error trap sends it on with a host trap, whose handler
must enable traps again. DEF5's priority would send a forced trap that
also raised the composite error to vector 0, where the 1991 diagnostic
expects vector 3 [survey §16 f. 1]: *inference* (companion §4.7), either
the priority changed or the composite error returns through the Nexus
too late.

**Where cm2 depends on it.**

- **The sequencer model.** design.md §8.1 builds it from the parts of
  section 8.1. Its full-stack and similar edge cases follow the data
  sheet alone (note 4), and every behaviour taken from the 1987 drawings
  rests on the Unknown about later boards. The inferences without a
  registry entry (no delay slot, the down-shift fill) and the Unknowns of
  manual §22 question 14 fall to `design-sequencer.md`.
- **The decoder.** It is generated from the field table (design.md §8.2;
  design-microword.md §5.2, §6.1-§6.2) and rests on the corroborated
  layout, the single-source codes and LIT-VERT formats, and the round
  trip for the table itself. Its presence rules rest on
  `next-address-every-format`, `count-every-format` and
  `alu-byte-every-format`.
- **Formation.** It records `instr-route-odd`, `static-fparg-absent` and
  `opcode-ignores-bound-error` itself, and passes the inferred readings
  `maddr-same-word`, `chip-select-same-word`, `odd-before-change` and
  `page-mode-same-word` as provenance bits for the array and the cost
  model to record (design-microword.md §6.5, §7.3; design-array.md §5.1,
  §5.2, §5.5, §6.8).
- **The array's senses.** design-array.md §16.2 registers
  `read-data-timing`, `undriven-bus-ones`, `section-halves` and
  `error-sense-path`, applied in its §6.10; its §16.1 rates the
  read-data and error-latency risks medium.
- **Traps.** design.md §8.4 models traps through the vectors, and
  design-microword.md §6.3 makes a parity error a trap when traps are
  enabled and the mask is clear, which rests on the single-source gating
  row. The trap timing, the vector-0 path, the forced trap's gating, the
  host-trap disable and the priority are left to `design-sequencer.md`,
  as is the start at address 0 (section 10).
- **Control-store identity.** design-microword.md §16.3 question 1
  asks how a known image is identified after the loader's rewrite of
  address 13 (section 10).

## 9. Timing and clocks

The clocks, the cycle lengths and the performance monitor (the published
costs of manual §9.3 each have one source):
[manual §9](cm2-manual.md#9-timing), with the microword fields in
[companion §3.8](cm2-manual-microcode.md#38-cycle-length-refresh-synchronization-and-the-performance-monitor).
The board's clock and performance-monitor state machines are programmed
parts whose programs are not drawn [SEQSCH sheets 15, 20], so every tick
count rests on TMC's documentation, comments and assembler, one witness.
That a word's CLK-CNTL sets the length of the next cycle is in section
8.1, the assembler's cycle-length rule in section 8.2, and the cost of a
page fault in section 4.3.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The Nexus sends each sequencer a high-speed and a low-speed clock | SEQSCH sheets 20, 42 | TMC's statements: the Nexus clock patch sets the clock in the Nexus (ARC611 cm-required `nexus-clock-patch.lisp`), and TMC's timer counts the low-speed clock (tape 2 `paris/hardware/random/f6102/new-timer.lisp`) | Corroborated | §16 f. 18, 20, 26 | §3.3, §9.1 |
| The Nexus sends each sequencer its refresh requests | SEQSCH sheets 20, 42 (the NEXUS REFRESH line) | none; also: IMP p. 19, which implies it, since the Nexus revision sets the refresh overhead | Single source | §2.5; §16 f. 20 | §3.3, §9.1 |
| The low-speed clock is the CM clock, 7 MHz on a CM-2 and 8 or 10 MHz on a CM-200 | RN611 p. 12 (the rates); tape 2 `new-timer.lisp`, which reports low-speed ticks per second as the CM clock speed | none; also: Nexus clock code 0 selects 7 MHz on a CM-2 (`nexus-clock-patch.lisp`); TGF p. 11 records timings made at a stated 7 MHz, not a measurement of the rate (note 1) | Single source | §2.5; §16 f. 18, 26; §54 f. 1 | §9.1, §18, §21 |
| One CM clock period is 4 high-speed ticks, the length of a normal microcycle | tape 2 microcode comments (`bitblt.lisp`, `hodgepodge-uc.lisp`, `mi-news.lisp`, `mi-read-write.lisp`) | none; the board has no divider between the two clocks (SEQSCH sheet 20) (note 2) | Single source | §16 f. 26; §27 f. 7 | §9.1 |
| The tick count of each CLK-CNTL code: 4 by default, otherwise 5 to 12 or 14 | rev-4-uwdefs (the field's table) | for: TMC's 1991 clock test (tape 2 `uc-performance-monitor.sbin4`, TMC diagnostic expects, static analysis), whose expected counts fit nine of the ten codes lasting the table's ticks at one real-time count per 4 ticks (that split is an inference, strong), a TMC statement that shares the table's code names, not a measurement; against: the same field's documentation string, which promises nine lengths for ten codes, and IMP p. 19, which gives 4 to 13 ticks (note 3) | Conflicting | §13; §16 f. 26; §24 f. 5; §33 f. 10 | §9.1, §9.2; comp. §3.8; Q24 |
| A memory write lasts 7 ticks, the assembler's STORE length | ARC611 `compute-length-of-cycle` (static analysis) | against: IMP p. 19 and a graphics microcode comment (8 ticks); the image mostly follows the assembler; the drawing is neutral between 7 and 8 (next row), so the question is how many ticks the board gives the STORE's code, the tick-count row's question | Conflicting | §2.5; §15 obs. 1; §16 f. 42; §27 f. 7 | §9.1, §9.2; Q24 |
| A write has no cycle length of its own: it lasts what its word's CLK-CNTL code selects, with whatever a new page or a refresh adds | derived from SEQSCH sheet 20, where no line of the nanoinstruction, no write enable and no other array control reaches the clock state machine | none; it holds if the state machine's three inputs drawn without a net are unused, and if the 1991 boards match the 1987 drawing here (Q22) | Inference | §27 f. 7 | §9.2; Q24 |
| Refresh is requested by the Nexus and allowed only after a word with REF-CNTL 0 | rev-4-uwdefs (REF-CNTL) | none for the gating: SEQSCH sheet 20 draws the Nexus's refresh line into the clock logic, whose program is not drawn; also: the assembler's refresh rule fits every mapped word but one (our count) | Single source | §13 | comp. §3.8; Q24 |
| A refresh cycle costs 4 or 8 ticks, 3.5% of time overall and 7% with rev 2 Nexus boards | IMP p. 19 | none; also: TMC's 1991 clock test accepts a real-time count only if each refresh adds two to three counts (tape 2 `uc-performance-monitor.sbin4`, TMC diagnostic expects); at the documentation's rate that is 8 to 12 ticks, which admits the 8-tick cost and, once a run holds more than 16 refreshes, not the 4-tick one (an inference) | Single source | §2.5; §33 f. 11 | §9.2, §21; Q24 |
| The real-time count advances once every 4 high-speed ticks, 143 ns on a 7 MHz CM-2 (rev-4-uwdefs's 125 ns is 4 ticks at 8 MHz) | rev-4-uwdefs (PERF MON) | for: TMC's 1991 clock test, which expects about N × 1000 counts for 4,000 words of the CLK-CNTL code named N-TICK (tape 2 `uc-performance-monitor.sbin4`, TMC diagnostic expects), counts that fit this rate with the table's lengths (an inference, strong), a TMC statement like the primary source; RN611 p. 31's calibrated 7.00 MHz, which fits this rate if that machine ran at 7 MHz (an inference; note 4); against: IMP pp. 19-20 (500 ns per count, and overflow times that fit neither rate) (note 4) | Conflicting | §2.5; §16 f. 26; §33 f. 10; §54 f. 1 | §9.1, §9.4, §18; Q24 |
| The performance monitor: a 40-bit counter of real time, microcycles, page faults or refreshes | IMP pp. 19-20 | SEQSCH sheet 15 (five 8-bit counters with their own clock state machine, and a registered PAL that takes the PERF-MON code, the new-page and refresh signals and SYNC-CNTL); also: rev-4-uwdefs (the PERF-MON codes) and tape 2 `uc-performance-monitor.sbin4` (TMC diagnostic expects: 40 bits read back in two parts, one count per code-2 word with carry and a wrap from all ones to 0, 0 after CLEAR-PERFORMANCE-MONITOR, no count outside a sticky mode) (note 5) | Corroborated | §2.5; §33 f. 8 | §9.4; comp. §3.8 |

Note 1. RN611 p. 31's sample run reports a calibrated 7.00 MHz.
`cmverify` divides its timer's real-time count by the front end's
elapsed time over a 2-second sleep and rounds to the nearest 0.5 MHz
[survey §54 f. 1; manual §18], so the run observes a real-time count
rate of 6.75 to 7.25 million a second, as the front end's clock
measured it (section 15, check 22). RN611 does not give that machine's
clock. The reading bears on the clock rate only through the real-time
count rate, whose row below is Conflicting, and this row's CM-200
rates, 8 or 10 MHz, rest on RN611 p. 12 alone, so it does not raise
this row. UG61 p. 104 prints an unrounded 7.04633 MHz from a routine
not identified [survey §54, addendum]. A
configuration's "4 MHz" is a rev 2 crystal name that selects 7 MHz, by
tape 2 `boot/beta/f6101/nexus-support.lisp` alone [survey §16 f. 27;
manual §9.1], and RN611 p. 12 calls the administrator's guide's 4 MHz
wrong. Manual §9.1 discusses the other figures: TGF p. 4's "about
8 MHz", and HA88's and P547's 6.5 MHz. The rev 3 Nexus's other
settings and the CM-200 rates rest on TMC's statements alone.

Note 2. The figures in rev-4-uwdefs's performance-monitor notes and
IMP p. 19's "crystal divided by four" bear on the conflicting
real-time rate, so they are not counted here. TS90 p. 93's half a
microsecond per bit is consistent with it.

Note 3. Manual §9.2 compares the table with IMP. design.md §11.3 takes
the table. The March 1987 definition has no CLK-CNTL field, only a
one-bit stretch of the CM clock, so it does not bear on the table
(DEF5 pp. 8-10) [survey §24 f. 1, 5].

Note 4. *Inference* (manual §9.1; survey §16 f. 26): IMP's 500 ns is a
slip for 125 ns. TMC's 1991 clock test expects counts that fit one
count per 4 ticks with the table's lengths (*inference, strong*)
[survey §33 f. 10], a second TMC statement for it, not a witness of
another kind. RN611 p. 31's calibrated 7.00 MHz is an observation: a
real-time count of 6.75 to 7.25 million a second, as the front end's
clock measured it [survey §54 f. 1; manual §18]. Whatever that
machine's clock, 7, 8 or 8.5 MHz on a CM-2 (manual §9.1), it rules out
500 ns, about 2 million a second, and a count on every tick, 28 million
or more; it fits one count per 4 ticks only if the machine ran at
7 MHz, which RN611 does not state, so it is listed with the rate's
supporters without resolving the conflict. UG61 p. 104's unrounded
7.04633 MHz, from a routine not identified, agrees if it was computed
the same way [survey §54, addendum]. The drawings cannot settle it,
because the performance monitor's clock program is not drawn.

Note 5. No dated record covers SEQSCH sheet 15; the manual cites it.
That the IMP reads the count as two FIFO words rests on IMP pp. 19-20
alone, and which PERF-MON code selects which mode rests on IMP and
rev-4-uwdefs, since the PAL's equations are not drawn.

**Where cm2 depends on it.** design.md §11.3's cost model takes each
microcycle's length from the conflicting CLK-CNTL table, refresh cycles
where the single-source gating allows them, and the 8-tick page fault
from section 4.3. `design-timing.md` §6.4 gives a refresh 8 ticks, IMP's
longer single-source cost and, at the documentation's real-time rate,
the one TMC's clock test admits (an inference) [survey §33 f. 11],
every 224 ticks, which keeps IMP's 3.5% share; no source
gives the interval, only that share. It leaves the conflicting write
length to `design-timing.md`, and configures the tick period, citing the
sources' disagreement (manual §9.1): the tick period rests on the
conflicting real-time row and the single-source clock rate, while the
ratio of 4 ticks to a CM clock period is the single-source row of its
own. design-microword.md's `page-mode-same-word` and its §16.3 question
3 feed the same model. The performance monitor reads the timeline
(design.md §11.2), so programs' timers, and the timer calibration of
`new-timer.lisp` and `cmverify`, rest on the conflicting real-time rate.

## 10. The front-end interface

The FEBI, its Sun VME register block, and how cold boot loads the
control store through it:
[manual §10](cm2-manual.md#10-the-front-end-interface) and
[companion §6](cm2-manual-microcode.md#6-loading-the-control-store).
Much of it rests on TMC's front-end software, one family. Runs of that
software under QEMU show what the software does, not what the board
does. The micro-address the host sees is in section 8.1, the host's trap
requests in section 8.5, and the driver's own behaviour in section 13.1.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The FEBI is a board on the front end's own bus, VMEbus on a Sun-4; the GBUS joins the Nexus and each sequencer | TS90 p. 21; TS87 pp. 10, 30 | VMEPH (photographs of the VME board); SEQSCH sheet 42 (the GBUS connector: data, parity, register select, acknowledge, FIFO status, clocks); also: ARC611 `sys/cmreg.h`, tape 1 `vmefebi-code.lisp` (note 1) | Corroborated | §2.7; §7; §14; §16 f. 20 | §10.1 |
| The Sun VME register offsets, in a 64 KB block, with one offset for both FIFOs; the default base 0x800000 in A24 space, set by eight switches for A23-A16, a switch that is on giving 0 | ARC611 `sys/cmreg.h`; VMEPH photo 01 (the address label), photos 02 and 05 (the switches) | used by the driver, `vbutil` and `coldboot-paris`, which reach the board through the offsets in normal operation; TMC's statements, for the photographed base: ARC611 `sys/cm.config.sun4` (A24 at 0x800000, then 0x10000 per unit) (note 2) | Corroborated | §2.7; §7; §11; §14 | §10.2 |
| The board answers A24 supervisor data cycles (modifier 0x3D), the only kind the front end's mappings make | derived from the SunOS kernel's placement of the units in supervisor D32 VME space (`vme24d32`) | none for the board's decode; the run under QEMU observed only this kind; the next row excludes A32 only | Inference | §10; §12 | - |
| A board with TMC's address-mode correction does not answer its address in A32 space | used by ARC611 `etc.sun4/vbutil`, a shipped diagnostic whose address-mode test reports a board that answers there as needing an ECO (static analysis) | none | Single source | §26 f. 9 | §10.2 |
| The interrupt vector register holds 32 bits | used by ARC611 `etc.sun4/vbutil`, a shipped diagnostic whose walking-ones test requires every bit to read back (static analysis) | none; also: ARC611 `sys/cmreg.h` (read/write, no width); the driver writes 8-bit vectors (`sys/cm.c`, `sys/cm.config.sun4`) | Single source | §26 f. 1 | §10.2 |
| The interrupt acknowledge returns the vector register's low 8 bits | derived from the 8-bit vectors the driver writes (ARC611 `sys/cm.c`, `sys/cm.config.sun4`) | none | Inference | §26 f. 1 | §10.2; Q6 |
| CSR and HSTAT bit layouts, which HSTAT bits show the present state (0, 1, 3, 5) and which the last transaction (11:8, 12, 13), and which conditions the CSR latches | ARC611 `sys/cmreg.h` | none; also: tape 2 `febi-code-defs.sbin4`, tape 1 `vmefebi-code.lisp`, ARC611 `sys/cm.c` (notes 3, 7) | Single source | §16 f. 23; §26 f. 4 | §10.2 |
| Writing a one clears a latched CSR condition | used by ARC611 `sys/cm.c`, `vbutil` and `coldboot-paris`, which all clear conditions so | none; no document states it (note 3) | Single source | §11; §16 f. 23 | §10.2, §16.2; Q25 |
| Illegal accesses: the HBUS no-op register, or any HBUS access with HBUS enable clear, latches a timeout; a write to HSTAT, UCSR1 or UCSR2, a 16-bit write in the test, latches an access error without reaching the HBUS | used by ARC611 `etc.sun4/vbutil`, a shipped diagnostic whose test expects them (static analysis) | none; RN611 p. 13 says the test provokes VMEbus timeouts, not which accesses do; the test changes the register and the width together, so which of the two the access error answers is in the Unknown row | Single source | §16 f. 21; §26 f. 9 | §10.2 |
| A latched FIFO condition is set whenever its condition holds, whatever the enables, and still reads set after a clear while the condition lasts | used by ARC611 `etc.sun4/vbutil`, a shipped diagnostic whose two tests count an error otherwise (static analysis) | none; ARC611 `sys/cmreg.h` describes two of the conditions as events, which states no clearing rule (note 8) | Single source | §26 f. 5 | §10.2 |
| With disable-HBUS-on-error set, a CM exception disables the HBUS | derived from tape 1 `vmefebi-code.lisp` (a comment: with the bit set the host could not reach the Nexus after a CM error) | none; no program in the archives sets the bit | Inference | §26 f. 3 | §10.2; Q6 |
| A Nexus status read leaves HBUS dirty clear on a corrected board | used by ARC611 `etc.sun4/vbutil`, a shipped diagnostic that reports a board on which it does not as needing an ECO (static analysis) | none | Single source | §16 f. 23; §26 f. 9 | §10.2 |
| HBUS dirty follows use of the FIFO register; reads of Nexus R0 and UCSR0 do not set it | derived from ARC611 `sys/cmacct.h` (the count's definition), `sys/cm.c` (the VAX build's page-modify bit, the Sun build's sampling) and the sample record of `man/CMOST/man8/cm-acctd.8` | none (note 9) | Inference | §26 f. 9 | §10.2, §16.5; Q6 |
| Input FIFO ready means room for at least 250 of the input FIFO's 512 words | tape 1 `vmefebi-code.lisp` | used by the Paris library's FIFO writer (`_CMI_wait_for_room_in_ififo` in ARC611 `lib.sun4/libparis2-6104.a`), which writes up to 250 words after each ready (manual §12.1); SEQSCH sheet 1 (the 512-word FIFO), whose ready line reaches the Nexus as GBUS IFIR, an output of the flag PAL U186 (sheets 2, 42) (note 4) | Corroborated | §14; §16 f. 20, 23; §24 f. 7 | §10.2, §12.1 |
| UCSR0's fields, bits 14:13 making the UCCSA window reach sequencer register 2 (configuration) or 3 (a 2K x 8 EEPROM's interface); UCSR2 is not decoded on the CM-2, whose board decodes direct reads of registers 0 and 1 only | ARC611 `sys/cm.c`, `sys/cmreg.h`, `coldboot-paris` (static analysis); tape 2 `ucc-defs.sbin4` | SEQSCH sheets 4-7 (the read map, the GBUS decode, the register-mode path, registers 2 and 3) (note 5) | Corroborated | §11; §13; §16 f. 20, 24; §24 f. 12 | §10.2, §10.3; comp. §6 |
| Which UCSR0 bits read back (14:13, 9:6, 3:0) and which are write-only (12:10, 5) | tape 2 `test-ucc-group-1.lisp` (TMC diagnostic expects) | none; SEQSCH sheet 4 grounds the read-back of 12:10 | Single source | §16 f. 24 (12:10 only) | §10.2 |
| UCSR0 bit 1 resets both sequencer FIFOs | SEQSCH sheets 1, 3, 4, 27 (the reset nets and their loads) | tape 2 `uc-fifo.sbin4` (TMC diagnostic expects both FIFOs empty after the reset; static analysis); also: DEF5 p. 14 | Corroborated | §31 f. 1 | §10.2, §10.3 |
| A host write to a full input FIFO completes and its word is lost | derived from SEQSCH sheets 1, 2, 7, 8, 42 (an acknowledge independent of the FIFOs, no record, no full line) and IDT7201 p. 4 | none; TMC's fill test (tape 2 `uc-fifo.sbin4`) writes past input ready and expects every word to land, so nothing holds a write when the ready line drops (note 4) | Inference | §31 f. 3 | §12.1; comp. §2.10 |
| The download: a reset pulse with the masks and diagnostic mode, then UCCSA and four UCCSD words for each of 65,536 addresses (zeros where unused), an HBUS check per word, a read-back pass, and RUN | ARC611 `etc.sun4/coldboot-paris` (static analysis) | observed under QEMU | Direct, run | §11; §13 | §10.3, §16.4; comp. §6 |
| The board assembles four UCCSD writes into microword words 0-3 in order, and four reads return them; after RUN the loader waits for the FEBI's input-FIFO-ready interrupt | derived from the order in which ARC611 `coldboot-paris` writes and reads, and from the QEMU run, in which it enables the interrupt and waits 60 s | none; the loader depends on the order, a use noted, not counted, since no record documents what another order would break; DEF5 p. 19 states the order, and the same order for reads, for its 112-bit word, a TMC statement about an earlier, narrower word, not about the 128-bit board; no static reading of the wait is recorded | Inference | §11; §13; §24 f. 13 | §10.3; comp. §6; Q25 |
| Reset followed by RUN starts execution at address 0 with an empty stack | derived from SEQSCH sheet 27 (reset clears SEQ-I to JZ) and IDT410 p. 6 (JZ goes to 0 and empties the stack) | none; cold boot starts the sequencer with a routine named for address 0, then dispatches; the trap-instruction PAL's equations are not drawn | Inference | §13; §15 f. 15 | §10.3; comp. §4.8; Q25 |
| The loader may rewrite address 13's next address, fixing its parity, to choose one of five dispatch cycles | ARC611 `etc.sun4/coldboot-paris` (static analysis) | none; also: TMC's Lisp cold boot, which uses a macroinstruction instead | Direct | §13; §22 f. 10, 12 | §10.3, §16.4; comp. §6 |
| The FEBI EEPROM: 2,048 bytes, one in the low byte of each word from 0x8000, used, among the programs examined, only as `vbutil`'s maintenance log | ARC611 `sys/cmreg.h`; `etc.sun4/vbutil` (strings and static analysis) | none counted; VMEPH photo 05 shows an AT28C17, read as 2K x 8 without a data sheet (note 6) | Single source | §16 f. 22 | §10.2 |
| TMC's C/Paris hard-error report reads sequencer register 3 of each attached sequencer on every hard error and only prints it; the Lisp sequencer error report does the same; no program examined writes register 3 | ARC611 `etc.sun4/coldboot-paris`, `_CMI_get_ucc_state` and `_CMI_print_one_ucc_regs` (static analysis); tape 2 `sequencer-error.lisp`, `ucc-code.sbin4` | the `starlisp-ts` band's capture code; observed under QEMU in the apps-1 and uccsa-1 runs, every report reading it | Direct, run | §68 f. 1, 2, 6 | §10.3 |
| A read of sequencer register 3 returns bits 31:16 as last written, bits 7:0 from the EEPROM when both enables are low and from the data register's latch when bit 31 is high, and changes nothing | derived from SEQSCH sheet 6 and the ALS652's function table (not held) | none; UG61 p. 171 prints a deferred error from a time-sharing session whose report, by inference, read the register (note 10) | Inference | §68 f. 4, 5 | §10.3; Q6 |
| Sequencer register 3 reads 0xFFFFFFFF: bit 31 set, the EEPROM's outputs off, so no contents are assumed | - | none (note 10) | Inference (cm2) | §68 f. 11 | `seq-registers-2-3` |
| Nexus and FEBI details the software does not show: HBUS and GBUS timing, the time limit's unit, what a read of an empty output FIFO does at the Nexus or FEBI, asynchronous mode, soft reset, the width of the interrupt acknowledge, which conditions disable the HBUS under disable-HBUS-on-error and what enables it again, whether the CM-exception latch stays set while the exception lasts, whether output-FIFO reads or other sequencer accesses set HBUS dirty, whether a 32-bit write to HSTAT, UCSR1 or UCSR2 or a 16-bit access to another register sets the access error, a UCSR2 read on a CM-2, the Nexus's logic for a read without the direct bit (section 2's QTR rows), Nexus R3 bits 30:17 and R2 bits 15:9, what a write of R3 bit 31 as 1 does with the NVRAM's write enable clear; the contents of the FEBI EEPROM, the sequencer EEPROMs and the Nexus NVRAM, and what sequencer register 3 holds after power-up | - | none | Unknown | §16 f. 17, 18, 22-24; §26 f. 1-5, 7, 9; §31 f. 6; §52 f. 16 | §3.3, §10.2, §10.3; Q6 |

Note 1. OS88 pp. 4-5 and tape 1 `vmefebi-low-level.c` give sixteen HBUS
register numbers, four of them the Nexus's, of which numbers 0 and 3
name no register (manual §10.1). That the Lisp layer's register number
is the HBUS register-select code is an inference: the sequencer's decode
is in PALs whose equations are not drawn [survey §16 f. 16]. The March
1987 definition gives the same registers codes 1, 2, 4, 5, 6 and 12-15
of its 4-bit register select (DEF5 p. 14) [survey §24 f. 12], which
supports the inference. A VAXBI board on a VAX front end rests on TMC's
statements alone (section 14). That the FEBI is cabled to the Nexus by
the HBUS rests on tape 1 `vmefebi-code.lisp` alone [survey §16 f. 20];
the driver reaches the Nexus registers through the FEBI, which shows a
path but not what carries it.

Note 2. The SunOS driver, its header, `vbutil`, `coldboot-paris` and
the Lisp FEBI layer agree throughout and are one family. The use
covers the offsets; that each register is decoded over a 1 KB window
rests on `cmreg.h` alone. The label in photo 01 gives the switches'
address bits, their sense and the default.

Note 3. The driver and the loader depend on some of the bits, such as
the latched conditions and input FIFO ready; the layout as a whole
rests on the family's statements. Every program of the family that
clears a condition writes a one to it, and with any other rule the
driver would treat every Nexus status read as failed and report the CM
powered off (manual §16.2). That dependence is the rule's one witness,
as for the node word order (section 4.1). No document states the rule,
so the manual labels it an *inference* (§10.2).

Note 4. TMC's FEBI code gives the room as 256 words, half the FIFO
[survey §16 f. 23]. The library's use shows room for 250 words, the most
it writes after a ready, so 256 rests on TMC's statement. The drawing
establishes the FIFO's depth. *Inference* (manual §10.2): the ready flag
means that the input chips' half-full flags are inactive, since a 7201A
keeps that flag inactive while it holds 256 words or fewer (IDT7201 p.
4); but those flags and the full flags enter only the flag PAL U186,
whose output GBUS IFIR leaves on the backplane connector, and the empty
flags only the read PAL U140 (SEQSCH sheets 1, 2, 42), so the exact rule
is unknown [survey §24 f. 7, 19]. The library's counts are cited in
manual §12.1; no dated record holds them. A write to a full input FIFO
is acknowledged by the board, ignored by the chips (IDT7201 p. 4) and
recorded nowhere, and no full line leaves the board (SEQSCH sheets 1, 2,
7, 8, 42). So the write completes and its word is lost (*inference*,
companion §2.10) [survey §31 f. 3]; design.md §9.1 builds on that.

Note 5. Cold boot configures every sequencer through register 2, but no
record shows a failure that a wrong window would cause, so the use is
not counted; the drawing carries the rating. Register 2's machine-size
and processors-per-sequencer codes rest on cold boot and `ucc-code`, one
family [survey §13]. That the machine-size code counts the cube
dimensions disabled below a full machine is an inference from the field
name and the codes. The memory-size code is in section 4.2. That UCSR2
is a CM-1 register rests on `cmreg.h` alone. The March 1987 definition
names bits 16, 18, 19 and 21 in the ready sense, where the drawing's
buffered nets give the full, half-full and empty sense of the 1991
sources, so DEF5's names are the older (DEF5 pp. 15-16; SEQSCH sheet 4)
[survey §24 f. 12]. On the drawing bits 16, 17, 20 and 21 come from
U186, bit 18 from U140 and bit 19 from U216 (SEQSCH sheets 1-4; manual
§10.2). TMC's 1991 FIFO test reads bits 16-21 in the same sense
[survey §31 f. 2].

Note 6. *Inference* (manual §10.2): an all-zero EEPROM is an empty
log, and offsets from 0xA000 alias the device.

Note 7. That bits 0, 1, 3 and 5 show the present state rests on how the
family reads them: the driver polls bit 0 and reads bits 1 and 5 for the
present condition, and the Lisp error report tells a present exception
from one only latched. That bits 11:8, 12 and 13 describe the last
transaction is `cmreg.h`'s statement; no program tests bit 13
[survey §26 f. 4]. That bit 13 records a parity-valid indication like the
GBUS's (SEQSCH sheet 42) is an *inference* (manual §10.2).

Note 8. `vbutil` clears every latch with all enables off and then
requires each FIFO latch whose condition HSTAT shows to read set, and its
interrupt test requires the latch and the interrupt after enabling one
condition; an edge-triggered latch would fail both on every run in which
a condition holds. The header's wording ("became" empty or ready) reads
as an event but states no rule for a clear, so it is not counted against
the row. The CM-exception latch is in the Unknown row: `vbutil`'s
interrupt test expects the interrupt the same way, but its checks of the
latch read the input-FIFO-empty bit, and the Lisp error report has a
message for an exception present while its latch is clear. The driver
clears a condition's latch just before enabling its interrupt
(ARC611 `sys/cm.c`, `EnableEventInterrupt`); that fits the row, but a
miss under the other reading would be a race its timed wait hides, so it
is not counted as use [survey §26 f. 5].

Note 9. The count the driver keeps from HBUS dirty is defined in the
accounting record as ticks in which the input FIFO had been used, and the
VAX build computes it from the hardware's modified bit of the page that
holds that interface's FIFO register. The driver reads Nexus R0 and UCSR0
in every accounting tick right after sampling and clearing the bit, so
if those reads set it, every following tick would find it set; yet the
sample record of the `cm-acctd` manual page finds the bit set in 7,806
of 8,084 active ticks; the inference is that those reads do not set it. That
record is TMC's example output, read here only for its counts
[survey §26 f. 9].

Note 10. The register-3 reads are not counted as use: a value that is
only printed says nothing about the value, since any answer lets the
report finish. By inference the guide's session shows that a real
machine's read returned without stopping the report; it does not show
what it returned. What register 3 holds after power-up is unknown, and
with it whether a read presents the stored byte or an EEPROM byte;
cm2's all-ones value is chosen because it assumes no EEPROM contents
[survey §68 f. 5, 7, 11].

**Where cm2 depends on it.**

- **The FEBI model.** design.md §9.1 builds it on several weak rows: the
  single-source bit maps and read-back rule, the single-source
  write-one-to-clear, the inferred UCCSD order and the EEPROM row (2,048
  bytes, one in the low byte of each word from 0x8000 to 0x9FFC of an
  8,192-word window, with 0xA000-0xFFFC aliasing the device by the
  manual's inference, note 6, and the high 24 bits of a word stated by
  no source; `design-febi.md` owns both as registered inferences,
  recorded on use and stopping in strict mode), and takes a write to a
  full input FIFO as completing with its word lost (note 4). It leaves
  the Unknowns of the "Nexus and FEBI details" row to `design-febi.md`.
  There `febi-condition-level` rests on the FIFO-latch row and, for the
  CM exception, on the Unknown row; the HSTAT model, with
  `febi-hbus-metadata`, on the layout row and note 7; the vector
  register on the vector and acknowledge rows; `febi-hbus-dirty` on the
  two HBUS-dirty rows; and `febi-parity-policy`, for what
  disable-HBUS-on-error stops, on the disable-HBUS-on-error row.
- **Configuration.** design.md §9.4's `febi-vme-am` and
  design-frontend.md decision Q4 rest on the A24 supervisor inference,
  of which the A32 row settles only the address size;
  `febi-units` and `febi-vme-base` rest on the corroborated
  register-block row.
- **The front end.** design-frontend.md invariant I10 rests on the
  write-one-to-clear row and on the driver's handling of latched errors
  (section 13.1). Its cost model (§12.1-§12.2) uses the driver's
  background traffic (section 13.1) and the download row.
- **Loading.** design-microword.md §16.3 question 1 rests on the
  address-13 rewrite. A cm2 cold boot also rests on two Inference rows:
  the start at address 0 and the input-FIFO-ready interrupt, which the
  FEBI and sequencer models must supply.
- **The sequencer model's register 3.** design-sequencer.md §5.3 answers
  a read of it with all ones, resting on the read-path row and on the
  `seq-registers-2-3` row, and keeps a write the stop `nvm-access`;
  every TMC hard-error report reaches it (the report row).

## 11. I/O and the front-panel lights

The I/O lines, the CMIOC and CMIO bus, the framebuffer and the
front-panel lights: [manual §11](cm2-manual.md#11-the-io-system).
Section 11.1 covers the chip's I/O pin and the I/O system. Sections
11.2 to 11.4 cover the lights, which
[manual §11.4](cm2-manual.md#114-front-panel-lights) describes and
[survey §25](research-survey.md#25-the-front-panel-lights) records:
how a light is driven, what it shows, and where it sits.

### 11.1 The I/O pin and the I/O system

Apart from the chip's pin, which BETA specifies, nearly all of the I/O
system rests on the Technical Summaries, a single source (TS90 pp. 74,
99-118; also TS87 pp. 32-33 and P105) [survey §14; manual
§11.1-§11.3]: a backplane's 8K processors in two banks of 4K over 256
chips, 256-bit transfers (288 with parity), 2 to 16 channels, the
CMIOC's FIFO and the 72-bit CMIO bus, and a framebuffer fed by one
backplane's 256 I/O lines. TS87 pp. 32-33 describes an earlier
configuration, with at most eight channels in a 64K machine. That
P105's bus is the CMIO bus is an inference. The sequencer's side, its
I/O control field and I/O-ready condition, is in rev-4-uwdefs and
SEQSCH sheet 21 (companion §3.6), and its bank lines and ready path in
SEQSCH sheets 2, 33 and 40-42 [survey §67]. Manual Appendix A records
the disagreeing CMIO bus rates. The framebuffer's programming rests on
TMC's 1991 software, its CMFB library, microcode and diagnostics
[survey §58, §67; manual §11.3], which the map counts as use. cm2
models the I/O system on every machine and a framebuffer where the
configuration names one (design.md §9.4, decision D33); the readings it
takes are labelled in design-framebuffer.md §5.8.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The chip's one I/O pin is also its global pin; LOADA latches its level, and Which-Dims-Receive 29 moves the latch into Cube-In | BETA pp. 7-9, 24, 28-29 | used by the 1991 I/O microcode, which receives through the latch and sends through the global (tape 2 `paris/hardware/io/f6102/cmioc-ucode-very-new.lisp`) (note 1) | Corroborated | §16 f. 13 | §11.1 |
| A backplane has two I/O slots, and the framebuffer's video leaves on three coaxial cables | TS90 pp. 100, 115, 117 | none for the CM-2 itself (note 2) | Single source | §58 f. 26 | §11.1, §11.3 |
| The framebuffer shows its memory through tables of scan-line start addresses, switched only between frames, and 256-entry colour tables; 8-bit mode leaves room for a second picture | TS87 pp. 36-37; TS90 pp. 116-117 | use: the 1991 CMFB library builds two such tables in the board's memory, points the board at one after vertical sync and copies the colour tables in with LUT-GO (tape 2 `graphics/framebuffer/f6102/slag.lisp`, `luts.lisp`; `paris/hardware/io/f6102/fb-ucode-new.lisp`) | Corroborated | §58 f. 2, 10-12 | §11.3 |
| The framebuffer is selected by the I/O select register and driven by IO-CNTL: a register number on MADDR with the value on the instruction lines (WRITE-REG), a READ-REG of the register followed by one of register 0x30 with the value returned through RDATA, a presence test that writes and reads back 0x30, and superword transfers in which each WRITE-BLOCK or READ-BLOCK carries one bit from each chip of a wedge, every chip of the machine driving its pin in a write | tape 2 `paris/hardware/io/f6102/fb-ucode-new.lisp`, `old-ucmacros.lisp`, `io-microcode.lisp`; `graphics/framebuffer/f6102/constants.lisp`, `low-level.lisp` (use) | none of another kind; also: the routines' names in both 6.1.04 symbol files (note 1) | Single source | §58 f. 4-9, 14 | §11.3 |
| The sequencer decodes the I/O control field into four lines, READ IO A and B and LOAD IO A and B, which leave on the connector that carries the processor-board selects; the lines whose names fit an I/O board's bus carry no A or B, and a copy of the undecoded field goes out with the buffered lines | SEQSCH sheets 33, 40-42 | none of another kind for the lines; TS90 p. 102 and TS87 p. 32 say only that the sequencer controls a bank switch (note 3) | Single source | §67 f. 1 | §11.1 |
| The four lines are bank lines (their A and B those of READ-BLOCK-A and -B, whose wedges are taken for TS90's banks), and the processor boards gate their chips' pins onto the I/O lines under them, bank A on boards 0-7 and B on 8-15, so that the I/O board sees one bank | derived from the lines' names and place beside the board selects, the wedge-is-bank inference (survey §58 f. 8), TS90's bank switch, and the framebuffer microcode's priming of a read of either wedge with READ-BLOCK-A (tape 2 `paris/hardware/io/f6102/fb-ucode-new.lisp`) | none | Inference | §67 f. 1, 2 | §11.1 |
| The I/O-ready branch condition is the Nexus's I/O-ready signal, registered by the constant clock; the sequencer sends the Nexus the AND of its inputs IO READY A and B | SEQSCH sheets 2, 21, 40, 42 | none | Single source | §67 f. 8 | §11.1; comp. §2.3 |
| A superword transfer fills a tile from START-ADDRESS in raster order of blocks, its superwords counted over the wedges in physical order, then the bit addresses, then the processors of a chip, and the count continues across the microcode calls of one SET-XFER-GO, each of which sends the board's own backplane after the library has swapped another backplane's data into it | tape 2 `diagnostics/framebuffer/f6102/verifiers.lisp` (expected results); `graphics/framebuffer/f6102/superword-io.lisp` (use) | none of another kind (note 1) | Single source | §67 f. 4 | §11.3 |
| The transfer engine keeps its address in quarter blocks, starts at 4 x START-ADDRESS (plus 2 for a serial lower half), steps 4 per superword and 2 per serial word, and adds OFFSET instead of the step at every WIDTH-th access | derived from the live library's WIDTH and OFFSET values for superword tiles, serial tiles and single accesses (tape 2 `graphics/framebuffer/f6102/constants.lisp`, `instr-io.lisp`), which the rule reproduces and two alternatives do not | none (note 1) | Inference | §67 f. 5 | §11.3 |
| A superword read runs one block command ahead: each READ-BLOCK makes the board drive the superword fetched at the previous command | derived from the microcode's priming READ-BLOCK, its skip flag and the loop's command count (tape 2 `paris/hardware/io/f6102/fb-ucode-new.lisp`; `diagnostics/framebuffer/f6102/superdiags.lisp`) | none | Inference | §67 f. 3 | §11.3 |
| An I/O register read at an empty slot of a backplane that is present, which no board answers, puts 0xFFFF in RDATA; at a missing buffer board's backplane TMC's comment says the read returns garbage | derived from the framebuffer and CMIOC presence tests and the vertical-sync wait's AND across sequencers (tape 2 `graphics/framebuffer/f6102/low-level.lisp`; `paris/hardware/io/f6102/cmioc-ucode-very-new.lisp`, `fb-ucode-new.lisp`), the one value under which all three work | the CMIS comments that an undriven section reads all ones (comp. §2.11) | Inference | §67 f. 7 | §11.3; comp. §2.11 |
| The 6.1.04 patch `fb-ucode-patch` redefines the vertical-sync wait with a starting count of 61,440 where the 1991 source has 0x3000, and the shipped 6.1.04 CM-2 image holds 61,440 in all four waits; that the patch changes nothing else rests on the redefined macro, its reassembled routines not having been compared with an unpatched image | tape 1 cm-required `patch/paris/f6104/fb-ucode-patch.sbin4` (decoded) | ARC611 `microcode-cm2/paris-ucode.cs` (decoded) | Direct | §67 f. 9 | §11.3 |
| The 6.1.04 CM-200 image's framebuffer microcode differs from the CM-2 image's only in 33 STOREs of computed length, run for 6 ticks instead of 7 | ARC611 `microcode-cm2/paris-ucode.cs`, `microcode-cm200/paris-ucode.cs` (every word of the region decoded and compared) | none | Direct | §67 f. 12 | §11.3 |
| How a backplane gives a CMIOC or a framebuffer 256 separate lines and also joins the same pins into one global line; what a LOADA latches from a pin that no board drives; how the I/O controller is programmed; which control code asserts which bank line, and what IO READY A and B name; when the framebuffer drops I/O ready; whether its first READ-REG loads register 0x30; its address past the end of video memory; which part makes its video timing; the C library's configuration and allocation code | - | none; P105 and the `vmeio612` sources are unread, the CMIOC microcode was read for the pin's use and its presence test, and the sequencer's I/O PAL equations are not drawn (survey §67, "What remains open") | Unknown | §58 f. 25; §67 | §7.6, §11; Q9, Q10; `io-pin-released` |

Note 1. Survey §16 f. 13 records the pin's global function; the I/O
microcode's use is cited in manual §11.1, and no dated record holds it.
That this pin is the Technical Summaries' I/O line is an inference
(manual §11.1). Survey §58 reads the framebuffer library, its microcode and
its diagnostics. What they show is what the 1991 software sends and
expects; what the board does with it is the software's reading of the
board, and no drawing of the board was found. That the wedge of the
microcode is the Technical Summaries' bank, and that the second READ-REG
returns the first register's value, are inferences (survey §58 f. 5,
8). The live diagnostics' expected transfer order and the library's
register values agree (survey §67 f. 4, 5); they are two programs of
one team, both use, so they make one witness and not corroboration.
TMC marked one diagnostic file, `diag.lisp`, as too old to compile or
use (tape 2 `diagnostics/framebuffer/f6102/def-file-set.lisp`); no row
rests on it.

Note 2. A CM-2a's card cage has slots labelled I/O0 and I/O1, and its
rear panel a group labelled Frame Buffer 0 of three coaxial connectors
marked R, G and B (CSPH `cm2a-5`, `cm2a-4`; survey §58 f. 26). That
the photographed machine is a CM-2a is its owner's word, its cage also
holds slots labelled NX and UC0, and that the CM-2 is built alike is
an inference (manual §11.1), so the photographs agree with TS90 without
counting as a second witness for the CM-2.

Note 3. TS90 and TS87 say only that the sequencer controls a bank
switch (TS90 p. 102; TS87 p. 32); the drawing shows four A and B lines
and where they go (survey §67 f. 1). No document names the lines, and
that they are the bank switch's lines is an inference, so the drawing
row stays Single source. TS90 also has the switch toggle on alternate
bits, where the framebuffer microcode changes bank per run of a whole
wedge (survey §67 f. 2); the CMIOC's loops were not read for this.

### 11.2 How a light is driven

From the chip's pin, through the sequencer's strobe, to the latch on
the processor board. The chip's side rests on BETA, and the strobe on
TMC's microword documentation and the sequencer drawing. No
processor-board drawing was found, so two links are known only by
inference: that the pin's LED is the chip's front-panel light, and how
the board latches it. The pin's chip-select role is in section 4.4, and
the Global-latch's condition term in section 7.4.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A chip's LED-CS pin is its chip-select input in READ, LOADI and RUG cycles and drives an LED in STORE and ROUTE cycles: in a STORE from the chip's Global-latch, which the STORE loads with the NOR over its 16 processors of (condition AND carry), in a ROUTE from the OR of its message-present latches; the Led-Enable bit of the RUG error register, enabled at setup, gates both drives | BETA pp. 8-9, 16, 28-29 | none; the slice reads use the chip-select role (section 4.4) and the router microcode the ROUTE signal on the global pin (section 7.2), but no use bears on what drives a light (note 2) | Single source | §25 f. 2 | §5.8, §7.6, §11.4 |
| The LED that LED-CS drives is the chip's front-panel light | derived from BETA pp. 28-29 (the pin drives an LED) and TR88 p. 7 (one front-panel light per chip) | none | Inference | §25 f. 2 | §5.8, §11.4 |
| The microword's latch-LED function reaches the processor boards as one strobe per sequencer on the backplane | rev-4-uwdefs (LATCH-LED); DEF5 pp. 8, 12 (the function latches the LED on the matrix board) | SEQSCH sheets 36, 41 (the strobe, buffered and active low, going to the backplane beside the buffered opcode lines) (note 3) | Corroborated | §25 f. 3 | §11.4; comp. §3.9 |
| Each processor board latches its 32 chips' LED-CS pins on the strobe and drives one LED from each latched bit | derived from BETA pp. 8, 29 (the pin drives the LED), DEF5 p. 12 (the latch is on the matrix board) and TR88 p. 7 (32 chips to a board, one light to a chip) | none | Inference | §25 f. 3 | §11.4 |
| A light keeps its value until the next strobe, so a pattern a program writes stays unless the system display replaces it | PARIS60 p. 307; DEF5 p. 12 | none | Single source | §25 f. 4 | §11.4 |
| A light takes the value of the STORE that strobes it, not that of the STORE before | derived from BETA p. 8 (the pin carries the Global-latch, which the STORE loads) and the system display, which strobes in a third STORE that offers the bit it shows, after a second that offers the bit's complement (tape 2 `paris/hardware/common/f6101/blinking.lisp`) | none; had the light taken the earlier STORE's value, the random pattern of section 11.3, whose complement has a 1 in every chip, would show every light dark instead of a random half; the microcode samples the shared global line two words after a STORE (section 7.4), a wait for the line that a latch on each chip's own pin need not share | Inference | §25 f. 6 | §11.4; Q27 |
| Where the strobe starts on the sequencer board; the processor board's latch, its clock edge, any inversion and the LED drivers | - | none; the sheets searched do not show where the strobe starts, and no processor-board drawing was found | Unknown | §25 f. 3 | §11.4; Q27 |

Note 2. The Global-latch's condition term is the Conflicting row of
section 7.4, which the manual adopts (§7.6). No use of the lights is
counted: a wrong light stops no product path and changes no result
([Use](#use)). BETA's status register marks the chip-select bit active
high, with a query, where its pin table gives LED-CS as active low
(BETA pp. 16, 28; manual §5.8, *Note*); design-array.md §16.2 (BETA
item 6) finds the difference unobservable for chip select.

Note 3. The drawing shows the strobe from its transceiver to the
backplane, and its buffering and polarity rest on the drawing alone.
Where the strobe starts on the board was not found on the sheets
searched [survey §25 f. 3], so its tie to the field's code rests on
TMC's statements and the line's name. That the processor boards latch
the lights with it rests on DEF5 alone, which is why the board-latch row
is an Inference.

### 11.3 What the lights show

Which value lights a light, which routines strobe the lights, and the
display the system runs while the machine is idle. Apart from the two
rows on which value lights a light and the display's speed, these are
facts about TMC's software, read from the 1991 sources and from both
decoded 6.1.04 images [survey §25], so most rows are Direct. The
display's speed rests on the clock rows of section 9.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| A light is lit when no processor of its chip has condition and carry both 1, and dark when one has: Paris lights a group's light when, and only when, every selected virtual processor of the group holds 0 | PARIS60 p. 307 | none; also: a comment on the 1991 `latch-leds` microcode, which reports that the routines turn a chip's light off when any of its sources is 1, the opposite of a specification it does not name (tape 2 `paris/hardware/random/f6102/hodgepodge-uc.lisp`) (note 4) | Single source | §25 f. 5 | §11.4 |
| BETA's LED table, which lights the LED with the pin high in the row it labels Global 0, means by Global the logical global, 1 when some processor has condition and carry both 1, so the chip gives the Paris rule with no inversion on the board | derived from BETA pp. 8, 16, 28-29: read as the value in the Global-latch, the table would make the pin carry the latch's inverse, against BETA's own statements that the pin is active low and matches the I/O pin | none; CHIP83 pp. 3, 29 describe an earlier chip whose LED lit when any Global flag was 1, the opposite rule, which is one candidate for the specification the 1991 comment means (note 4) | Inference | §25 f. 5 | §11.4 |
| Only these routines strobe the lights, alike in the 6.1.04 CM-2 and CM-200 images, and every strobe is in a STORE: Paris `latch-leds` and `latch-leds-always`, the system display, the CMIOC and framebuffer microcode in the STOREs that move I/O data, the host's load-load-store path, memory and processor diagnostics, and two router diagnostics; no Paris arithmetic, communication or floating-point operation does | ARC611 `microcode-cm2/paris-ucode.cs`, `microcode-cm200/paris-ucode.cs` (every word decoded) | none; also: the tape 2 sources of each routine, under `paris/hardware/` (note 5) | Direct | §25 f. 12 | §11.4 |
| `set-system-leds-mode` chooses the display: off; the blinking memory display; blink-sync, the same display stepped about 15 times faster, with a check that ganged sequencers stay in step; diagnostics, sync and the timer, which leave the lights alone; throb, which latched a memory bit chosen by each macroinstruction word and ran the blinking display while idle, and the performance monitor, both unsupported in 6.1.04 | ARC611 `include/paris.h`; tape 2 `paris/hardware/common/f6101/common-ucode-uc.lisp`, `paris/hardware/random/f6102/blinking.lisp` | none; also: PARIS60 p. 591, which lists every mode but the timer (note 6) | Direct | §25 f. 7 | §11.4 |
| A cold boot, from C/Paris or from Lisp, selects the blinking display; the image as loaded, before cold boot, runs the diagnostics dispatch cycle, which leaves the lights alone | ARC611 `etc.sun4/coldboot-paris` (static analysis); tape 2 `paris/hardware/random/f6102/blinking.lisp`, `boot/beta/f6101/lisp-hardware-interface.lisp`, `paris/hardware/common/f6101/common-ucode-uc.lisp` | none (note 6) | Direct | §25 f. 11 | §11.4, §16.4 |
| While the input FIFO is empty the dispatch loop runs the display: it waits a programmed count; steps to the next memory bit address, over the self-address field and then user memory above the system scratch area, wrapping at the top; tests the address with two STOREs that do not latch the lights, offering each processor's bit and then its complement to the global line, and moves to the next address without waiting when either finds no 1, that is when the bit is the same in every processor of the section; and otherwise latches every chip's light in a third STORE that offers the bit again, with every condition forced to 1 in all three | tape 2 `paris/hardware/common/f6101/blinking.lisp`, `common-ucode-uc.lisp`; ARC611 `microcode-cm2/paris-ucode.cs` (decoded) | none | Direct | §25 f. 8 | §11.4 |
| How the display ends: a FIFO word ends it within a few words during the wait and around a show, and within one pass of the skip loop, about 25 to 28 words, while it skips; a time-sharing request ends it only during the wait or right after a show, so a request that arrives during a scan waits until the routine reaches a plane to show or a FIFO word arrives; it saves its address only when it leaves during a test or in the two words after a show, so an idle period that ends during a wait discards the planes it showed | tape 2 `paris/hardware/common/f6101/blinking.lisp`; ARC611 `microcode-cm2/paris-ucode.cs` (decoded) | none (note 7) | Direct | §25 f. 8 | §11.4 |
| `random-and-pleasing-lights`, a Lisp utility, selects the blinking display and fills a 32,000-bit field with random bits in processor 0 of every chip only, relying on memory that a cold boot has cleared | tape 2 `paris/hardware/random/f6102/hodgepodge.lisp` | none | Direct | §25 f. 10 | §11.4 |
| An idle CM-2 at 7 MHz shows a new plane about every 51 ms, a 10 MHz CM-200 about every 36 ms, and blink-sync about every 3.4 ms, longer by an unknown amount where the wait's forced Nexus synchronizations and refreshes take time; a scan through a uniform 1 Mbit per processor keeps the last plane for about 4 s | derived from cold boot's wait counts, 120,000 and 12,000 (ARC611 `coldboot-paris`), and the two loops' three and two microwords per count (tape 2 `paris/hardware/common/f6101/blinking.lisp`), both Direct, and from one microcycle per CM clock period (section 9) | none; Aronson's suggestion of a 100-250 ms step for a simulator (HUDSON) is not a measurement of the machine | Inference | §22; §25 f. 9 | §11.4, App. A |

Note 4. PARIS60 and the comment are TMC statements, one witness, and
no use is counted (note 2). The rule's chip-level form includes the
condition term that the manual adopts (section 7.4); the system
display forces every condition to 1, so for it the carries alone
decide. Which specification the comment means is *unknown* (manual
§11.4). CHIP83 is a specification of another chip and names no author,
so it is no witness for the CM-2 (section 1). The board's latch, and any
inversion there, are the Unknown row of section 11.2.

Note 5. The two router diagnostics are a diagnostic send (tape 2
`paris/hardware/router/f6102/diag-router.lisp`) and a microcode version
of a router delivery cycle that a router test uses
(`paris/hardware/common/f6101/common-news-router.lisp`); the router's
own ROUTE macro can latch the lights, but no caller in the sources asks
it to (`paris/hardware/router/f6102/router-uc.lisp`). Manual §11.4 gives
the strobes' cycle lengths in each image. *Inference*
(manual §11.4): the lights flicker with the transferred bits during
I/O. A 1991 fault-finding tool writes ones into every chip of the
boards that report a thermal warning, latches them and asks the
operator to look, so under the rule above a hot board's 32 lights go
dark (tape 2 `hardware/error/f6101/find-cm-error.lisp`).

Note 6. PARIS60 p. 591 says that the off mode turns all the lights off,
but the 1991 Lisp mode switch latches nothing, so switching to off
leaves the last pattern in the lights (manual §11.4, *Note*); whether
the C library clears them is *unknown*. The throb mode survives only as
commented-out microcode. That a warm boot keeps the mode rests on
PARIS60 p. 669 alone; what warm boot issues is the Unknown row of
section 13.2. *Inference* (manual §11.4): after a cold boot an idle
machine shows the self-address planes, four with every light dark and
then one for each chip-number bit, lighting the chips whose bit is 0,
and keeps the last of them while it scans the rest of memory; whether
cold boot leaves data above `0x600`, which would add planes, has not
been checked.

Note 7. *Inference* (manual §11.4): most idle periods end during a
wait, since the wait is nearly all of the routine's time when memory is
not uniform; a program whose idle gaps each last between one and two
waits then sees the same plane in every gap, so the lights seem frozen.
How long a scan delays a time-sharing request rests on the timing row:
up to seconds when memory holds nothing.

### 11.4 Where the lights are

Where the lights sit on the cabinet, which chip each shows, and what
they look like. The counts rest on TMC's statements, and the panels and
strips on photographs: CMSPEC91's of a full machine, and HUDSONPH's of
one surviving machine. No processor-board, backplane or cabinet assembly
drawing was found, so which chip each light shows is an inference, and
its open parts are manual §22 question 27.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| One red light per processor chip, that is per 16 physical processors, 4,096 in a 64K machine, on the cabinet's front and back | TR88 p. 7; TS87 p. 17; TS90 p. 85; PARIS60 pp. 307, 591 | none; also: THIEL94 p. 15 (note 8) | Single source | §25 f. 1 | §11.4, App. A |
| The cube, about 1.5 m on a side, is eight subcubes; each holds 16 processor boards, a sequencer board and two I/O boards standing vertically, and 512 chips, nine dimensions of the chip hypercube; the 16K, 32K and 64K machines share one enclosure of 56 x 56 x 62 in | TR88 p. 7; THIEL94 p. 15; CMSPEC91 p. 2 | none (note 8) | Single source | §25 f. 13 | §11.4, App. A |
| Each subcube face shows two panels of lights of 8 columns by 32 rows, one column to a processor board; the photographed card cage has twenty slots, CM8 to CM15, I/O1, an unlabelled slot, UC0, I/O0 and CM7 down to CM0, of which the four in the middle show no lights | CMSPEC91 p. 1 (a photograph of a full machine); HUDSONPH 32907926133 | none; HUDSON, a later account, gives the same panels (note 8) | Single source | §25 f. 13 | §11.4, App. A |
| A board's strip shows its 32 chip lights, one panel column | TR88 p. 7 (32 processor chips to a board, one light to a chip) | CMSPEC91 p. 1 (a photograph: 32 rows to each panel column) (note 8) | Corroborated | §25 f. 13 | §11.4 |
| The strip is a column of black right-angle housings with room for two LEDs each; the top 11 housings hold two LEDs and those below only the lower one; a strip carries more LEDs than its 32 chip lights, 37 in the 26 housings in view in HUDSONPH 33337079670 | HUDSONPH 32878843504, 33337079670 | none | Single source | §25 f. 13 | §11.4 |
| Vertical pitch: the housings are 0.5 in apart, and a housing's two places about 5 mm apart | HUDSONPH 33337079670 (the tape beside the strips) | none; HUDSON, a later account, gives 0.5 in | Single source | §25 f. 13 | §11.4, App. A |
| Each housing holds one chip light, in its lower place, and none is without one, so a strip has 32 housings and 43 LEDs; the 11 others are the upper LEDs of the top 11 housings, within the panel's top 11 rows, and show something other than the chips | derived from the housing row, HUDSON's 32 and the strip's letters, one to two housings, which give 32 if they run A to T without I, O, Q and S | none; in CMSPEC91's photograph of a running machine no light shows off the 32-row grid | Inference | §25 f. 13, 18 | §11.4 |
| Column pitch, one card slot: about 20 mm | HUDSONPH 32907926133 (the metric tape along the slots, 19.9 mm) | for: every image's ratio of horizontal to vertical pitch, 1.44 to 1.8, where 25.4 mm would need 2.0; against: HUDSON (1 inch), a later account (note 9) | Conflicting | §25 f. 14 | §11.4, App. A |
| The front shows the faces of the four front subcubes and the back those of the four rear ones, 512 lights to a face; a 16K or 32K machine has dark subcubes in the shared enclosure; the CM-200 has the same cabinet and lights | derived from the counts and panels above, CMSPEC91 p. 2 (one enclosure for 16K to 64K) and the CM-200 image's display microcode (ARC611 `microcode-cm200/paris-ucode.cs`) | none | Inference | §25 f. 13, 16 | §11.4 |
| The CM-2a, a single cube, is the enclosure of 26 x 26 x 43 in that CMSPEC91 gives for 4K and 8K systems, with 256 or 512 lights | derived from THIELWEB (a single cube), CMSPEC91 p. 2, which names no model, and TS90 p. 12 (the CM-2a has 4K or 8K processors) | none | Inference | §25 f. 16 | §11.4, App. A |
| Light m shows physical processors 16m to 16m + 15, which are chip m in chip-select order: within a sequencer's chip-select space bits 8:5 pick the board, read as the slot CMb, and bits 4:0 the chip on it, and the chip-number bits above 8 pick the subcube | derived from PARIS60 p. 307; the self-address layout (manual §7.1, §16.4), with which the random pattern's choice of processor 0 agrees (tape 2 `hodgepodge.lisp`); the chip-select lines (SEQSCH sheet 36); and THIEL94 p. 15 (nine dimensions to a subcube) | none; the 1991 fault-finding code, which marks board b by writing chips 32b to 32b + 31, agrees on bits 4:0 (section 4.4, note 9) | Inference | §25 f. 15 | §11.4; Q27 |
| The order of the chips along a strip; which backplane fills which subcube; whether the rear faces are mirrored; how ganged sections number their chips, and so which light shows which chip in a machine of more than one section | - | none; no assembly drawing was found | Unknown | §25 f. 15 | §11.4; Q27 |
| How the CM-2a arranges its lights; whether some subcubes' sequencer slots are empty, since TR88 puts a sequencer board in every subcube while a 64K machine has four sequencers (TS87 p. 30) | - | none | Unknown | §25 f. 16 | §11.4 |
| Each light is simply on or off | derived from the latch on the board, which holds one bit for each light (section 11.2) | none; the LED part, its current and its brightness are unknown | Inference | §25 f. 17 | §11.4 |
| The cabinet is black | THIEL94 p. 15 | photographs: THIELPH, MIMMSPH, CHMPH -02 and others; also: ZKM's "matte-black", not a witness (note 10) | Corroborated | §53 f. 1 | §11.4 |
| The cabinet's form: the eight subcubes stand apart, with a recessed band of thin plates over perforated metal between the levels, vertical fins head-on and a zigzag from aside, recessed channels of slats over perforated segments between the columns stopping about 0.09 m below the tops, square-grid gratings on the tops, a perforated set-back plinth and no lettering on the doors; each door is a slab that slides aside, its outer face a large dark translucent window, dark red from inside; the front channel's upper level holds a panel headed "Status", with a 2 x 2 block of tiles marked α, δ, β and γ, a blank plate and a 2 x 2 block of rotary switches with lamps, and below it a square push button | photographs of several machines: THIELPH, THIELBW, SGIPH, CHMPH -02, MIMMSPH, ICMPH, HUDSONPH 33337090920, 33565162382; CM1PH, a CM-1's, for the close-up details | none of another kind; each detail CM1PH adds is confirmed on a CM-2 photograph except the panel's heading and letters, the switches' lamps, the button's bezel and marking and the plates' slant, inferences; the CM-1's panel sits about 0.03 m lower (conflicting); MOMA's "plexiglass" is second-hand (note 10) | Single source | §53 f. 1, 8; §60 f. 1, 3 to 5, 8 | §11.4 |
| On the CM-2 and the CM-1 each door's glass runs edge to edge in a bezel of about 1/32 to 1/16 inch, with no fixture on its front; round locks sit on the door's side face toward the channel, and the channel's grilles lie about an inch behind the glass; whether there is a latch slot is unknown | the project owner's account (CM2ACC) | against: research survey §60 finding 7's readings of MIMMSPH, ICMPH, HUDSONPH 33337090920 and CM1PH 2711 as a frame with a wide stile holding the lock and a latch slot on the door's front; the manual adopts the owner's account; *inference:* those photographs fit locks on the side faces seen at an angle | Conflicting | §60 f. 7, 16 | §11.4 |
| The doors' windows have a satin, frosted-looking face, showing the room's lamps only as broad soft glows while the edges show crisp highlights, on the CM-2 and the CM-1 alike; their material is unknown | photographs: ICMPH, MIMMSPH, HUDSONPH 33337090920, SGIPH IHBKZJy; CM1PH; the project owner's observation of the CM-1 (CM1OBS) | none against; for the material, MOMA's "plexiglass", second-hand (note 10), which a satin sheet would fit, the record not saying it is clear or glossy; THIEL94 p. 15 names none | Single source | §60 f. 10, 11 | §11.4 |
| On the CM-1, each switch of the Status panel has a red lamp above its knob, which shows that the switch has turned its quarter of the machine on | the project owner's account (CM1ACC); CM1PH 2706 for the lamp | none of another kind | Single source | §60 f. 15 | §11.4 |
| The CM-2's switches carry the same lamps | derived from THIELPH, where the four lower of eight places of a red point lie at the switches by their places and are lit | none; no CM-2 photograph resolves a switch lamp | Inference | §60 f. 15 | §11.4 |
| A lamp behind each tile of the Status panel lights while its sequencer is active, unseen while dark; the letters α to δ name sequencers 0 to 3 in the alphabet's order | derived from the project owner's suggestion (CM1ACC), CM1PH 2705, where the unpowered CM-1's tiles show no lamp, and THIELPH, where three of the four upper points, on the tiles, are lit | none; no source states what a tile shows or which sequencer a letter names | Inference | §60 f. 15 | §11.4 |
| With the doors shut an unlit LED does not show, and a lit one shows as a soft red spot about one housing pitch across whose halo merges with its neighbours' along a strip; the spots' centres are saturated red in THIELPH and MIMMSPH, pinkish red in ICMPH and white in none; the lenses are round, domed and diffused | THIELPH, MIMMSPH, ICMPH, SGIPH VAHWDvV; CHMPH -03 for the lenses | none of another kind; each photograph's exposure is unknown (note 10) | Single source | §53 f. 6, 7 | §11.4 |
| The lens is about 3 mm across; the plinth about 0.13 m tall and set back about 0.1 m, the band between the levels about 0.11 m and the channel between the columns about 0.12 m wide, the doors about 0.65 by 0.67 m; the lights' grid sits about 0.055 m off each door's centre toward the channel | estimates measured on CHMPH -03, MIMMSPH, THIELPH and THIELBW, with the housing pitch and the enclosure's 56 and 62 inches as scales (note 10) | none | Inference | §53 f. 2-4 | §11.4, App. A |
| The lights' row pitch: 0.5 in between housings | HUDSON; HUDSONPH 33337079670 (a tape on a board) | against: about 13.6 mm, from the grid's height on photographs of lit doors, THIELPH and MIMMSPH (estimates; MIMMSPH's machine may carry replacement panels); the manual adopts the tape's pitch | Conflicting | §53 f. 4 | §11.4, App. A |
| The cabinet's width and depth: CMSPEC91's 56 in against MoMA's 58 and 57 in | CMSPEC91 p. 2 | against: MOMA, second-hand, which may include the doors | Conflicting | §53 | §11.4, App. A |
| The DataVault is a curved cabinet about three quarters of the CM-2's height, with flat ends, its concave face tiled three rows high, on a set-back plinth | TS90 p. vii, Fig. 11 p. 98; THIELPH; MIMMSPH | none | Single source | §53 f. 5 | §11.2 |
| The DataVault's height and the colour of its tiles | estimates measured on THIELPH, 1.13 m, light grey tiles | against: MIMMSPH, 1.19 m, near-black tiles; THIELPH's light tiles may be the studio light reflected (inference); the manual gives both | Conflicting | §53 f. 5 | §11.2, App. A |
| The sequencer board's LED, U379, lights while the jumper that disables matrix refresh is fitted | derived from SEQSCH sheet 20 (the LED is wired from the supply through a resistor to the node that the jumper grounds) | none | Inference | §25 f. 18 | §11.4 |
| What a strip's LEDs beyond its 32 chip lights show; whether they are the processor boards' error LEDs, which cold boot clears with each board's bus-parity status; where those error LEDs, and U379, sit | - | none; a lead, not a finding: 11 is the number of the board status register's bits other than bit 7 (section 4.4) | Unknown | §25 f. 18 | §11.4; Q27 |

Note 8. TR88, TS87, TS90, PARIS60, THIEL94, THIELWEB and CMSPEC91's
text are TMC statements, one witness. The photographs are observations
of the hardware: they give 32 rows to each panel column and one column
to a processor board, which with TR88's 32 chips to a board makes the
strip row Corroborated. That each light shows a particular chip, and
the front-and-back placement, rest on TMC's statements and the
Inference rows. HUDSONPH shows one surviving machine, and its slot
labels are read from the photographs.

Note 9. HUDSON's 1 inch is not a measurement of an original [survey
§25 f. 14]. The manual records the disagreement as *Conflicting* and
adopts about 20 mm as an *inference* (§11.4, App. A).

Note 10. The photographs of the cabinet's look show several machines,
but they are one kind of witness, observations of the hardware, so a
fact only they show is Single source; SGIPH `WTWcUer` and THIELBW are
one picture and count once; THIEL94's "black" is a TMC
statement, a second kind, which makes that row Corroborated. ZKM and
MOMA describe their own machines in a museum's words; MOMA's text is a
search engine's quote of a page that refused the download. The estimates
are lengths measured on photographs with a known length as the scale,
which the manual labels *estimate*; the map counts them as Inference.
No photograph of a CM-2 in a machine room of its time was found; one
modern photograph shows an opened machine on a raised floor (SGIPH
a2yFC0S), which says nothing about the machine itself.

**Where cm2 depends on it.**

- **The I/O system.** cm2 models it on every machine, with no board
  (`io none`, the default) or one framebuffer (design.md §9.4, decision
  D33). design-array.md's `io-pin-released` (a LOADA latches 0 from a
  line no board drives) rests on the Unknown row of section 11.1, and
  the framebuffer's readings, labelled in design-framebuffer.md §5.8,
  rest on the rows of section 11.1 and on the Unknown row of section 4.4
  for the tag of an I/O register read.
- **The LED-CS pin.** design-array.md's `status-cs-sense` rests on
  BETA's naming of the status field after the chip-select pin (note 2).
- **The lights' state.** The lights are observation-only state, which no
  sense output, register, cost or stop reads (design.md §1.2), so no
  result of a run rests on sections 11.2 to 11.4. design-panel.md models
  each light as a latch that its section's strobe loads, which rests on
  the pin, strobe and hold rows, on the pin-to-light, board-latch and
  capture Inferences and on the rule for which value lights a light. It
  labels each reading it takes in its §5.2 rather than registering it,
  because the lights are observation-only.
- **What the lights show.** cm2 runs TMC's microcode, so the display
  and its modes follow from the Direct rows of section 11.3 without a
  model of their own, and the display's speed in modeled time follows
  from the cost model (section 9). Whether the display's counted wait
  holds the machine busy is a question for `design-sequencer.md`
  (design-panel.md §6.7).
- **The picture.** The front-panel view's cabinet rests on the cabinet,
  panel, strip, housing and vertical-pitch rows, the housing-layout
  Inference, the column-pitch conflict and the chip-to-light Inference;
  the placement Unknowns are the layout's parameters, shown as unknown
  on the page (design-panel.md §1.6, §5.6). Its exterior, the lights'
  look and the DataVault rest on the appearance rows and the estimates,
  labelled readings of design-panel.md §5.2 (D6 to D8); its machine room
  rests on none of them and is a display choice. Its §16.1 rates the
  capture reading medium, another strip geometry low and wrong placement
  high, each affecting the picture only (section 15, point 28).

## 12. The microcode layer

The layer between the front end's calls and the microword: the
macroinstructions that cross the FIFO, IMPs, CMIS, and the surviving
images and tools,
[manual §12](cm2-manual.md#12-macroinstructions-and-the-fifo-protocol)
to [§15](cm2-manual.md#15-microcode-images-and-tools). Most rows are
facts about TMC's software and files, so most are Direct. Where the
images came from, and how TMC's own tools rebuild them, is told in
[microcode provenance](microcode-provenance.md); the rows here point to
it and do not repeat it. Dispatch through the table is in section 8.4.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Every command reaches the sequencer through its input FIFO as 32-bit words | OS88 p. 4; IMP p. 6 | SEQSCH sheet 1 (a 32-bit input FIFO); also: ARC611 `include/impctl.h` (the host primitives move one word) | Corroborated | §2.6, §2.7; §14 | §12.1 |
| Every answer returns through the sequencer's output FIFO as 32-bit words | OS88 p. 4; IMP p. 6 | none; the drawing gives the input FIFO's width, not the output FIFO's; also: ARC611 `include/impctl.h` | Single source | §2.6, §2.7 | §12.1 |
| A macroinstruction's first FIFO word carries the 12-bit dispatch code in bits 31:20 and the first argument in bits 19:0; later words take four fixed shapes | ARC611 `etc.sun4/coldboot-paris` (static analysis) | the image's dispatch path reads the code from bits 31:20; also: the host stubs and their generator (tape 2 `make-lisp-macrocode-function.lisp`; tape 1 `vmefebi-code.lisp`) (note 1) | Direct | §13; §16 f. 47; §22 f. 1 | §12.1, App. E; comp. §7 |
| IF-TO-OF-FOREVER, reached by host trap 6 or by its own dispatch code, copies each input-FIFO word unchanged to the output FIFO and pops it, forever, without testing for room in the output FIFO | tape 2 `paris/hardware/common/f6101/common-ucode-uc.lisp` | the decoded words at its addresses and at vector 6, the same in both layouts of both images; TMC's Lisp error analysis reads the input FIFO back through it without a reset (tape 2 `hardware/error/f6101/fifo-handlers.lisp`), and the loader's C handler traps to it after a reset pulse (ARC611 `etc.sun4/coldboot-paris`, static analysis) (note 10) | Direct | §13; §28 f. 3 | §10.3; comp. §4.5, §4.7 |
| The trap table: one line per error site (routine, primary and alternate address, message index); an error site forces a trap and the host looks up the saved micro-address | tape 2 `write-microcode.lisp`, `gen-c-error-interpreter.lisp`, `cm-link.lisp`, `software-error.lisp` | none (note 2) | Direct | §16 f. 40; §18.2 | §12.3, §15.3 |
| An IMP is a list of macroinstruction calls in scratch RAM, run by a microcode executor and downloaded on demand by the host library from ASCII libraries, which give each IMP's machine type, microcode version and symbolic steps in the stored, skewed order | ARC611 `include/impctl.h` (loader, read-back, the machine-type and version check); `microcode-cm2/utils.ilb`, `shuffle.ilb` | none; also: IMP pp. 5-6, 8, RN611 p. 30 (note 3) | Direct | §2.6; §3.3 | §13.1, §13.6 |
| In 6.1.04 cold boot puts boot values at scratch addresses 0-954, IMP code from 1,083 and the IMP stack in the top 284 words | ARC611 `etc.sun4/coldboot-paris` (static analysis); `include/impctl.h` (the load map) | none (note 3) | Direct | §22 f. 9-10 | §13.4, §16.4 |
| Stored IMP steps are skewed, step N's arguments following step N + 1's entry, and some steps use the arg1-counter form | IMP pp. 21-22 | the shipped libraries hold the skewed form (ARC611 `microcode-cm2/shuffle.ilb`, `math-library.ilb`, `utils.ilb`); the executor's source loads the next step's entry in the word that calls the current step (tape 2 `imps/f6102/executor.lisp`), and the decoded executor words have the same fields (note 4) | Direct | §2.6; §28 f. 6 | §13.2, §13.6 |
| More than half of the IMP and CMIS routines end with the IMP layer's fast return, one word that loads the next step's entry into the dispatch register and jumps through it to the step loaded before | tape 2 `imps/f6102/ucmacros.lisp` | the 6.1.04 image has 2,206 such closing words in the primary layout and 2,467 in the alternate, all in IMP-* and CMIS-* routines with an inline entry and no dispatch code; with 25 variants, 2,149 of the primary's 3,571 IMP and CMIS routines and 2,406 of the alternate's 4,419 end this way | Direct | §71 f. 2-3 | §13.2; comp. §4.3 |
| Steps chained by fast returns keep the executor's return address on the sequencer stack, so every IMP step is entered by one transfer through the dispatch register, the executor's call or the previous step's closing jump | derived from the source's executor and fast return and the sequencer's call and jump [IDT410] | none; no run shows it | Inference | §71 f. 3, 5 | §13.2 |
| A Paris call sends none, one or several macroinstructions: following direct calls, of the 6.1.1 C library's 1,285 entry points 117 can send none, 324 at most one routine besides VP set-up loads (288 an operation routine after a set-up load the library skips when its cache matches, 33 an operation routine alone, 3 only set-up loads) and 844 several, and 30 of the first two groups reach an indirect jump or call the analysis does not follow; with WTL3164s the traced `CM_f_add_2_1L`, in single or double precision, sends one EXECUTE-IMP of a `paris-float-arithmetic` IMP, and 402 entry points can reach EXECUTE-IMP; the usual processor read is the SPRINT routine on every machine | ARC611 `lib.sun4/libparis2-6104.a` (static analysis) | the Lisp Paris has one stub per routine and the same set-up cache (tape 2 `*-entrypoints.lisp`, `paris/hardware/mechanisms/f6101/new-vp.lisp`); `libparis.so.6104.0` defines the same entry points | Direct | §34 f. 3; §71 f. 6-11 | §12.5 |
| `paris-64-ucode.s` holds, for each of the 4,392 routines whose properties word marks them callable inline from an IMP and that the WTL3164 layout holds, the routine's inline entry in that layout; the CM Fortran run time links it and refers to the constants from its data, and the Paris libraries do not | ARC611 `microcode-cm2/paris-64-ucode.s` against `paris-ucode.mis` (measured) | the run time's own copy has the same values, and the CM-200 run time agrees with the CM-200 file (ARC611 `lib.sun4/libcmrts-1.1-CM2-6104.a`, `libcmrts-1.1-CM200-6104.a`) | Direct | §71 f. 12 | §12.1, §15.1 |
| VP looping keeps two flag strides, one for the context flag and one shared by the other three flags | tape 2 `paris/hardware/mechanisms/f6101/new-vp-uc.lisp`, `new-vp.lisp` | none; IMP pp. 8, 21, of September 1989, give one stride per flag (note 5) | Direct | - | §13.3 |
| CMIS is a set of IMP macroinstructions that drive the chips, SPRINT, the FPU and the cube wires directly | tape 2 `cmis/uc/f6101/` sources, inline-only in the symbol file | none; also: CMIS pp. 7, 13, IMP p. 6, P818 col. 24 (PEAC compiles to CMIS calls) | Direct | §2.6 | §14.1 |
| No CMIS routine has a dispatch code, so the front end reaches one only as a step of an IMP it loads with IMP-LOAD-SRAM-INTERNAL and runs with EXECUTE-IMP, setting registers with IMP-RECEIVE-* | ARC611 `microcode-cm2/paris-ucode.mis` (all 2,697 CMIS entries without a code); tape 2 `imps/f6102/interface-ucode.lisp`, `mi-io.lisp`, `executor.lisp` | TMC's host software runs its slice write the same way, as an IMP whose steps receive the arguments from the FIFO (tape 2 `imps/f6102/memory-accessor-imps.lisp`, `memory-accessors.lisp`; the IMP shipped in ARC611 `microcode-cm2/fpu-utility-imps.ilb`) | Direct | §28 f. 4 | §13.5, §14.1 |
| An IMP step word is the routine's inline entry for the layout loaded, and the entries differ between builds (every CMIS routine present in a layout 3 words apart between the 6.1.04 image and the tape 2 build) and, for 572 CMIS-FPU-* routines, between the layouts of one image | ARC611 and tape 2 `paris-ucode.mis` (measured) | none; also: tape 2 `imps/f6102/impass.lisp` (names resolve to inline entries) | Direct | §28 f. 4 | §13.5, §14.1; comp. §7 |
| The dispatch cycle writes each front-end macroinstruction's 20-bit argument, masked with register 40, into register 1, which is %A1; so a value set by a separate IMP-RECEIVE-%A1 before EXECUTE-IMP is lost, while an IMP step may receive %A1 | the decoded dispatch cycle (comp. §4.4); the decoded IMP-RECEIVE-%A1 routine | none; also: shipped IMPs receive %A1 as a step (ARC611 `microcode-cm2/shuffle.ilb`); IMP p. 8, of 1989, says running an IMP destroys only %A1, which fits (manual §13.5, an inference) | Direct | §13; §28 f. 4 | §13.5; comp. §4.4 |
| The 1991 microcode assigns %C1-%C4 to %R17-%R20 and %P1-%P4 to %R21-%R24, and adds %N1-%N3, %P5-%P12, %FLAG-INC and %IO-REG; the other names it keeps sit where the 1989 table puts them | the decoded IMP-RECEIVE routines of the 6.1.04 image, both layouts (ARC611 `microcode-cm2/paris-ucode.cs`, `paris-ucode.mis`) | tape 2 `imps/f6102/uc-accessors.lisp`, the host's register list, the same numbers except %IO-REG, which it lacks; also: IMP pp. 8, 21, of September 1989, give other numbers for the moved registers, describing an earlier microcode (note 11) | Direct | §28 f. 5 | §13.3 |
| Which registers Paris calls preserve under the 1991 assignment | IMP pp. 16, 22-23 give the 1989 rule | none; the 1989 rule's preserved %P1, %P2, %C1 and %C2 lie inside its clobbered range in 1991 (note 11) | Unknown | §28 f. 5 | §13.3 |
| `paris-ucode.cs` has three little-endian parts: a pool of 128-bit microwords with odd parity, and two 65,536-entry address maps, the primary for the WTL3132 build and the alternate for the WTL3164 build; the loader downloads the alternate when it finds WTL3164s | ARC611 `microcode-cm2/paris-ucode.cs` (measured); tape 2 `write-microcode.lisp`, `cs.lisp` | TMC's tools rebuild it byte for byte under QEMU, both layouts from one field table; also: the loader (`coldboot-paris`, static analysis) reads it the same way (note 6) | Direct, run | §6; §13; §16 f. 39; §18.2-§18.4; §22 f. 8 | §10.3, §15.2; comp. §5 |
| `paris-ucode.mis` has one line per routine: a name and ten numbers (properties, dispatch code, four addresses per layout); the properties word's bits mark counted-argument fields, inline count, register-callable, IMP-inline, skip end-of-call and prepipe | tape 2 `write-microcode.lisp` (the writer); `minimum-assembler.lisp`, `imps/f6102/impass.lisp` (the properties) | TMC's tools reproduce the file; in the image the dispatch-table targets equal the first-address columns (note 7) | Direct, run | §13; §16 f. 39, 48; §18.2; §21 f. 10 | §15.3; comp. §7 |
| Older routines have an entry that pops the FIFO and an entry after the pops; newer ones have only inline entries, which dispatch cannot reach | the symbol file's columns for both entries, defined by tape 2 `write-microcode.lisp` | none; also: IMP p. 16; CMIS routines carry no dispatch code | Direct | §15 obs. 18; §16 f. 39 | §12.2, §15.3; comp. §7 |
| The three shipped CM-2 control stores come from the tape 2 sources, six compiled WTL3164 files and the 6.1.1 or 6.1.2 patch sets, and nothing else; ARC611's image and the tape 2 build agree on cold boot's routines apart from a three-address relocation | TMC's assembler run under QEMU: byte-exact rebuilds | none; also: the tape 1 build description and the patch file sets name the same inputs (note 8) | Direct, run | §18.1-§18.3; §22 f. 11 | §15.4, §15.5 |
| Slicewise CM Fortran loads generated CMIS microcode into sequencer memory at run time, and may evict old code in least-recently-used order | P818 col. 24 | none; UG61 p. 82 confirms only that slicewise CM Fortran does not go through Paris (note 9) | Single source | §2.6 | §14.1, §15.5, §20 |

Note 1. The C stubs of `coldboot-paris` and the Lisp stubs are
plausibly generated from the same entry-point definitions, so they are
one artifact; the four shapes rest on the host side alone.

Note 2. TMC's tools reproduce the shipped `trap-table.traps` apart
from its date line [survey §18.2], which ties the file to the writer
but gives no second account of what its columns mean. No record checks
that each listed address holds a word that forces a trap.

Note 3. The IMP manual's scratch-RAM table (version 5.2, 1989) places
IMPs and the control stack elsewhere and prints an upper bound above a
16K-word memory (IMP pp. 21, 23). *Inference* (manual §13.6): the
host library resolves step names against the loaded microcode when it
downloads an IMP; the skew is already in the files. How it chooses
between the two layouts' entries is unknown.

Note 4. The IMP manual, the libraries and the executor are all TMC's;
the libraries and the executor are the software itself, so the row is
Direct. That the executor's call goes to the step loaded in the word
before, not the one loaded in the same word, is the source's comment
(manual §13.2); no measurement shows it.

Note 5. Change-log entries of December 1989 in the 1991 sources
record the removal of the separate carry, test and overflow strides
(manual §13.3, *Note*); no research record checks them.

Note 6. That the upper range where the two maps differ holds the
routines the two builds place differently is the manual's
*inference* (§15.2).

Note 7. 668 of the 1,069 coded routines carry property 0x2000; TMC's
later macro layer writes 0x10000 for 663 of them, with identical words,
and the other five are the WTL3164 routines, whose source does not
survive [survey §18.2]. Its meaning is open [survey §16 f. 48];
*inference* (manual §15.3): 0x2000 is the default of the older macro
layer the files were first compiled with. Bit 18 marks exactly the stubs
whose last words cold boot writes itself [survey §22 f. 1].

Note 8. [Microcode provenance](microcode-provenance.md) tells this as
one story: the archives (§3), the pieces (§4), the accounting of every
changed word by patch (§6) and what is missing (§7). The WTL3164
functions file survives only compiled, and the CM-200 image is not
rebuilt.

Note 9. P818 says "sequencer memory" and does not say whether that is
the control store or scratch RAM. Manual §14.1 infers an IMP of CMIS
steps in scratch RAM, because the front end reaches CMIS routines only
through IMPs and RN611 p. 30 has the CM Fortran run-time system run
IMPs as Paris does.

Note 10. The analyzers take trap 6 on the error-report path, which
normal operation does not take (section 8.5, note 25). The C handler's
reset pulse empties both FIFOs before it reads them (manual §10.3)
[survey §31 f. 1]. TMC's 1991 diagnostics expect one word pushed to a
full output FIFO to be kept (comp. §2.10), so a test that keeps more
than 513 words outstanding goes beyond what the sources show.

Note 11. The register numbers are read from the image, the software
itself, so the row is Direct even though the IMP manual gives other
numbers for an earlier microcode; the two describe different versions
and do not conflict. The host list in `uc-accessors.lisp` is a second
artifact of the same build, not an independent witness of the machine.

**Where cm2 depends on it.** design.md §8.3 makes the loaded microcode
the only sequencer, so the IMP, CMIS and Paris rows bind cm2 only
through the files it parses and the protocol its tools speak.

- **Parsers.** The Direct, run rows carry the image and symbol-file
  parsers (design-microword.md §5.7, §6.6-§6.7), the layout rule
  (§6.8) and the native API's calls by name through the symbol file
  (design.md §9.3). The trap-table parser and the IMP-library parser
  each rest on one artifact for their format (design.md §3).
- **IMP downloads.** Any IMP download cm2 makes itself rests on the
  skewed library format (Direct), on the inferred name resolution,
  and on taking step words from the loaded image's symbol file for the
  layout loaded; Stage 3's CMIS test is such a download.
- **Run-time loading.** CMIS code loaded at run time, if it writes the
  control store, bears on design.md §8.2's single write path and on
  design-microword.md §16.3 question 1.

## 13. System software

CMOST, the driver, attaching and booting
([manual §16](cm2-manual.md#16-the-front-end-operating-environment)),
timesharing ([§17](cm2-manual.md#17-timesharing)), diagnostics
([§18](cm2-manual.md#18-diagnostics)) and the argument layouts of
[Appendix E](cm2-manual.md#appendix-e-argument-layouts-of-the-cold-boot-macroinstructions).
Here the evidence is mostly TMC's own software, so most rows are Direct:
what a program does is read from the program, by static analysis of the
binary or from its source, and a run of it under QEMU [survey §10, §11]
is a second method applied to the same program. cm2 runs this software
rather than reimplementing it (design.md §10.1), so these rows are
requirements on the machine model and the expectations cm2's conformance
runs check. Paris ([manual §19](cm2-manual.md#19-paris)) is not mapped:
cm2 implements no Paris operation (design.md §8.3), and the one Paris
fact that bears on a model, single-precision divide on WTL3132 nodes, is
in section 6.

### 13.1 The driver, attach and configuration

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| The 6.1 driver kit changes the kernel beyond the driver: a `conf.c` with the driver's entry points, and a replacement `kern_exit.o` whose symbols name the driver's accounting wrapper, `ACCT`, in place of the kernel's `acct` | ARC611 `sys/sun4-4.1.1/`, `sys/sun4-4.1.2/`, `sys/cm_acct.c`; the two `kern_exit.o` symbol tables | none; OS88 pp. 1, 4 describes the 1988 design, in which the driver is the only change; also: tape 1 `installation-guide.txt` (the same change by hand) (note 1) | Direct | §7; §9 | §16.1 |
| Attach: `cmattach` connects an indirect device to a FEBI by ioctl, sets up the Nexus and runs `coldboot-paris`; the program then maps the registers, so a CM instruction is a plain store | ARC611 `sys/cm.c`, `sys/cmioctl.h`; `bin.sun4/cmattach` (strings) | observed under QEMU: `MAKEDEV.cm` makes the devices, a program opens and maps `cmx0`, and the attach writes the Nexus status register, reads it back and runs `coldboot-paris`; also: OS88 p. 6, TS87 p. 30 (note 2) | Direct, run | §2.7; §10; §11 | §10.1, §16.2, §16.3 |
| Mapping rules: a shared mapping needs exclusive access; a private one needs microcode 6100 or later; without exclusive access only offsets from 0x4000 may be writable; a pending CM error maps substitute pages | ARC611 `sys/cm.c` | none (note 3) | Direct | - | §16.2 |
| The driver's timer samples every interface 100 times a second: the CSR for HBUS dirty, which it counts as a tick of input-FIFO use, and UCSR0 away from idle while accounting runs; about every 1.28 s it writes the latched bits and reads the Nexus status of every unit | ARC611 `sys/cm.c`, `include/cmacct.h` | observed under QEMU: a CSR read about every 10 ms, and the 1.28 s writes and reads (note 4) | Direct, run | §11; §16 f. 23; §26 f. 9 | §10.2, §16.5 |
| At boot, and at each later reset, a FEBI whose latched error bits stay set after the driver's clearing write is treated as powered off or disconnected, and the timer skips it | ARC611 `sys/cm.c` (`cmattach`, `cmreset`, `cm_read_nexstat`) | observed under QEMU with a peer whose CSR read back the ones written to it | Direct, run | §11 | §16.2 |
| A FEBI that goes disconnected during a session leaves SunOS running, through the same path | derived from ARC611 `sys/cm.c` and the boot-time run | none; the idle timer reads the CSR with plain loads, and RN611 p. 13 avoids VME timeouts on a 4/600 (note 5) | Inference | §11 | - |
| TMC's restrictions in 6.1.2: UNIX crashes when any FEBI position is left empty (the bug's title names the case of no FEBI 0); cold boot can fail when several run at once through FEBIs of one Sun cabled to one CM, on a Sun 4/600-series front end with two VBIs (a Nexus locking problem, by the bug's title), and on a CM-2 with two interfaces and two or more sequencers; the last ends in an HBUS timeout, and the first may | BUG612 TMCaa01658, TMCaa01659, TMCaa01724, TMCaa01725 | none; the driver and the cold-boot program were not read for the causes | Single source | §37 f. 8 | §16.2, §16.3 |
| Two configuration files: the CM configuration file, `configuration.lisp`, compiled by `cm-update-config`, gives the clock, bus speed code, sequencers, front ends, FPU type and memory size; the base system configuration, which the installer writes, names the CM-2 and CM-200 microcode directories, the cold-boot program and the CM configuration file | tape 1 `configuration/sample-configuration.lisp`, `install/install-cm-bss` | run under QEMU: the installer writes the base system configuration, and a file written from the sample lets `cmlist` and `cmattach` find the machine; also: RN611 pp. 12-13, `coldboot-paris`'s strings, and the programs' code (next row) (note 6) | Direct, run | §11; §35 | §9.1, §16.4, §16.6 |
| The two files' formats as the 6.1.04 programs read them: the base configuration's `KEY = value` lines, its lookup path and the keys each program reads; the compiler's Lisp subset, the first `setq` of `*world-configuration*`, the descriptor and property keys with their codes and defaults, host specifications that must give the FEBI number at the position of the Nexus host port, `:rev-3-nexus` choosing R0's port-field layout, and what attach, cold boot and `cmpowerup` take from each key | ARC611 `cm-update-config`, `coldboot-paris`, `cmattach`, `cmlist`, `cmpowerup` (static analysis) | TMC's statements: tape 1 `sample-configuration.lisp`, `installation-guide.txt` (IG61 §7, appendix B) and RN611 pp. 12-13 name the same keys and agree in their use, apart from the slips and conflicts of note 6; also: the §11 run, in which a file written from the sample was accepted | Direct | §35 f. 1-16 | §16.6 |
| The configured memory size (`:cm-memory-size-k`) is kept in bits; an attach request for a memory size is matched against it; an exclusive attach copies it into the attachment's shared record, where CM:init takes the program's memory limit, until a completed cold boot writes the probed size there | ARC611 `cm-update-config`, `cmattach`, `coldboot-paris` (static analysis) | none; also: UG61 pp. 40, 91-92, which describe the memory-size requests and `-n` but not what a request is compared with (note 6) | Direct | §29 f. 5-9 | §16.3, §16.4 |
| Choosing the sequencers: with neither `-p` nor `-S`, `cmattach` asks for 512 to 65,536 processors and tries single sequencers only, sequencer 3 first; `-p` takes decimal digits with an optional k, K, m or M, from 1 to 65,536, as a minimum of the number rounded down to a power of two and a maximum of 65,536, and tries aligned sets of one, two and four sequencers, the highest first; `-S` takes 0, 1, 2, 3, 0-1, 2-3 or 0-3; the sequencer count comes from `:sizes` alone; the banner gives the probed count, the model, the set and the microcode version | ARC611 `bin.sun4/cmattach` (static analysis) | none; also: UG61 pp. 41-42 and 233, which give the default, the `-S` sets and `-p`'s values, and call `-p`'s number the processors to attach | Direct | §52 f. 7-9, 13 | §16.3, §16.6 |
| After `cmattach -n` on an exclusive attach, programs run with the configured size as their memory limit; a configured size other than 64K, 256K or 1M bits then reaches the library's error routine in the warm boot's SPRINT set-up, which jumps to the program's handler if the ignore-errors switch is set, stops the program with the default abort routine, and goes on with SPRINT memory code 0 under an abort routine that returns | derived from the attach, CM:init and warm-boot code of ARC611 `cmattach` and `coldboot-paris` | none; no run has shown it | Inference | §29 | §16.3 |
| What the Lisp bands and TMC's diagnostics take from the CM configuration file, among them the keys the C programs never read (`:uccs`, `:physical-size`, `:cm2`, `:dv-list`, `:vmeio-list`, `:hippi-list`), and what uses the stored I/O values | - | none; the sample's comments say diagnostics use some of them, and VMEIO612 p. 3 asks for a VMEIO entry without giving its form (note 6); no public copy of the System Administrator's Guide is known, and the base tape's runtime programs that the 6.1.1 patch does not replace were not searched for the keys | Unknown | §35; §37 | §16.6, §22 Q29 |

Note 1. The kit also holds a configuration entry; cm2 builds the
whole kit into SunOS 4.1.4 [survey §10; design.md §10.3]. That the
replacement `kern_exit.o` calls the wrapper at every exit is the
manual's *inference* (§16.1).

Note 2. The kit configures the FEBI to interrupt at VME level 3
(`sys/cmreg.h`, `sys/cm.config.sun4`); for a 600MP that is an
inference from the sun4 entry (design.md §10.3). The run does not show
OS88's 1988 design, in which a daemon running a Lisp subprocess sets
up the Nexus and the sequencers (manual §16.3).

Note 3. design.md §10.4 follows these rules as manual §16.2 reads
them from `sys/cm.c`: a writable private mapping without exclusive
access must start at the FIFO register, offset 0x4000, or above.

Note 4. The 1.28 s period is the driver's `SLOWTIMER`, every 128th tick
of its 1/100 s timer (`sys/cm.c` lines 2940-2942), and the run shows
the same period. The run shows the CSR cadence, not the UCSR0 sampling,
which rests on the source.

Note 5. design.md §15 decision D20 and design-frontend.md invariant
I10 state this reading; the manual does not.

Note 6. The base tape's installer expects a layout different from the
6104 tree's, and the base tape's own runtime file is damaged: eight of
its members each lost records in its first reading, and seven of them
in all three readings [survey §11, §41, §42]. The paths the
configuration readers build in are `/usr/spool/cm/configuration.bin` and
the base configuration's three directories, `/etc`, `/usr/local/etc` and
`/usr/etc` [survey §35 f. 1, 12]. The format row rests on two artifacts:
`cm-update-config`'s reader, and the configuration library that the
other programs each link, whose copies count once. TMC's documents
corroborate them in what they name. They also disagree with them, or
with each other, in places [survey §35 f. 17]:
- IG61's example spells `:arbiter`, which the compiler does not read;
- the sample lists `:sizes` among the properties;
- the sample gives a narrower bus-ID range than the compiler accepts;
- the CMSS 6.1 software summary has auto-attach off by default, where
  RN611 and the code have it on.

Within the code, `cmpowerup`'s two clock writes disagree for a CM-200
configured `:8-MHz`; that the machine is left at 10 MHz is an
inference (manual §16.6; survey §35 f. 15).

The configured-memory row rests on the attach code that `cmattach`,
`coldboot-paris` and `ts-daemon` each carry; the three copies are one
artifact and count once.

### 13.2 Cold boot

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Cold boot loads the control store, clears memory, and initializes tables and per-processor globals | ARC611 `etc.sun4/coldboot-paris` (static analysis: the download and the memory clears) | none; the QEMU run stops before the first FIFO access (note 7) | Direct | §2.7; §11; §22 f. 2 | §16.4 |
| Steps 3-8 issue the macroinstructions, values and read-backs that manual §16.4 lists: among them the bus-parity clear of boards 0-127, chip sizing by writing and reading back 0x88 on each board's first chip, the hot-board check of status bit 8, and the memory check that reads every chip's ERROR register | ARC611 `etc.sun4/coldboot-paris` (static analysis) | none; also: TMC's Lisp cold boot, which issues mostly the same (note 8) | Direct | §22 f. 9-10, 12 | §5.5, §5.8, §16.4 |
| Each restart rebuilds sequencer register 2, which holds the 1-Mbit code until the reset after the memory probe; error reports stay masked until step 7 | ARC611 `coldboot-paris` (static analysis) | none; the QEMU run shows the first write, 0x250, before it stops; also: the Lisp cold boot, which also probes under the 1M code | Direct | §11; §22 f. 3 | §10.3, §16.4 |
| A restart issues the driver's reset, sets the sequencer up and issues the reset again before its start; its flag bit 0 writes no register and only makes the run-time library stop ignoring CM errors; step 8's dispatch-cycle rewrite clears RUN, rewrites address 13's literal and parity through UCCSA and UCCSD and starts the sequencer with the start's reset pulse alone; the hot-board check reads each attached sequencer's UCSR1 through this host's Nexus read port and R3 through the shadow register, and warns on UCSR1 bits 16-17 and R3 bits 12-14 | ARC611 `coldboot-paris` (static analysis: the decompiled C, the listing, and a disassembly of eight functions) | none; the cold-boot replay of survey §47 performs these steps through the FEBI's registers and completes the table, the store identified as the image with address 13 jumping to 15, which checks the emulator against the reading, not the reading against the machine | Direct | §47 f. 1-9 | §16.4 |
| On a gang, cold boot downloads the control store once, to the write group, and verifies one reply per word; every restart writes the reset pulse to the whole gang, register 2 to each attached sequencer alone, with its number as the ID and the attached partition's size codes, and the error masks to the gang; the scratch-RAM sizing reads each attached sequencer's count with the direct bit and keeps the smallest; the chip and memory probes and the board and memory checks read without the direct bit; the chip-offset search reads nothing back | ARC611 `coldboot-paris` (static analysis: the decompiled C, the listing, and a disassembly of the loader's Nexus routines) | none; no record shows a ganged cold boot | Direct | §47 f. 8; §52 f. 4-6, 10, 11, 13 | §3.3, §10.3, §16.4 |
| Cold boot reads the configured memory size only at the end of a completed boot, after its last HBUS-timeout and FEBI-error checks, and a mismatch with the probe only draws a warning; the memory size it uses before the probe (1M bits) and after it (the probed size) never depends on the configuration | ARC611 `coldboot-paris` (static analysis) | none; also: `ts-daemon`'s copy of the same code, and the base tape's copy of `coldboot-paris`, whose code at that point has the same shape and warning | Direct | §13; §29 f. 1-4 | §10.3, §16.4 |
| Whether the four routines other than cold boot that rebuild sequencer register 2 run in a normal program, and so whether a program started after `cmattach -n` on an exclusive attach could write register 2 from the configured size | - | none; the warm boot does not write register 2 (ARC611 `coldboot-paris`, static analysis) | Unknown | §29 f. 8 | §10.3; Q28 |
| What warm boot issues, which every program run performs | - | none; PARIS60 p. 286 places it inside `CM:init`, and the Paris library holds it (ARC611 `lib.sun4/libparis*`) | Unknown | - | §16.4; Q26 |
| On a 128-board section the chip-sizing search's last probe, at chip select 0x1000, is aimed at matrix board 0's status register: EXECUTE-WRITE issues a LOADI of the data and a STORE, with no test of bit 12, and the read back that follows cannot change LIM, which is 4096 − OFF whatever it answers | ARC611 `coldboot-paris` (static analysis of `__CMI_find_high_chip_address`) | tape 2 `common-ucode-uc.lisp` (EXECUTE-WRITE's source) and the 6.1.04 image's EXECUTE-WRITE words (`cm2-dis`), which agree on the two cycles | Direct | §22 f. 10; §55 f. 1-4 | §16.4 |
| What that LOADI does on the board: nothing (`board-status-loadi`) | derived from tape 2 `common-ucode-interface.lisp` (its matrix-RUG routines write registers 1 and 2 with LOADI and only read register 0; the configuration tools were not searched, and `cmverify` issues LOADIs addressed to register 0 by another path, the next row), cold boot's register 2 without an NVM enable, and chip 0 already holding the probed value | none | Inference | §55 f. 5-7 | §16.4 |
| What the LOADIs that follow `cmverify`'s hot-board check (section 13.4) do on the last board the check read: nothing | derived from the same sources as the row above, which bear on any LOADI at register 0 | none; `cmverify`'s manual page prints a run with the check on a real machine whose later groups all report 0 errors, which would rule out an effect those tests see if that run's LOADIs took the path of survey §56 f. 7; the page cannot show that they did, so the run counts neither as use nor as an observation of these writes | Inference (cm2) | §56 f. 7-9 | `board-status-loadi` |
| The FPU type comes from two tests, a WTL3132 bypass round trip and a WTL3164 mode-register compare, with four outcomes, "mixed" enabling neither FPU; the reload decision follows the CM-200 test and the FPU result, and a CM-200 always downloads twice | ARC611 `coldboot-paris` (static analysis, strings) | none; also: the Lisp cold boot, which reloads on any mismatch (note 9) | Direct | §22 f. 6-8 | §6.3, §10.3, §16.4 |
| The Lisp cold boot issues ROUTER-INIT-CODE as CM-INIT's last call and then resets the sequencer with no wait between | tape 2 `init.lisp` (CM-INIT's last form; its compiled function in `init.sbin4`, whose code both Lisp-booted bands hold), `router-entrypoints.lisp` (the stub returns after its FIFO write) and `boot.lisp` (CM-BOOT's order; UPDATE-BOOT-CONSTANTS, by contrast, drains the FIFO before its restart) | none | Direct | §63 f. 4-5 | §16.4 |
| So the routine's router tables are written only if it ends before the reset | derived from the row above and the reset's effect (manual §10.2: the reset empties both FIFOs; companion §4.8: reset and RUN start the sequencer at address 0, a strong inference from SEQSCH sheet 27) | under cm2, recorded runs of the `starlisp` and `lisp-paris` bands show no sequencer access between the FIFO write and the reset and the routine cut short at it, and every run with a second call works; these observe the programs through the emulator, not the machine | Inference | §63 f. 2-6 | §16.4 |
| `coldboot-paris` makes its restarts before ROUTER-INIT-CODE and queues further macroinstructions behind it | `starlisp-ts`'s access stream recorded under cm2 (survey §61 run F8, replayed) | none | Direct, run | §63 f. 4 | §16.4 |
| The Sun-4 front ends of the time (the 4/330, 4/370 and 4/490 that TMC and NASA Ames used) ended the routine before the reset | derived from their CY7C601s' clock rates (secondary web sources) as a ceiling on a scalar CPU's instruction rate, the host code's instruction count under cm2's front end and the routine's modeled length | none; no front end was measured on this path, and whether a front end as fast as QEMU's SuperSPARC-II model would have hit the race is open | Inference | §63 f. 7 | §16.4 |
| The sense of the CM-200 test: a zero answer means the sequencer has the change | tape 2 `hodgepodge-uc.lisp` (the source comment) | for: the host callers (`hodgepodge.lisp`, `coldboot-paris`), which treat zero as present, and cold boot's warning, which calls such a machine a CM-200 sequencer; against: the routine's documentation string (note 10) | Conflicting | §16 f. 45 | §16.4; comp. §3.12, §8.4 |
| Meanings read from routine and symbol names in cold boot (note 11) | names in `coldboot-paris` and the symbol file | none | Inference | §22 | §16.4 |
| The NEWS x and y address lengths cold boot writes to scratch 946-947 (and less 2 to 949-950) are the exponents of an x and a y limit that two 17-entry tables give for the bits of the processor count: 6 and 7 for 8,192 processors | ARC611 `coldboot-paris` (static analysis: the tables read as data; the decompiled set-up and the instructions after its structure-returning call) | none; a program's own set-up, `_CMI_init_cm_hardware`, derives the same values from the same tables | Direct | §46 f. 1-5 | §16.4 |
| Arguments and areas of cold boot whose effect is not known (note 12) | ARC611 `coldboot-paris` (static analysis) | none | Unknown | §22 | §16.4, App. E |
| Each routine's argument words, field for field | tape 2 `*-entrypoints.lisp` host stubs | none; also: `coldboot-paris` writes the same words (note 13) | Direct | §22 f. 1 | App. E |
| From RESET-2901-REGISTERS in step 3 to the restart that ends step 4, every first argument, and every later word a routine masks, reaches the microcode as 0: RESET-2901-REGISTERS clears register 40, the mask the dispatch cycles AND with each first word, and only the start's setup sequence loads it again; so step 4's slices for addresses 0-11 all land at address 0 and SET-UC-TRAP-ENABLE disables traps | tape 2 `paris/hardware/common/f6101/common-ucode-uc.lisp` (RESET-2901-REGISTERS, MACROINSTRUCTION-DISPATCH-12-20, DIAG-DISPATCH-CYCLE-12-20); ARC611 `coldboot-paris` (static analysis: no restart between the two) | the decoded 6.1.04 image, both layouts: five routines write register 40, the setup sequence, RESET-2901-REGISTERS and three IMP routines (`research/register-uses.rb`); cm2's test `test_reset_2901_clears_argument_mask` on that image and the cold-boot replay of survey §36 show the cleared mask and the slices landing at 0; that the restart reloads the mask rests on the inference `seq-start-at-zero` | Direct | §45 f. 1-5 | §16.4; comp. §4.4, §4.7 |

Note 7. Warm boot keeps memory and the control store, by UG61 p. 71
and TS87 p. 30, a TMC statement (single source); what it issues is
the Unknown row below.

Note 8. The Lisp cold boot on tape 2 and `coldboot-paris` are two TMC
programs for one procedure, and the C plausibly follows the Lisp, so
they are one artifact; survey §22 f. 12 lists their differences. The
bus-parity clear's second pass misses boards unless the section starts
at chip 0; OFF and LIM come out as whole boards. The memory check moves
everything above 0x600 before it reads the ERROR registers (manual
§16.4).

Note 9. After the repeat a dead branch skips the WTL3164 set-up;
whether the set-up made inside the probe survives the repeat is
unknown [survey §22 f. 7; manual §16.4]. What a node without an FPU
answers is in section 6.

Note 10. Cold boot's use shows only that CM-2 sequencers answer
nonzero. That a zero answer means the change needs the inference that
CM-2 sequencers lack it (section 8.2), which rests on the same host
code's warning text, so the use cannot settle the sense.

Note 11. The readings taken from names include: that
ZERO-UC-SCRATCH-ADDRESS zeroes the scratch-address counter; that the
set-context routines set every processor's context flag; the meanings
of the two delivery options at scratch 951-952; that a set
BAD-WIRE-BITS bit marks a dimension's wire as unusable; that the
even/odd bit at 396 tells apart the two chips of a SPRINT node; and
that the bound of the second bus-parity clear and the CM-200 rows of
the reload rule are slips. The bad-wire reading also has the support of
the heart's decision rule, itself an inference: under it a column whose
bit is set sends nothing on its wire (section 7.2).

Note 12. The unknowns include what the load-load-store's route-cycle
flag selects, which half of a constant the microcode takes as high,
what the I/O-system register value 0x8F00 sets, and what the fast-I/O
bits at 464 + i are for.

Note 13. The C stubs and the Lisp stubs are plausibly generated from
the same entry-point definitions, so their agreement confirms the
reading of the binary but counts once. Research survey §45 checks how
the microcode reads one part of them: the first argument, which every
dispatch cycle masks with register 40, and the later words most
routines mask the same way. No record checks the rest field for field.

### 13.3 Timesharing

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Timesharing switches the whole CM between processes under a daemon, the only process that may suspend and resume | ARC611 `sys/cm.c`; `etc.sun4/ts-daemon` | none; also: TS90 p. 25, OS88 pp. 8-10 (the 1988 design) (note 14) | Direct | §2.7 | §17 |
| Suspend and resume go through UCSR0's request bits and the microcode's time-sharing state: drain the output FIFO, loop the input FIFO into the output FIFO, release; the driver saves only the FIFO words | ARC611 `sys/cm.c`; tape 2 `common-ucode-uc.lisp` | none; the register's hardware mapping is in section 8.1 | Direct | §2.7; §16 f. 24, 35 | §17; comp. §2.10 |
| When it switches processes, the daemon saves and restores each process's sequencer registers and chip-select word, scratch RAM, chip flags and flipper settings, through the four 1991 time-sharing routines and its own context routines, and sets the incoming process's bounds from its own records | derived from the names in ARC611 `etc.sun4/ts-daemon` (symbols, debugging information), tape 2 `paris/hardware/common/f6101/time-sharing-uc.lisp`, and the register dump's matching order (`common-ucode-uc.lisp`) | none; no source examined shows the calls (note 15) | Inference | - | §17 |

Note 14. Three further statements each rest on one source: hardware
bounds registers keep users apart (OS88 p. 10); the driver puts saved
output words back by looping them through the FIFO and assumes room
for 500 or 240 input words (`sys/cm.c`); and the daemon's switch
information is accepted from any connected process (*inference* in
the manual). A timeshared process's memory is counted in pages of
1,024 bits (*inference*, manual §17).

Note 15. Whether the sequencer's stack and its other registers, such
as page mode and trap enable, are saved is unknown (manual §17), and so
is what the cold boot that timesharing performs for every program does
to the other processes' state (manual §17).

### 13.4 Diagnostics

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| `cmverify` runs seven test groups and reports the processor count, chip kinds, memory limit, FPU type and a calibrated clock | RN611 pp. 30-31 | none; also: `etc.sun4/cmverify`'s strings, which name the chip kinds, and its calibration routine, read by static analysis | Direct | §1; §54 f. 1 | §18 |
| `cmverify`'s hot-board check (`-H`) reads each attached board's status register and leaves the chip-select register holding the last board's register-0 value; routines that do not load the register, the first of them OCMI::SET-CONTEXT, then issue their LOADIs with that value, until a routine loads the register again. That the board receives them is the REG0 inference (section 4.4) | ARC611 `etc.sun4/cmverify` (static analysis: the check's calls) and the image (`cm2-dis`: OCMI::SET-CONTEXT loads no chip select) | none; also: runs under QEMU at 8,192 and 16,384 processors that trace the register's last loads to status reads of every board in turn and stop at, or record, the LOADIs; runs without the check issue no such LOADI | Direct, run | §56 f. 2-5, 7, 8 | §5.8, §18 |
| Whether `cmverify` uses a board's configuration EEPROM, forced board parity errors or the direct path (CM-RW) | - | none; the image issues CM-RW in 12 words and MATRIX-PARITY-ERROR in 3, and the host reaches the EEPROM through generic READ and LOADI routines (design-array.md §16.1); runs under QEMU of its scratch-RAM and timer-trap groups, and of basic routing up to VP ratio 256 at 8,192 processors and 64 at 16,384, reach none of them | Unknown | §19 f. 4; §56 f. 6 | - |

TMC's diagnostics are also evidence for other sections, mostly as TMC
statements: the tape 2 tests pin the memory address mapping
(section 4.2), the trap behaviour (section 8.5), the router (section
7.2) and the chip's global (section 7.4). The chip kinds `cmverify`
reports are in section 14.

**Where cm2 depends on it.**

- **The front end.** The full-system route builds the whole driver kit
  (design.md §10.2-§10.3), so the kernel changes cost it nothing. The
  user-mode fallback reimplements the devices, ioctls and mapping rules
  from `sys/cm.c` alone (design.md §10.4).
- **The disconnected image.** design.md §15 decision D20,
  design-frontend.md invariant I10 and §6.4, and the first risk of its
  §17.1 rest on the Inference that a disconnected FEBI leaves SunOS
  running; design-frontend.md's scenarios `stop` and `detach` exercise
  it.
- **The image builder.** Its guest-configuration generator
  (design-frontend.md §6.9) rests on the configuration and format rows
  and on research item 2 of its §17.3; what the Lisp side takes from
  the file stays open (point 15).
- **Cold boot.** cm2 runs `coldboot-paris` (design.md §10.1, §12.3), so
  the cold-boot rows are what the machine model must answer correctly.
  The bus-parity clear, the 128-board write and the hot-board check need
  the bounded matrix-board part and `board-status` (design-array.md §7.2
  and three of its §16.1 risks). The register-2 schedule of the
  cold-boot row bears on `memory-address-alias` and design-array.md
  §16.3 question 6; the FPU outcome on the configured FPU type
  (design.md §1.3; manual §22 question 16); the CM-200 test on
  `static-fparg-absent`. Warm boot is unknown, and every program run
  performs it. The Lisp cold boot's unwaited ROUTER-INIT-CODE makes the
  front end's instruction cost decide whether the router's tables are
  written, so the ROUTER-INIT-CODE rows bear on design-frontend.md
  §5.7's labelled instruction time and its §17.1 risk.
- **Timesharing.** cm2 runs the real driver and daemon, so timesharing
  rests on the sequencer's time-sharing register, condition 14 and the
  FIFO loop-back (section 8.1), and on the daemon's saves, an Inference.
- **Diagnostics.** `cmverify` is the broad conformance target
  (design.md §12.3); design-array.md §16.1 rates high the likelihood
  that it uses the configuration EEPROM, forced board parity errors or
  the direct path, on all of which the array stops. With its hot-board
  check it rests on `board-status-loadi` (section 13.2).

## 14. Machine variants and identity

The sources describe several machines and revisions, and a cm2
configuration must name the one it models:
[manual §21](cm2-manual.md#21-variants-and-revisions),
[§2.2](cm2-manual.md#22-sizes) and
[§3.2](cm2-manual.md#32-sequencers-ganging-and-partitions). Several
variant facts are mapped where their subsystem is: the machine sizes and
partitions in section 2, the clock rates in section 9, the rev 4
microcontroller and bit 89 in sections 8.1 and 8.2, SPRINT's transposers
and the FPU kinds in section 6, the memory sizes and MADDR line 18 in
sections 4.1 and 4.2, and the cabinets and lights of the partial
machines, the CM-2a and the CM-200 in section 11.4.

| Fact or behaviour | Primary source | Corroboration | Confidence | Record | Manual |
|---|---|---|---|---|---|
| Later sequencers: the CM-200 has a faster clock and microcode of its own, and a "REV 5" sequencer has 64K words of scratch RAM | RN611 pp. 12, 17; 1991 definitions (`constant.lisp`) | none; ARC611 `microcode-cm200/` holds the CM-200 image, and cold boot reads separate CM-2 and CM-200 microcode directories and accepts 16K or 64K words of scratch RAM (`coldboot-paris`, static analysis); also: RN612 p. 5 (16K words on a rev 4 sequencer, 64K on a rev 5) | Single source | §3.2, §3.3; §22 f. 10; §37 f. 9 | §8.2, §15.1, §16.4, §21, App. A |
| FEBI revisions (the Sun VME FEBI Rev 2, the VAXBI "BIBI" Rev 5, a Symbolics FEBI) and Nexus revisions (rev 2 boards double the refresh overhead and read register 3 destructively; rev 3 boards have the registers of manual §3.3; a single-channel Nexus has a different register 3) | ARC611 `sys/cmreg.h`; TS87 pp. 30-31; IMP p. 19 (refresh); tape 2 `test-rev-3-nexus.lisp`, `test-s-c-nexus.lisp` | none; each property has one source (notes 1, 2) | Single source | §2.5, §2.7; §16 f. 18 | §3.3, §3.4, §10.4, §21 |
| Processor chips come in kinds, the Beta and the Boxer among them, and one machine may mix them | 1991 definitions (`constant.lisp`) | RN611 p. 31 (a recorded run on a machine with "Eunuch and Boxer chips", the Beta and the Boxer in the manual's names); used by the router initialization, which tests each chip's kind (tape 2 `router-uc.lisp`) (note 3) | Corroborated | §2.2; §16 f. 9; §19 f. 14 | §18, §21 |
| A third kind, the Stud | 1991 definitions (`constant.lisp`) | none; the router initialization tests for a Stud, but RN611 p. 31's recorded run has Beta and Boxer chips only (note 4); also: `router-memory.lisp` | Single source | §16 f. 9; §19 f. 14 | §18, §21 |
| A Stud reports serial number 4, one bit per kind | 1991 definitions (`router-memory.lisp`) | for: the router initialization, which tests 1, 2 and 4; against: `constant.lisp`, which documents 3; no record shows that code running on a Stud (note 4) | Conflicting | §16 f. 9; §19 f. 14 | §18, §21 |
| TMC's 6.1 software supports Sun-4 front ends on VME under SunOS 4.1.1 and 4.1.2, the sun4m 4/600 included | the ARC611 and ARC612 driver kits, with kernel files for sun4, sun4c and sun4m | none; also: RN611 pp. 3, 13, TS90 p. 21; S4MPG pp. 1-2 (the 600MP is a sun4m machine) (note 5) | Direct | §2.1; §7; §9; §10 | §3.4, §21 |
| Microcode 6104 ships in CMOST 6.1.1 and 6.1.2 as separate CM-2 and CM-200 images, and the 6.1.1 patch set includes `ucode-timing-patch` | the ARC611 and ARC612 images and patch sets | the rebuild accounts for the words `ucode-timing-patch` changes (note 6) | Direct, run | §3.2; §18.3 | §15.5, §21 |

Note 1. The Sun VME FEBI itself is well attested (section 10). Its
revision number, and the VAXBI and Symbolics boards, rest on one
source each. cm2 models only the Sun VME board.

Note 2. The destructive read on rev 2 comes from a comment in TMC's
Nexus diagnostic, which manual §21 cites as its only source; no
research record states it. The rev 3 and single-channel detection is
in survey §16 f. 18.

Note 3. BETA p. 16 gives the Beta's serial number as 1, bit 0 set,
the number of the chip TMC's software calls "eunuch"
(`router-memory.lisp`, `constant.lisp`; survey §19 f. 14), which the
manual names the Beta (§18). That the Beta kind is the first silicon of
the Beta design, and that Boxer and Stud are the VTI and LSI Logic
parts, is an *inference* [survey §16 f. 9; manual §21]. *Conflict:*
`constant.lisp` also lists the chip versions as `:EUNUCH`, `:STUD` and
`:BETA`, default `:BETA`, so TMC's own `:BETA` keyword names a kind
other than the one the manual calls the Beta, probably the Boxer, and no
code reads it (survey §72; manual §18). The router sizes per kind are in
section 7.2.

Note 4. `constant.lisp`'s 0-3 may be an enumeration index rather than
the one-hot field [survey §19 f. 14]. The router initialization's test
for 4 is TMC code, not use: RN611 p. 31's recorded run has Beta and
Boxer chips only.

Note 5. The driver probed its FEBIs in a SunOS 4.1.4 sun4m kernel under
QEMU [survey §10], which shows the software, not the board. Other front
ends rest on TMC's statements: a VAX on VAXBI on TMC documents and the
VAX version of `sys/cmreg.h`, and a Symbolics 3600 in 1987 on TS87 p. 28
alone. The 600MP is the front end cm2's full-system route models
(design.md §10.3).

Note 6. That the patch fixes CM-200 timing is TMC's statement, in its
comment and in RN611 p. 17 (also UG61 p. 37), a single source.

**Where cm2 depends on it.** design.md §1.3 and §9.4 make each row a
configuration key that must name its variant, and a mismatch fails.
The first machine (a CM-2 at 7 MHz with one sequencer, 8K processors
and no FPU) rests on rows of several levels:

- `model` and `febi`: corroborated rows, except the FEBI's revision
  number (single source); the clock: the single-source rate row
  (section 9);
- `processors` and `sequencers`: the single-source sections row
  (section 2);
- `nexus`: single source; design.md §9.4 supports `rev-3`, whose
  registers manual §3.3 gives and cm2 models, and recognizes and
  rejects `rev-2` and `single-channel`;
- `chip`: `beta`, a placeholder, from the corroborated kinds row;
  `stud` rests on the single-source Stud row, whose serial number is a
  conflict; design-array.md §5.10 reports 4, and its
  §5.4 and §7.7 take the router field widths from the key;
- `memory-bits`: 65,536, a placeholder; the MADDR mapping is inferred
  (section 4.2), and design-array.md §5.5 refuses 262,144 bits;
- `sprint`: `version-1`, a placeholder (section 6), with no value for a
  machine without SPRINT, following the single-source "SPRINT is
  present" row; `fpu none` rests on the unknown answer of a node without
  an FPU (section 6);
- `microcontroller`: `rev-4` only (design-microword.md §7.6), with
  `static-fparg-absent` resting on the inference that CM-2 sequencers
  lack the bit-89 change (section 8.2).

The research track of plan.md lists the three placeholders, memory, chip
kind and SPRINT version. Cold boot probes the memory size and the
SPRINT revision and accepts every answer, so neither decides plan
gate G2b. The configured memory size selects machines at attach, sets
programs' memory limit until a cold boot completes, and draws a warning
at the end of a completed cold boot when it differs from the probe
(sections 13.1 and 13.2). G2b passes only with the strict switch off, because cold
boot rests on `chip-select-decode`, `memory-address-alias` and
`cube-chip-parity` (sections 4.2, 4.4 and 7.1).

`model` accepts only `cm-2`, so the CM-2a and CM-200 rows bind no
configuration.

## 15. The weakest points

These are the facts, below Corroborated, that the emulator's behaviour
rests on, and last those that only its front-panel view rests on. Each
entry gives the likelihood that a design document assigns to cm2's
reading being wrong, or "not rated", names the open question that lists
it, in manual §22 or a design document, or says that none does, and
says what would settle it. The order is a judgement. Points that every
run depends on come first, those a design document rates likely ahead
of unrated ones. Then come points that bear on everything but name no
behaviour in doubt (whether the boards and the chips match their
documents), the low-rated readings, points that only some
configurations reach, and last the front-panel lights, which change no
result. A "find" is material not in hand; a check uses material in
hand, and the table refers to the checks below by number. The open questions themselves are stated
where they are listed; this list is the research agenda the map
implies.

| # | Weak point | Confidence | What rests on it | Likelihood | Open question | What would settle it |
|---:|---|---|---|---|---|---|
| 1 | Whether `cmverify` uses a board's configuration EEPROM, forced board parity errors or the direct path, CM-RW (sections 4.4, 13.4) | Unknown; Single source | the conformance target (design.md §12.3); the array stops on each | high (design-array.md §16.1) | design-array.md §16.3 Q5 | checks 17 and 18 |
| 2 | The router: the heart's decision rule and data paths, inferred from TMC's recorded outputs; the backward parity codes; the parity command's width, CUBE<2:0>; latch deliver and empty-p; the selection table, `xor`, where deliver-p acts on the ejector, the backward cases the switch tests leave out and the combining order; the overwrite survivor; the facts that rest on the 1991 software alone (section 7.2) | Inference; Conflicting; Unknown; Single source | `design-router.md`: every send and get, and the router initialization of cold boot (design.md §7; plan gates G2b, G3) | medium for the reply mapping, the combiner's fold timing and the backward cases; low for the ejector's gate and latch deliver; the backward parity codes bear on no 1991 routine (design-router.md §16.1) | manual §22 Q4; design-router.md §16.3 | check 7; the 1991 send and get run against the model, for the fan-out, the reply mapping and latch deliver (design-router.md §11.5) |
| 3 | What warm boot issues (section 13.2) | Unknown | every program run | not rated | manual §22 Q26 | check 8 |
| 4 | Cycle lengths: the CLK-CNTL table, the write length, refresh cost, gating and interval, the real-time count rate (section 9) | Conflicting; Single source; Unknown | all modeled time (design.md §11.2-§11.3), programs' timers, and the timer calibration of `new-timer.lisp` and `cmverify` | not rated | manual §22 Q24; `design-timing.md` | find: the clock and performance-monitor state-machine programs, which SEQSCH sheets 15 and 20 do not give; check 22 is recorded: `cmverify` reports its timer's real-time count over the front end's elapsed time, rounded to 0.5 MHz, so RN611 p. 31's 7.00 MHz observes the real-time count rate as the front end's clock measured it, ruling out 500 ns whatever the machine's clock [survey §54 f. 1]; check 23 is recorded: TMC's 1991 clock test expects counts that fit the documentation's real-time rate and nine of its tick counts, and allows each refresh two to three counts, 8 to 12 ticks at that rate (both readings inferences) [survey §33 f. 10, 11] |
| 5 | Starting and loading: reset and RUN start at address 0, the UCCSD word order, the wait for the FIFO-ready interrupt, write-one-to-clear (section 10) | Inference; Single source | every boot (design.md §9.1; design-frontend.md I10) | not rated | manual §22 Q25 | find: the trap-instruction PAL equations; a VME FEBI drawing; check 9, since DEF5 p. 19 states the word order for a 112-bit word only |
| 6 | The FEBI's CSR and HSTAT layouts, the FIFO latches' rule, the vector width, the UCSR0 read-back rule, the Nexus R0 read ports and R1-R3 layout and power-up state, the bit-30 command (sections 2, 10) | Single source; Conflicting | the driver at every boot and in its background traffic; the FEBI model (design.md §9.1) | not rated | manual §22 Q6 covers parts | find: a VME FEBI or Nexus drawing |
| 7 | The matrix-board register block and the board status register (section 4.4) | Single source; Conflicting | every cold boot: the bus-parity clear, the hot-board check, chip sizing's write on a 128-board section (design-array.md §7.2, `board-status`); `cmverify`'s hot-board check and the LOADIs it leaves addressed to register 0 (`board-status-loadi`) | medium (design-array.md §16.1) | design-array.md §16.3 Q5; manual §22 Q15 covers only the decode | find: a processor-board drawing; checks 17 and 18 |
| 8 | What a node without an FPU answers to cold boot's probe (section 6) | Unknown | cold boot on the first target machine (design.md §9.4; plan gate G2b) | not rated | manual §22 Q16 | find: SPRINT or processor-board drawings; check 4 |
| 9 | Read-data and error latency, `read-data-timing` and `error-sense-path` (section 8.1) | Unknown; Inference (cm2) | slice reads, cold boot's chip-offset probe, trap and status timing (design-array.md §6.10) | medium (design-array.md §16.1) | design-array.md §16.3 Q5 | find: the RDATA PAL's equations, or a later board drawing that shows RDATA's clock enable; check 3 |
| 10 | How MADDR reaches the DRAM rows: the line table, the board wiring, what each memory ignores, the aliases before the probe (section 4.2) | Single source; Inference; Unknown | memory on 65,536- and 262,144-bit machines; cold boot's sizing, so plan gate G2b; `memory-address-alias`; design.md §5.2; design-array.md §5.5 | high (design-array.md §16.1, a rating that predates survey §23) | manual §22 Q17, Q14; design-array.md §16.3 Q5, Q6 | find: a processor-board drawing; the MADDR and NEWPG PAL equations; check 16 |
| 11 | The global lines: the condition term, the wired OR, the section halves, the gang OR, how a sequencer combines its two lines, the ticks the line needs (sections 7.4, 8.1) | Conflicting; Single source; Inference; Inference (cm2); Unknown | every global test: the IMP skip, global operations, router completion (design-array.md §6.10; design.md §7) | not rated | manual §22 Q9 | find: a processor-board or Nexus drawing; the SHIFTC PAL equations |
| 12 | LOADI's C latch, and which check bits are inverted, with the mode-change word that follows from them (sections 3, 5) | Conflicting | every constant operand and single-processor write; every stored check bit and mode change | not rated | manual §22 Q3 (the check bits), Q19 (LOADI) | check 10 |
| 13 | Conditions 6 and 7 in a gang: which sequencers' output FIFOs the Nexus's lines cover, and the threshold it applies then (section 8.1) | Unknown | every output-FIFO wait loop on a ganged partition | not rated | manual §22 Q14 (the flag PAL), Q18 (the gang scope) | find: the flag PAL's equations (SEQSCH sheet 2) and a Nexus drawing |
| 14 | Traps: the vectors, the gating, the forced trap, the vector-0 path and the trap disable, the priority (section 8.5) | Single source; Conflicting; Inference; Unknown | error handling (design.md §8.4; design-microword.md §6.3; `design-sequencer.md`) | not rated | manual §22 Q13 | find: the TRAP, trap-instruction and trap-mux PAL equations; check 20; DEF5 p. 18 gives the March 1987 priority and host-trap rule, for an earlier design |
| 15 | What the Lisp bands and TMC's diagnostics take from the CM configuration file beyond what the C programs read (section 13.1) | Unknown | the guest-configuration generator (design-frontend.md §6.9), for guests that run the Lisp bands or the diagnostics | low (design-frontend.md §17.1) | manual §22 Q29; design-frontend.md §17.3 research item 1 | find: a paper copy of the *CM System Administrator's Guide*, version 6.1, of which no public copy is known (survey §37); check 25 |
| 16 | A disconnected FEBI leaves SunOS running (section 13.1) | Inference | every session end (design.md §15 D20; design-frontend.md I10) | medium (design-frontend.md §17.1) | none | runs of design-frontend.md's scenarios `stop` and `detach`, which show the driver's behaviour |
| 17 | The sequencer boards that ran the 1991 microcode match the 1987 drawings (section 8.1); TMC's 1991 FIFO tests agree with the drawing's UCSR0 FIFO bits and reset nets (survey §31) | Unknown | the whole sequencer model (design.md §8.1) | not rated | manual §22 Q22; Q1 and Q14 cover parts | find: a later sequencer-board revision, a CM-200 sequencer drawing, or a change (ECO) list |
| 18 | The chips that ran the 1991 microcode follow BETA revision 139 in every detail (section 3) | Unknown | the whole array: every Single source row of sections 3 and 5 | low (design-array.md §16.1) | manual §22 Q3; design.md §16; design-array.md §16.3 Q5 | more 1991 chip diagnostics read for their expected values, as survey §16 f. 13 read the global test |
| 19 | A word's MADDR and chip-select loads apply to its own access, `maddr-same-word` and `chip-select-same-word` (section 8.3) | Inference | every memory access of the 1991 microcode, and its slice reads; strict mode stops at the first (design-microword.md §6.5; design-array.md §5.5, §6.8) | low (design-microword.md §16.1) | manual §22 Q23 | find: the clock program, which sets the register edges (SEQSCH sheet 20), or a later board revision; or a tape 2 diagnostic whose expected values differ under the two readings; check 24 |
| 20 | How the processor boards decode chip select: `chip-select-decode`, `chip-select-unmatched`, `undriven-bus-ones` and REG0 (sections 4.4, 8.1) | Unknown; Inference; Inference (cm2) | every READ and LOADI, slice reads, cold boot's chip-offset probe, so plan gate G2b, chip sizing and bus-parity clear (design-array.md §6.8, §7.2) | low (design-array.md §16.1) | manual §22 Q15 | find: a processor-board drawing; the CHIPSEL and QTR PAL equations (SEQSCH sheets 33, 34) |
| 21 | Formation's presence and pipeline readings: `next-address-every-format`, `count-every-format`, `alu-byte-every-format`, `instr-route-odd` (sections 8.2, 8.3) | Single source; Inference | 101 branch, 29 counter-load and 28 LOADI words; every ROUTE | low (design-microword.md §16.1) | manual §22 Q23 | find: the trap-mux and instruction PAL equations (SEQSCH sheets 22, 31); checks 12 and 24; DEF5 p. 11 supports the OP6 reading, and its p. 7 equation shows the term changed after March 1987 |
| 22 | Where SPRINT's stores get their check bits: SPRINT drives the chips' code (section 6) | Inference; Single source | every SPRINT store, so all floating-point work (design-sprint-fpu.md §6.7) | low (design-array.md §16.1; design-sprint-fpu.md §16.1) | manual §22 Q20 | find: a processor-board drawing; the *SPRINT Chip Specification* |
| 23 | The WTL3164: the enabled-overflow result, on which Paris and the data sheet disagree about the chip, Paris storing the chip's result untouched (survey §62.2); the details the data sheet leaves open; whether the boards carried the edition it describes (section 6) | Conflicting; Single source; Unknown | WTL3164 configurations (design.md §6; design-fpu.md §6.2), every overflowing Paris operation among them, since cold boot enables the overflow exception | medium for the overflow result and the corner cases, low for the status timing (design-fpu.md §16.1) | manual §22 Q8; design-fpu.md §16.3 | check 4; a status and result dump of known operations on a WTL3164 machine |
| 24 | Ganged sequencers run in lockstep (section 2) | Inference | multi-sequencer partitions (design.md §9.2) | certain on ganged partitions whose sections branch on their own data (design-array.md §16.1) | manual §22 Q18; design-array.md §16.3 Q2 | find: a Nexus drawing; the sequencer's synchronization PALs; DEF5 p. 24 planned lockstep by software discipline and only wished for a Nexus check |
| 25 | Which member answers a gang's read without the direct bit: the word of the sequencer whose section its QTR names, for a POP; the lowest member, for a register read; and that a read removes a word from every member (section 2) | Inference; Inference (cm2) | every ganged cold boot's sizing, which needs a read to return the holder's value, so the 65,536-processor machine's size, its memory and board checks, and every later read without the direct bit (design-partitions.md §6.3, `nexus-read-arbitration`, `nexus-gang-read`) | low to medium; impact high under a lowest-member rule (design-partitions.md §16.1) | design-partitions.md §16.3 Q4; manual §22 Q6 | find: a Nexus drawing; the QTR PAL's equations (SEQSCH sheet 34); a record of TMC's cold boot on a ganged machine, whose banner tells whether a read returns the holder's value |
| 26 | The opcode PAL on a failing bounds comparison, and bounds checks in words that load nothing (sections 4.3, 8.3) | Unknown | words whose bounds comparison fails; every dispatch cycle | unknown (design-microword.md §16.1) | manual §22 Q14 (the opcode PAL), Q21 (the bounds checks); design-microword.md §16.3 Q2 | find: the opcode PAL's and the checkers' gating equations; check 14 |
| 27 | The WTL3132 boards' STALL timing: the instruction formed in a word executes only if the next word is dynamic (section 6) | Inference | WTL3132 configurations: every floating-point instruction (design-fpu.md §6.1, `wtl3132-stall`) | medium, for word sequences that no recovered routine uses (design-fpu.md §16.1) | design-fpu.md §16.3 Q1 | find: a processor-board drawing with its PAL equations; a logic trace of a static word followed by a dynamic one |
| 28 | The front-panel lights: whether a strobe captures its own STORE's value, the processor board's latch, the strip's housing layout, the column pitch, which chip each light shows, the extra LEDs (sections 11.2, 11.4) | Single source; Inference; Conflicting; Unknown | the front-panel view's picture only; no result (design-panel.md §5.2) | medium for the capture, low for another strip geometry, high for the placement (design-panel.md §16.1) | manual §22 Q27 | find: a processor-board drawing; a backplane or cabinet assembly drawing or a field-service manual; a photograph or video of a machine idling just after cold boot, whose first planes are known (section 11.3, note 6) |

Of the points about the machine, 1, 9 and 27, and most of 6 and 7,
have no question in manual §22.

### Finds that would settle or narrow most of the list

- **A processor-board drawing**, with its PAL equations, would settle
  or narrow points 7, 8, 10, 11, 20, 22, 27 and 28 and the write-enable
  halves (`partial-write`). It shows pin-level facts only, so for point
  18 it narrows, not settles.
- **The sequencer board's PAL and state-machine programs** (fuse maps,
  or a later schematic revision that gives the equations) would settle
  or narrow points 4, 5, 9, 10, 11, 13, 14, 17, 19, 20, 21, 24, 25 and 26
  and most of manual §22 question 14.
- **A Nexus or VME FEBI drawing** would settle or narrow points 5, 6,
  11, 13, 24 and 25 and manual §22 question 6.
- **The *CM System Administrator's Guide*, version 6.1,** would narrow
  point 15. No public copy is known [survey §37].
- **A backplane or cabinet assembly drawing, or a field-service
  manual,** would settle or narrow the placement of point 28.

### Checks a record could make with the material in hand

Each of these uses material already in cm2's reach, mostly in
`historical/`, and would raise a row's level, narrow a conflict or
settle an Unknown. Checks 1, 2, 5 and 6 have a record [survey §24],
check 23 has one [survey §33], check 19 has one [survey §35], check 14
has one [survey §38], check 10 has one in part [survey §30], check 7
has one in part [survey §40] and check 4 has one in part [survey §44];
their entries say what they found, and they keep their numbers, which
other documents cite:

1. *Recorded* [survey §24]: `buc_uw.def5`, the March 1987
   microcontroller definition (DEF5), read. It explains ARG-INSTR's "Or"
   without settling it and supports the OP6 reading (section 8.3); it
   has no CLK-CNTL field (section 9); it gives the 1987 trap rules
   (section 8.5), the plain shifts (section 8.1) and the 112-bit word's
   load order (section 10); and it bears on condition 6 without settling
   it (section 8.1).
2. *Recorded* [survey §24 f. 16, 18]: the checkout log and *CM Chip
   Tests* read. The log has nothing on the inverted check bits, LOADI's
   C latch, RUG-R-A or the global's condition term; its entries on the
   write-enable halves and on a route cycle in ECC mode settle nothing
   (section 3). The router page of March 1987 adds a date, not a
   behaviour (the survey's full record,
   `historical/notes/beta-microword-def5-2026-10-22.md`, item 42). *CM
   Chip Tests* is a 1983 notebook of test chips, not about the CM-2.
3. Read BETA pp. 32-35, the chip's timing tables, for when the error
   pin and the read data are valid (point 9).
4. *Recorded in part* [survey §44 f. 10, 11]: the tape 2 SPRINT
   diagnostics `ecc-tests`, `indirect-address-tests`, `pointer-tests`
   and `status-transposer-tests`, in `diagnostics/sprint/f6100/`, read.
   SPRINT checks the words it loads, half by half, and records each
   half's errors and syndrome. With the 1991 words in which SPRINT and
   the chips meet on the memory lanes, this shows that SPRINT's stores
   carry the chips' code; who drives those bits stays an inference
   (point 22; section 6). Still to read: `bypass-register-tests`,
   `wtl3132-tests` and `wtl3164-tests`, for a node without an FPU and
   the WTL3164's behaviour (points 8 and 23).
5. *Recorded* [survey §24 f. 7]: the 7201A data sheet read (IDT7201).
   The chip's half-full flag is active above 256 of its 512 words, and
   the chip's read behaviour supports the input FIFO's holding register
   (section 8.1, note 9). TMC's 1991 branch test gives condition 6's
   threshold in the diagnostics' set-up, the same count [survey §31 f. 5];
   point 13 keeps the gang scope.
6. *Recorded* [survey §24 f. 17]: the node slide read (R5SLIDES p. 3).
   It draws three ECC chips beside eight data chips, against the memory
   tester's two check parts (section 4.1, note 2). Beyond the widths of
   SPRINT's memory bus, 32 + 12 bits, it bears on neither point 8 nor
   point 22.
7. *Recorded in part* [survey §§40, 40.1]: the decision table of
   `router-utils` and the heart diagnostic's recorded outputs fix the
   heart's decision rule and both its data paths, each deliberately
   wrong variant failing; `msg-parity-tester.lisp` read against
   `router-utils` gives the forward use of the parity codes, while the
   backward router diagnostic and the 1991 backward microcode disagree
   on the backward use, which no 1991 routine exercises (section 7.2);
   the 1991 backward pass's trace and set-up show what it replays.
   The compiled files of tape 2 `diagnostics/router/beta/f6102/` hold
   test generators, a message-level simulator and trace checkers, no
   gate-level model [survey §49 f. 8]. Still to read: `simulate-trace`,
   its trace checkers for the reply mapping; `extended-tests`, its
   recorded router-register traces; and the selection table, for what
   the switch tests leave out; P235 column by column; the router
   schedule, for which row holds the later message (point 2).
8. Read ARC611 `lib.sun4/libparis*` by static analysis for what warm
   boot issues (point 3).
9. Read SEQSCH sheets 7 and 23-25, the writable-control-store path, for
   the order in which UCCSD writes fill a microword (point 5).
10. *Recorded in part* [survey §30 f. 2]: no file of ARC611's run-time
    libraries, programs and microcode directories, or of tape 2's
    cm-optional tree, names CMIS-SELECT-PROCESSOR or
    CMIS-SELECT-PROCESSOR-INTERNAL except where it is defined, so no
    shipped path is shown to run them there. Still to check, for a
    caller that would make their dependence on BETA's LOADI a use (point
    12): the Lisp images `lisp-paris` and `starlisp`
    (`archive/bands-sun4/unpacked/`), which hold both names beside the
    entry symbols they import from the symbol file, so that a caller
    there needs more than a name search; tape 1's run-time libraries,
    which are not extracted; and, for the slice write, the callers of
    U-WRITE-SLICE, the Lisp accessor that drives the slice-write IMP
    (tape 2 `imps/f6102/memory-accessors.lisp`).
11. Count the image words that read flag 7 or name flag 6, and read the
    table bytes of the image's subtract and compare words (section 3,
    notes 1 and 3).
12. Check that the router microcode toggles the odd flip-flop between
    ROUTE cycles with the write enables following it, which would make
    `instr-route-odd` necessary by use (point 21).
13. Count the ARG-INSTR words whose literal bits can meet a nonzero
    Y operand, and read their source (section 8.3).
14. *Recorded* [survey §38 f. 4]: cold boot, the Lisp boot and the
    timesharing daemon all set the user window's lower bound to 0, so
    address 0, which every dispatch-table word checks, lies in the user
    window whenever the product runs, provided the lower bound is
    inclusive in words that load nothing too (`seq-bounds-model`). That
    makes design-microword.md §16.3 question 2 unobservable for the
    product (point 26).
15. Record a full bit-by-bit comparison of SEQSCH sheet 27 with the
    field table (section 8.1, note 1).
16. Check cold boot's steps before the memory probe for addresses that
    alias on smaller memories [survey §23 f. 5] (point 10).
17. Read `cmverify` by static analysis for the configuration EEPROM,
    forced board parity, CM-RW and the board status it reads, and for
    the bit it tests before it reports a Stud (points 1 and 7; the Stud
    row of section 14).
18. Identify the routines of the image's 12 CM-RW words and 3
    MATRIX-PARITY-ERROR words [survey §19 f. 4] (points 1 and 7).
19. *Recorded* [survey §35]: `cm-update-config`, the configuration
    library and `cmpowerup` read by static analysis. They give the
    format of both configuration files as the 6.1.04 programs read
    them, what each program takes from them, and the behaviour of a
    missing or unknown key (section 13.1; manual §16.6). What remains
    of point 15 is the Lisp side, check 25.
20. Find whether `test-uc` and `hardware-test-complete`, which RN611
    p. 32 names, run the tape 2 diagnostics; if they do, those tests'
    expected values become use, as for the trap and MADDR rows
    (point 14; section 4.2).
21. Check statically that the image never reaches the word after an
    unconditional transfer by falling through, which supports the
    no-delay-slot reading (section 8.1).
22. *Recorded* [survey §54 f. 1]: how `cmverify` computes the clock
    speed it reports, read by static analysis. Its calibration routine
    starts the CM timer, sleeps 2 seconds and stops it between two
    readings of the front end's time of day, divides the count by the
    elapsed time and rounds to the nearest 0.5 MHz; the timer runs the
    performance monitor in its real-time mode. RN611 p. 31's recorded
    7.00 MHz is therefore an observation of the real-time count rate,
    6.75 to 7.25 million a second as the front end's clock measured it
    (point 4; manual §18).
23. *Recorded* [survey §33 f. 10, 11]: the expected counts of TMC's
    performance-monitor diagnostic, tape 2
    `diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`,
    read. Its clock test expects about N × 1000 real-time counts for
    4,000 words of each of nine CLK-CNTL codes named N-TICK, and allows
    each refresh two to three counts. It leaves out the 12-tick code,
    and only a function that prints the count and checks nothing runs
    the cycle-counting routines. Reading the counts as one per 4
    high-speed ticks, with the table's length for each code, is an
    *inference, strong*; a refresh is then 8 to 12 ticks (*inference*).
    The test is TMC's second statement of the table, not a measurement,
    so point 4's conflicts stand.
24. Read the expected values of TMC's literal-field diagnostic, tape 2
    `diagnostics/microcontroller/f6100/uc-literal-fields.sbin4`, for the
    presence readings and same-word timing (points 19 and 21; manual
    §22 Q23).
25. Search tape 2's cm-optional sources and the Lisp bands for the
    users of the `cm-descriptor` accessors and of the I/O keys
    (`:dv-list`, `:vmeio-list`, `:hippi-list`, `:bus-speed-mhz`),
    starting from `utilities/f6102/cm-configuration.lisp` and
    `diagnostics/manufacturing/f6102/edit-cm-configuration.lisp`, for
    what the Lisp side takes from the CM configuration file (point 15).

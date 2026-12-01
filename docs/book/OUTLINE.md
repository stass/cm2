# Book outline

- **Title:** Inside the Connection Machine CM-2
- **Subtitle:** How a computer of 65,536 one-bit processors worked

This is the plan for a book that explains the Thinking Machines CM-2 to a
reader who has never seen it. It is the narrative path into the facts that
[the reference manual](../cm2-manual.md) records with full citations. The
book cites the same sources with the same keys, and links into the manual
for detail. [STYLE.md](STYLE.md) says how chapters are written; the build
is `tools/book/build-book.rb`.

The build reads three things from this file, so keep their format:

- the title and subtitle lines above;
- the parts, chapters and appendices: `## Part N. Title`, then
  `### Chapter N. Title {#id}` (or `## Appendices` and
  `### Appendix X. Title {#id}`), each with a `- **Question:**` line. A
  chapter is written when `chapters/ID.html` exists; otherwise the
  contents page lists it as planned.
- the term introduction map at the end.

Each chapter's entry is a brief for its writer:

- **Question** is what the chapter answers; the contents page shows it,
  and the chapter's opening restates it.
- **Needs** names the earlier chapters this one builds on. The reader
  has read every earlier chapter; which terms they know is decided by the
  term map (STYLE.md section 7.1).
- **Sections** is the planned path through the topic, in order. A writer
  may merge, split or reorder sections when the chapter reads better for
  it.
- **Figures** lists own diagrams (SVG files to draw, section 8 of
  [STYLE.md](STYLE.md)) and crops from documents (section 9): the source
  key, the PDF page or photo number, and a first box as left, top, right
  and bottom fractions of the page. A box marked "tighten" or "full page",
  or not given, is to be measured when the chapter is written. Keep this
  list in step with the chapter.
- **Main sources** says where to start reading, often by chapter or
  section. Citations in the book name pages (STYLE.md section 7.2), so
  each fact still needs its page found in the source. Names that are not
  reference keys, such as "research survey" or "manual §22", point to
  documents of this repository; the book links the manual with
  `data-manual` and names the others in words.

STYLE.md section 12 walks through writing a chapter.

## How the order was chosen

Each chapter needs only the chapters before it. The book moves from the
outside in and from the bottom up: first what the machine is for and what
its parts are; then the small processors, because every later topic
(floating point, communication, the sequencer's job) is about feeding or
connecting them; then the controller that drives them; then the software
that drives the controller; then how all of this was recovered. Part V
needs Part II because the microword's main job is to build the
processors' per-cycle instructions. Part VI needs Part V because Paris,
IMPs and the driver all end in words written to the sequencer's input
queue.

Readers can stop early. Part I alone gives a sound picture of the machine.
Parts I to IV explain the machine as a programmer of the time would have
seen its hardware. Part V is for readers who want the controller down to
the bit. The reading guide on the contents page says this in plain words.

## Part I. The idea and the machine

### Chapter 1. A machine with sixty-five thousand processors {#big-idea}

- **Question:** What was the Connection Machine CM-2, why was it built
  from tens of thousands of very simple processors, and how does a
  program reach them?
- **Needs:** nothing beyond a rough idea of what a computer and a program
  are.
- **Sections:** one item at a time (the serial habit); many workers, one
  instruction (data parallel, SIMD, the sequencer); why one bit at a time
  (memory bandwidth divided among processors, the HA88 argument); help for
  the hard arithmetic (one floating-point unit per 32 processors); talking
  to each other (router and NEWS grid, briefly); more processors than you
  have (virtual processors); a family of machines (CM-1, CM-2, CM-2a,
  CM-200) and the people named in the sources; the machine from the
  outside (front ends, the interface board, the Nexus, sequencers,
  sections and partitions, the array, I/O); how a program reaches the
  processors (four levels of instructions, in plain words); sizes.
- **Figures:** own: `serial-vs-parallel.svg` (one worker visiting every
  item versus one worker per item and one caller), `system-overview.svg`
  (front ends, interface boards, Nexus, sequencers, array, I/O),
  `instruction-journey.svg` (from a line of a program to a per-cycle
  broadcast). Crops: TS90 p. 8, box 0.16 0.14 0.85 0.56 (the machine and a
  DataVault); HA88 p. 3, box 0.20 0.13 0.82 0.45 (instruction engine,
  processors, network); TS87 p. 10, box 0.13 0.15 0.81 0.87 (system
  organization with four front ends and four sequencers).
- **Main sources:** TS90 ch. 1, 10; TS87 chs. 1-2, 5; HA88 §§1-2; OS88;
  UG61 ch. 2; BETA p. 2 (people, Alpha and Beta chips); RN611 p. 12
  (CM-200 clocks).

## Part II. The processor array

### Chapter 2. The one-bit processor {#one-bit-processor}

- **Question:** What is inside one of the CM-2's processors, and how can
  something that handles a single bit at a time add two numbers?
- **Needs:** Chapter 1.
- **Sections:** sixteen processors on a chip (the Beta chip, the node);
  memory as columns of bits (bit addresses, fields); a refresher on
  binary; the one-bit ALU and its truth tables (index 4A + 2B + F, the
  AND example); flags; one step in three cycles (LOADA, LOADB, STORE, and
  what the sequencer sends); conditional execution (the context flag and
  the C latch); addition worked by hand; negative numbers and overflow;
  how fast.
- **Figures:** own: `building-blocks.svg` (processor, chip, node,
  machine), `memory-columns.svg` (a node's memory as rows of bit
  addresses and columns of processors), `one-bit-processor.svg` (inputs A,
  B, F; two truth tables; Sum to memory, Carry to a flag),
  `truth-table-index.svg` (three bits make an index; the AND table),
  `three-steps.svg` (LOADB, LOADA, STORE for one bit),
  `serial-add-steps.svg` (6 + 3 in four steps, the carry moving along),
  `conditional-store.svg` (a selected and a deselected processor on the
  same STORE). Crops: TS90 p. 92, box 0.18 0.14 0.85 0.81 (two processor
  chips with memory and floating-point chips); HA88 p. 8, box 0.19 0.14
  0.85 0.462 (the bit-serial processor); BETA p. 5, box 0.10 0.078 0.66
  0.23 (Table I, the truth-table index); BETA p. 7, box 0.10 0.21 0.72 0.47 (the
  cycle formats).
- **Main sources:** BETA pp. 2, 4-5, 7-8, 12-13; HA88 §§2-3; TS90 §10.2
  (pp. 91-93); CMIS pp. 7-8, 12-17; IMP p. 19.

### Chapter 3. Memory and error checking {#memory}

- **Question:** How does each processor's memory work, how does the
  machine catch and correct memory errors, and what housekeeping does the
  processor chip do besides arithmetic?
- **Needs:** Chapter 2.
- **Sections:** commercial memory chips and the 22-bit path per chip;
  DRAM pages and page faults; from address to row and column, and how
  long a page is (`#page-length`); refresh; parity and error-correcting codes,
  explained from scratch; parity mode and ECC mode on the Beta chip; error
  codes and the syndrome; the RUG, the chip's own registers; chip select;
  bounds checking by the sequencer; how much memory a machine had.
- **Figures:** own: `ecc-idea.svg` (check bits computed from data bits,
  one flipped bit located), `dram-page.svg` (rows, columns, a page fault).
  Crops: BETA p. 22, box 0.12 0.145 0.775 0.298 (the ECC table,
  `beta-ecc-table`); BETA p. 16, box 0.10 0.07 0.84 0.69 (RUG registers
  17-21, `beta-rug-registers`).
- **Main sources:** BETA pp. 2, 6-9, 14-18, 21-22, 28-29; TS90 p. 92;
  PARIS60 pp. 307, 700-701; IMP p. 19; CMIS pp. 7, 14, 42; rev-4-uwdefs;
  SEQSCH sheets 5, 29-31, 35, 43; OS88 pp. 8, 10; RN611 p. 31; ARC61
  tape 2 `defs/beta/f6101/memory.lisp`, `cmis/uc/f6101/mi-read-write.lisp`,
  `common-ucode-interface.lisp`, `hodgepodge-uc.lisp`,
  `diagnostics/microcontroller/f6100/uc-maddr.sbin4`,
  `diagnostics/sprint/f6100/indirect-address-tests.sbin4`,
  `defs/beta/f6101/sprint-chip-specification.sbin4`,
  `diagnostics/chip/f6102/memory-tester.sbin4`,
  `defs/beta/f6101/matrix-board-specification.sbin4`,
  `hardware/error/f6101/find-cm-error.lisp`,
  `diagnostics/sprint/f6100/ecc-tests.sbin4`; VAS87 pp. 3, 10; DEF5
  pp. 7, 12, 22-23; ARC611 `etc.sun4/ts-daemon`.

### Chapter 4. More arithmetic, one bit at a time {#bit-serial-arithmetic}

- **Question:** Beyond addition, how do one-bit processors subtract,
  compare, multiply, use constants and move data, and what does each
  operation cost?
- **Needs:** Chapters 2 and 3.
- **Sections:** subtraction; comparison; logical operations; constants
  from the sequencer (LOADI); adding a constant; clearing and copying;
  multiplication as conditional additions; flags kept in memory; reading
  and writing one processor; the Beta chip's instruction sequences; cost
  in cycles.
- **Figures:** own: `multiply-by-adds.svg`, `loadi-constant.svg`. Crops:
  CMIS p. 12, box 0.11 0.075 0.915 0.955 (Figure 2, one processor with the
  Load I path, `cmis-chip-diagram`); BETA p. 12, box 0.11 0.308 0.75 0.506
  (the LOADA LOADI LOADB STORE sequence and its "why this works" table,
  `beta-immediate`); BETA p. 11, box 0.105 0.193 0.815 0.405 (the list of
  common sequences, `beta-sequences`).
- **Main sources:** BETA pp. 4, 8-9, 11-13; CMIS pp. 7-8, 12-13, 18-21;
  HA88 pp. 7-9, 15; TS87 p. 17; TS90 pp. 83-84, 91, 93; IMP p. 18; ARC61
  tape 2 `integer-add-subtract.lisp`, `integer-comparison-uc.lisp`,
  `multiply-uc.lisp`, `fp/f6101/integer-multiplies.lisp`,
  `mi-read-write.lisp`, `imps/f6102/memory-accessors.lisp`; ARC611
  `microcode-cm2/fpu-utility-imps.ilb`.

## Part III. Floating point

### Chapter 5. Numbers with fractions {#floating-point}

- **Question:** What is a floating-point number, and why are one-bit
  processors bad at floating-point arithmetic?
- **Needs:** Chapter 2.
- **Sections:** scientific notation in binary; sign, exponent and
  significand; IEEE 754 single and double precision; rounding, overflow,
  denormals, infinities and NaNs; why normalising needs every bit at once
  (HA88 Table 1); floating point done bit-serially, without an
  accelerator.
- **Figures:** own: `float-format.svg` (the single and double layouts,
  5.5 filled in), `normalize.svg` (a shift that depends on the data). Crop:
  HA88 p. 6, box 0.064 0.154 0.972 0.398 (Table 1, bit-serial against
  word-oriented).
- **Main sources:** HA88 §2; WTL3132 pp. 37, 41-43; NS32580 pp. 4-7;
  PARIS60 pp. 35, 701-702, 707; PRN51 p. 14; UG61 p. 22; TS90 p. 93; FPALG
  p. 67; ARC611 `etc.sun4/coldboot-paris` and
  `microcode-cm2/paris-ucode.mis`.

### Chapter 6. Turning data sideways: the SPRINT chip {#sprint}

- **Question:** How does the CM-2 hand numbers stored one bit per
  processor to a conventional floating-point chip, and back?
- **Needs:** Chapters 2, 3 and 5.
- **Sections:** fieldwise and slicewise data; the transposer, a block of
  32 x 32 bits written by rows and read by columns; the memory bus and the
  float bus; the registers; a chip for one node (its pins, and transposer
  exchanges over the processor chips' wires); the five stages of an
  operation and overlapping them across virtual processors; conditional
  transfers with companion transposers; the status transposer and its
  decoded bits; per-node addresses (indirect addressing, SPRINT's own row
  and column, the base and bound registers); the two SPRINT revisions;
  how the start-up program sets SPRINT up.
- **Figures:** own: `transpose.svg` (slices in, words out, scaled down to
  8 by 8), `five-stages.svg` (three virtual processors, one after another
  and overlapped), `companion-transposer.svg` (a conditional write, 8
  entries). Crops: HA88 p. 11, box 0.19 0.12 0.93 0.455 (Fig. 5, a
  transposer); CMIS p. 11, box 0.08 0.04 0.97 0.94 (Fig. 1, one node);
  FPALG p. 5, box 0.07 0.05 0.925 0.394 (a planned schedule with four
  transposers).
- **Main sources:** HA88 §§4-6; CMIS pp. 7-11, 20-39; TS90 pp. 92-94;
  TGF p. 3; PARIS60 pp. 58, 128; P547 cols. 1, 6-7; OS88 p. 3; FPALG
  pp. 5, 75; RN611 p. 31; VAS87; ARC61 tape 2, cm-optional
  `paris/hardware/sprint/f6100/aref-aset-uc.lisp`,
  `defs/beta/f6101/sprint-chip-specification.sbin4`,
  `cmis/uc/f6101/mi-news.lisp`, `cmis/uc/f6101/mi-ia.lisp`,
  `diagnostics/sprint/f6100/indirect-address-tests.sbin4`; ARC611
  `etc.sun4/coldboot-paris` (the manual's static analysis, §16.4),
  `microcode-cm2/paris-ucode.cs`.

### Chapter 7. The Weitek floating-point chips {#weitek}

- **Question:** What did the WTL3132 and WTL3164 do, how were they
  instructed, and how did the machine find out which one it had?
- **Needs:** Chapter 6.
- **Sections:** the two chips side by side; the instruction in two parts
  and the fields of each; STALL on the WTL3132's boards; the mode
  register and its set-up; multiply-add; division by seed and Newton
  steps, and the WTL3164's waits; deviations from IEEE 754 and the
  WTL3164's status registers as the CM-2 sets them; status bits, their
  timing and the WTL3164's status codes; finding the chip type (the two
  tests), mixed machines and the two microcode builds.
- **Figures:** own: `weitek-pipeline.svg` (one static part, then dynamic
  parts), `multiply-add-chain.svg` (chained multiply-adds on the WTL3164).
  Crops: WTL3132 p. 7, box 0.088 0.172 0.925 0.957 (Fig. 4, block
  diagram); WT3X64 p. 13, box 0.05 0.07 0.965 0.997 (WTL3164/3364 block
  diagram); FPALG p. 67, box 0.05 0.035 0.79 0.456 (planned WTL3132
  division and its cost).
- **Main sources:** CMIS pp. 9, 24-25, 29-32, 37, 57; WTL3132 pp. 3, 7,
  10, 18, 28, 30, 37, 40-43; WTL3164 pp. 1-7, 15, 19, 23-28, 42-75,
  84, 101-103, 116-121, 130-133, 152-161, 207; WT3X64 pp. 10-18, 24;
  NS32580 pp. 16, 20-22; TGF pp. 1, 4, 11; FPALG pp. 67, 75; VAS87 pp. 3, 22; UG61
  p. 22; PARIS60 pp. 35, 702, 707; PRN51 p. 14;
  `rev-4-uwdefs` (LIT VERT, FP DYNAMIC); ARC61 tape 2, cm-optional
  `paris/hardware/sprint/f6100/wtl3132-init-uc.lisp`,
  `wtl3164-init-uc.lisp`, `defs/beta/f6101/wtl3164-spec.sbin4`,
  `cmis/uc/f6101/mi-fpu-pipes.lisp`, `mi-w64-pipes.lisp`,
  `mi-general-stencil-2.lisp`,
  `paris/hardware/fp/wtl3164/f6101/defs.lisp`, `constants.lisp`; ARC611
  `etc.sun4/coldboot-paris` (strings, and the manual's static analysis),
  `microcode-cm2/paris-ucode.mis`.

## Part IV. Communication

### Chapter 8. The hypercube {#hypercube}

- **Question:** How are 4,096 processor chips wired together, and why
  does a pattern called a hypercube suit them?
- **Needs:** Chapter 2.
- **Sections:** the wiring problem; from a line to a square to a cube;
  addresses that differ in one bit; twelve dimensions between chips;
  sixteen processors per chip and the flipper; one set of wires, three
  uses; cube swaps.
- **Figures:** own: `hypercube-build.svg` (1, 2, 3 and 4 dimensions),
  `cube-address.svg`, `flipper-stages.svg`, `cube-swap.svg`. Crop: COMM
  p. 15, box 0.33 0.610 0.675 0.772 (the three-dimensional cube).
- **Main sources:** TS87 pp. 24-25; TS90 pp. 95-98; COMM pp. 14-15; CMIS
  pp. 40-42; BETA pp. 8, 16, 19-20, 23-24; RTR89 p. 16; HIL85 p. 75;
  rev-4-uwdefs (CUBE CNTL); ARC61 NEWS microcode and tape 2
  `cmis/uc/f6101/mi-news.lisp`.

### Chapter 9. The router {#router}

- **Question:** How can every processor send a message to any other at
  the same time, and what happens when messages collide?
- **Needs:** Chapter 8.
- **Sections:** the message, bit by bit (RTR89); the relative address;
  choosing a wire; petit cycles; buffers and referral; combining messages
  to the same address; delivering into a virtual processor's memory;
  speed; what changed from the CM-1 router.
- **Figures:** own: `message-format.svg`, `route-7-to-22.svg` (the
  Technical Summary's example), `heart-cases.svg`. Crops: RTR89 p. 6, box
  0.10 0.06 0.92 0.36 (the worked message example); RTR89 p. 5, box 0.10
  0.07 0.92 0.48 (the router node).
- **Main sources:** RTR89; TS90 pp. 86, 94-97; COMM p. 15; BETA pp. 5, 9,
  17, 23, 29; P235 cols. 9-10; ARC61 router microcode and diagnostics,
  through the manual.

### Chapter 10. The NEWS grid {#news}

- **Question:** How do processors arranged in a grid pass data to their
  neighbours quickly, on wires that form a hypercube?
- **Needs:** Chapter 8.
- **Sections:** grids of any shape (geometries); Gray codes, explained;
  three ways a neighbour is reached (within a processor, within a chip,
  across a wire); the Technical Summary's 2,048 x 2,048 example; NEWS
  order and send order.
- **Figures:** own: `gray-code.svg`, `news-three-levels.svg`. Crop: TS90
  p. 19, box 0.17 0.14 0.84 0.52 (regular grid structures).
- **Main sources:** TS90 pp. 19, 80, 86, 96-97; PRN51 pp. 42-44; PARIS60
  p. 248; BETA pp. 8, 20, 23-25; TS87 p. 11; ARC61 NEWS and VP-layout
  microcode.

### Chapter 11. Scans, reductions and the global result {#scans}

- **Question:** How does the CM-2 compute running totals, sums and maxima
  across all its processors, and how does one answer reach the
  controller?
- **Needs:** Chapters 8 to 10.
- **Sections:** running totals (prefix operations, inclusive and
  exclusive, rows and segments); totals and copies (reductions and
  spreads); a few rounds instead of many steps (pairwise exchange over the
  dimensions); keeping every wire busy (STEELE86 and the 1991 microcode);
  one bit from every processor (the global result bus and the global OR);
  what the sequencer does with the bit; getting a whole number out.
- **Figures:** own: `prefix-sum.svg`, `global-or.svg`. Crops: STEELE86
  p. 7, box 0.12 0.16 0.86 0.875 (Figure 1, the machine model); TS90
  p. 90, box 0.19 0.135 0.83 0.715 (the parallel processing unit with the
  global result bus).
- **Main sources:** TS87 pp. 13, 20-21, 54; TS90 pp. 17, 87, 90, 97-98;
  PARIS60 pp. 62-63; STEELE86 pp. 1-17; BETA pp. 8, 16-17, 28-29;
  rev-4-uwdefs; ARC61 scan, global, timing, router and IMP microcode;
  IMP p. 18.

### Chapter 12. Input and output {#io}

- **Question:** How does data get into and out of 65,536 memories at once,
  and what devices sat on the other end?
- **Needs:** Chapters 1, 2 and 8.
- **Sections:** one I/O line per chip, banks of 4K processors, channels
  in pairs; the I/O controller and the CMIO bus; the DataVault's 42
  disks; file striping; the CM File System; HIPPI, VME and SCSI
  connections; the framebuffer; what the 1987 plan said.
- **Figures:** own: `io-path.svg`. Crops: TS90 p. 106, box 0.165 0.255
  0.84 0.75 (Figure 11, inside the DataVault); TS90 p. 116, box 0.17
  0.135 0.84 0.605 (Figure 12, graphics hardware).
- **Main sources:** TS90 chs. 11-14 (pp. 99-118); TS87 pp. 12, 32-33;
  OS88 pp. 4-5, 7, 10-11; BETA pp. 7-9, 23-24, 28-29; rev-4-uwdefs;
  ARC61 I/O microcode; P105 cols. 3-6 (as an inference).

## Part V. The sequencer

Part V explains, for a newcomer, what the reference manual's microcode
companion ([docs/cm2-manual-microcode.md](../cm2-manual-microcode.md))
states in full: Chapter 13 follows its sections 2.2 and 2.6, Chapter 14
sections 2.1 to 2.12, Chapter 15 section 3, Chapter 16 sections 1.4 and
3.8, Chapter 17 sections 4.3 to 4.6 and 7, Chapter 18 section 4.7, and
Chapter 20 sections 4.8, 5 and 6. Each chapter links to the companion
section it simplifies, and a statement the two make differently is a bug
in one of them.

### Chapter 13. Building a controller from bit slices {#bit-slice}

- **Question:** How do you build a fast, programmable controller out of
  off-the-shelf chips, and what do the Am2901 and Am2910 families do?
- **Needs:** Chapter 1. (Chapter 2 helps.)
- **Sections:** microprogramming in plain words; the control store and the
  microinstruction; the bit-slice ALU (Am2901, IDT49C402): register file,
  Q register, sources, functions, destinations; the microprogram
  sequencer (Am2910, IDT49C410): next-address sources, the stack, the
  counter, conditional instructions; a synthetic counted loop;
  pipelining the control store; the CM-2's parts.
- **Figures:** own: `2901-datapath.svg`, `2910-next-address.svg`,
  `microprogrammed-machine.svg`. Crops: AM2901 p. 1, box 0.33 0.52 0.70
  0.862 (block diagram); IDT410 p. 1, box 0.05 0.57 0.87 0.926 (functional
  block diagram).
- **Main sources:** AM2901; AM2910; IDT402; IDT410; TGF p. 4.

### Chapter 14. The sequencer board {#sequencer-board}

- **Question:** What is on the CM-2's sequencer board, as its schematics
  show it?
- **Needs:** Chapter 13.
- **Sections:** the drawings (PALs); a map of the board (D-bus, Y-bus,
  literal field); the ALU slices and the sequencer chip (branch-address
  bus); the condition multiplexer and its sixteen tests; the dispatch
  register; the input and output queues (FIFOs); scratch memory; the
  memory address register, new-page logic and the bounds comparators; the
  bank bits of the control-store address; trap and error logic; other registers;
  clocks; what leaves the board; the designers' own block diagram.
- **Figures:** own: `sequencer-board.svg` (block diagram redrawn from the
  sheets). Crops: SEQSCH sheet 21, box 0.02 0.03 0.98 0.835, 200 dpi
  (sequencer, dispatch register and condition multiplexer); SEQSCH sheet
  1, box 0.02 0.03 0.98 0.815, 200 dpi (input FIFO); SEQSCH sheet 43, box
  0 0.03 1 0.885, 150 dpi (the board's block diagram).
- **Main sources:** SEQSCH sheets 1, 10, 13, 15, 20-22, 25, 27, 29-31,
  43; rev-4-uwdefs; IDT410; AS851; AMD88; IDT7201; DEF5; TGF p. 4;
  RN612 p. 5; ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`,
  `defs/beta/f6101/constant.lisp` and the sequencer diagnostics in
  `diagnostics/microcontroller/f6100/`; research survey §§14, 27, 31,
  33.

### Chapter 15. The 128-bit microword {#microword}

- **Question:** What does each of the 128 bits of a sequencer
  microinstruction control?
- **Needs:** Chapters 2 and 14.
- **Sections:** four 32-bit words; sequencing fields and the sixteen
  branch conditions; the ALU and its buses; the shared literal field and
  its seven formats; array control and how a nanoinstruction is built;
  the XOR trick for run-time truth tables; housekeeping fields; spare
  bits and what they turned out to be.
- **Figures:** own: `microword-map.svg` (all fields on one ruler),
  `literal-overlay.svg`, `nano-from-microword.svg` (the synthetic add
  loop's LOADB, 0x0961).
- **Main sources:** rev-4-uwdefs; `research/microword-fields.txt`;
  research survey §§13, 16; SEQSCH sheets 22, 27, 31; BETA pp. 7, 9;
  TGF p. 4; CMIS p. 14.

### Chapter 16. Clocks and cycle lengths {#timing}

- **Question:** How long does each step take, and how do we know?
- **Needs:** Chapter 15.
- **Sections:** ticks and microcycles; setting a cycle's length
  (CLK-CNTL, the next-cycle rule); what lengthens a cycle (writes, page
  faults, refresh, explicit lengths); the assembler's timing rule and what
  the image shows; 7, 8 and 10 MHz machines; the performance monitor; the
  disagreement between the IMP manual and the microword documentation.
- **Figures:** own: `cycle-lengths.svg`. Crop: SEQSCH sheet 20, box 0.02
  0.04 0.62 0.58, 200 dpi (cycle-length register and clock state machine).
- **Main sources:** rev-4-uwdefs; SEQSCH sheets 15, 20; IMP pp. 19-20;
  RN611 pp. 12, 17, 31; TGF pp. 4, 11; HA88 p. 12; TS87 pp. 17, 25; TS90
  p. 93; DEF5 pp. 8-10; ARC611 `patch/paris/f6104/ucode-timing-patch.lisp`;
  ARC61 tape 1 `configuration/sample-configuration.lisp`; ARC61 tape 2
  `boot/beta/f6101/nexus-support.lisp` and
  `diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`;
  research survey §§13, 16, 33.

### Chapter 17. From command word to microcode routine {#dispatch}

- **Question:** How does a command written by the front end become a
  running microcode routine?
- **Needs:** Chapters 14 and 15.
- **Sections:** macroinstructions; the first FIFO word (12-bit dispatch
  code, 20-bit argument); the dispatch cycle and its variants; the
  dispatch table; entry points; ordering, results and errors.
- **Figures:** own: `dispatch-path.svg`, `fifo-word.svg`.
- **Main sources:** IMP pp. 5-7, 16; research survey §§11, 13, 31, 45;
  ARC611 `paris-ucode.mis`, `coldboot-paris` (through the manual); ARC61
  tape 2 `common-ucode-uc.lisp`, `execute-nano-instr.lisp`.

### Chapter 18. Traps, errors and breakpoints {#traps}

- **Question:** What happens when something goes wrong in the sequencer,
  or the front end needs to interrupt it?
- **Needs:** Chapter 17.
- **Sections:** trap vectors; hardware, microcode and front-end traps; the
  trap logic on the schematics; error registers and masks; breakpoints;
  CM exceptions as the front end sees them.
- **Figures:** own: `trap-vectors.svg`. Crops: SEQSCH sheet 22, box
  0.631 0.125 0.972 0.83 (error PAL and trap PAL), and box
  0.035 0.445 0.31 0.865 (vector multiplexer and trap instruction PAL),
  both at 200 dpi.
- **Main sources:** SEQSCH sheet 22; rev-4-uwdefs; research survey §§13-14,
  §28, §45; ARC611 `sys/cmreg.h`, `coldboot-paris`, `paris-ucode.cs`; ARC61
  tape 2, cm-optional `paris/hardware/common/f6101/common-ucode-uc.lisp`,
  `hardware/error/f6101/fifo-handlers.lisp`.

### Chapter 19. The front-end interface {#febi}

- **Question:** How does a workstation talk to the sequencer through the
  interface board and the Nexus?
- **Needs:** Chapters 17 and 18.
- **Sections:** the VME board and its address switches; the register
  block; the status registers; the control-store window; the FIFO
  register; the Nexus and the partitioning patents; the VAX version.
- **Figures:** own: `febi-registers.svg`. Crops: VMEPH photo 2, box
  0 0.03 1 0.56 (the board and its eight-position switch); VMEPH photo 1,
  box 0.10 0.13 0.90 0.745 (the address-selection label).
- **Main sources:** ARC611 `sys/cmreg.h`, `sys/cm.c`, `etc.sun4/vbutil`;
  OS88 pp. 5-6; VMEPH; P627; P865; TB92 p. 1 (board revision); manual
  §§3.3, 10.2, 12.1.

### Chapter 20. The control store and cold boot {#cold-boot}

- **Question:** How is the sequencer's program loaded, and what happens
  between switching on and running the first user program?
- **Needs:** Chapter 19.
- **Sections:** the writable control store; the image file and its two
  layouts (for WTL3164 machines and the rest); loading through the
  control-store window; starting the sequencer; the cold-boot sequence
  step by step, as observed under emulation; warm boot.
- **Figures:** own: `two-layouts.svg`, `cold-boot-steps.svg`.
- **Main sources:** research survey §§6, 11, 13, 22, 35, 46; ARC611
  `coldboot-paris`, `paris-ucode.cs`; TS87 p. 30; UG61 p. 71; manual
  §§10.3, 16.4, 16.6.

## Part VI. Software

### Chapter 21. Paris and virtual processors {#paris}

- **Question:** What did the CM-2 look like to a programmer at its lowest
  public level, and how did one physical processor pretend to be many?
- **Needs:** Chapters 2 and 17.
- **Sections:** Paris as a library; VP sets and geometries; fields on the
  heap and the stack; flags in memory; naming of operations; how Paris
  maps onto the hardware; floating-point behaviour; safety checking.
- **Figures:** own: `vp-layout.svg` (four virtual processors in one
  processor's memory, synthetic, laid out as vp-mechanism.lisp lays out fields, with a send address).
  Crop: `paris-s-add`, PARIS60 p. 105 (the S-ADD dictionary page), box
  0.165 0.135 0.905 0.905.
- **Main sources:** TS90 ch. 9 (pp. 79-87); PARIS60, with the Paris 6.1
  release notes bound in at PDF pp. 699-712; PRN51; IMP pp. 8, 22;
  OS88 p. 8; UG61 pp. 113-115; TS87 pp. 17, 25; ARC61 tape 2, cm-optional
  `paris/vp/f6001/vp-mechanism.lisp`,
  `paris/hardware/mechanisms/f6101/new-vp-uc.lisp` and `new-vp.lisp`.

### Chapter 22. Programs inside the sequencer: IMPs and CMIS {#imps-cmis}

- **Question:** How could the front end store short programs inside the
  sequencer, and what low-level instruction set did they use?
- **Needs:** Chapters 17 and 21.
- **Sections:** IMPs and the IMP executor; the stored format; registers
  and the stack; control macroinstructions; IMP libraries; CMIS and its
  naming; a walk through one CMIS example in our own words.
- **Figures:** own: `imp-format.svg` (part of the synthetic walk-through
  IMP, written and stored). Crop: `imp-scratch-map`, IMP p. 21 (Appendix
  B, scratch memory allocation), box 0.105 0.502 0.94 0.645.
- **Main sources:** IMP; CMIS; ARC611 `include/impctl.h`, `*.ilb`,
  `cmss-imp-library-list`, `paris-ucode.mis`, `paris-ucode.cs`; ARC61
  tape 2, cm-optional `macrocode/cm2/paris/f6104/paris-ucode.mis`; RN611 p. 30; UG61 p. 127;
  BRICKNER90 p. 2; ARC61 tape 2, cm-optional
  `paris/hardware/mechanisms/f6101/new-vp-uc.lisp`, `imps/f6102/executor.lisp`,
  `interface-ucode.lisp`, `mi-io.lisp`, `uc-accessors.lisp`, `defs-uc.lisp`;
  research survey §28.

### Chapter 23. The operating environment: driver, attaching and timesharing {#driver}

- **Question:** How did users share a CM-2, and what did the operating
  system on the front end do?
- **Needs:** Chapters 19 and 21.
- **Sections:** CMOST; the device driver and indirect devices; mapping the
  registers into a program; attaching (cmattach) and partitions; the
  configuration files (the CM configuration file and the base system
  configuration); cold and warm boot from the user's side; timesharing
  and context switches; batch queues; accounting.
- **Figures:** own: `attach-flow.svg` (after OS88 p. 6). Crops:
  `os88-memory`, OS88 p. 9 (Fig. 4, memory under timesharing), box
  0.10 0.10 0.81 0.335; `os88-shared`, OS88 p. 10 (Fig. 5, the shared
  control structure), box 0.14 0.115 0.81 0.545.
- **Main sources:** OS88; UG61 chs. 2-3 and p. 185; RN611; ARC611
  `sys/cm.c`, `sys/cmioctl.h`, `sys/cmacct.h`, `sys/cmreg.h`,
  `sys/MAKEDEV.cm`, `include/timeshare.h`; ARC61 tape 2, cm-optional
  `paris/hardware/common/f6101/common-ucode-uc.lisp`; TS90 pp. 21-25;
  for the configuration files IG61 pp. 6-8, 14-15, SUM61 p. 6, ARC61
  tape 1, cm-required `configuration/sample-configuration.lisp`, and
  ARC611 `install/install-cm-bss`, `etc.sun4/cm-update-config`,
  `etc.sun4/coldboot-paris` (through manual §16.6); BUG612 for the known
  problems of release 6.1.2.

### Chapter 24. The languages: *Lisp, C* and CM Fortran {#languages}

- **Question:** What did programs for the CM-2 look like, and how did the
  compilers turn them into machine operations?
- **Needs:** Chapters 6, 21 and 22.
- **Sections:** *Lisp and parallel variables; C* and shapes; CM Fortran
  and Fortran 90 arrays; the fieldwise compiler (through Paris); the
  slicewise model and PEAC (P818); the convolution compiler (TGF);
  simulators.
- **Figures:** own: `fieldwise-vs-slicewise.svg`, `stencil.svg`. Crop: TGF
  p. 2, box 0.20 0.33 0.36 0.432, dpi 300 (the second grid: several
  five-point stencils, with wraparound).
- **Main sources:** TS90 chs. 3-6 (pp. 31-60); TS87 pp. 8, 29, 40-41;
  P818 cols. 2-24; TGF; UG61 pp. 82-86, 158; PRN51 pp. 16, 19.

### Chapter 25. Libraries and diagnostics {#libraries}

- **Question:** What came with the machine besides the compilers, and how
  did a site check that the hardware worked?
- **Needs:** Chapter 24.
- **Sections:** CMSSL; graphics and visualization; the CM File System from
  the user's side; cmverify and the diagnostic set.
- **Figures:** none.
- **Main sources:** TS90 chs. 2, 7-8; UG61 pp. 84-86, 145-149; RN611
  pp. 13, 27, 30-32; ARC611 `microcode-cm2` (the IMP libraries),
  `etc.sun4/vbutil`; ARC61 tape 2, the diagnostics directories; manual
  §§18, 21 and, for what the diagnostics' expected values show,
  §§5.6, 9.1, 12.1.

### Chapter 26. One program, from source to nanoinstructions {#example}

- **Question:** If we follow one small program all the way down, what
  happens at each level?
- **Needs:** all earlier chapters.
- **Sections:** a synthetic C* fragment written for this book; the Paris
  calls a compiler would make; the FIFO words; the dispatch; the microcode
  loop over bits and virtual processors; the nanoinstructions; the
  answer coming back. Every level labelled synthetic where it is ours.
- **Figures:** own: `all-the-way-down.svg`.
- **Main sources:** the chapters it draws on; TS90 pp. 45-48, 91, 93;
  TS87 p. 17; PARIS60 dictionary pages for the calls used; OS88 pp. 3,
  8-9; IMP pp. 8, 19, 22; ARC61 tape 2, cm-optional
  `paris/vp/f6001/vp-mechanism.lisp`,
  `paris/hardware/mechanisms/f6101/new-vp.lisp`, `new-vp-uc.lisp` and
  `paris/hardware/news-scan/f6100/global-count-enum-uc.lisp`.

## Part VII. How we know

### Chapter 27. Sources and archaeology {#archaeology}

- **Question:** Where does everything in this book come from, and how was
  the hidden part of the machine reconstructed?
- **Needs:** Chapter 20.
- **Sections:** documents and where they survive; recovered software on
  tape images; reading compiled Lisp files; decoding the microcode image
  (parity, two layouts); the G1 checks on the microword layout; running
  the cold boot under emulation; what we never copy, and why.
- **Figures:** own: `parity-grouping.svg`, `g1-checks.svg`.
- **Main sources:** research survey; docs/research-methods.md; manual
  §§15, 16.6, 22 and its References (ARC61's three readings, the leads to
  read).

### Chapter 28. What we still do not know {#open-questions}

- **Question:** Which parts of the machine remain unknown, and what might
  settle them?
- **Needs:** Chapter 27.
- **Sections:** the open questions of manual §22 in plain words, each with
  its best lead.
- **Figures:** none planned.
- **Main sources:** manual §22; research survey §14, §28; for question
  19, ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp` and
  `imps/f6102/memory-accessors.lisp`, and ARC611
  `microcode-cm2/fpu-utility-imps.ilb`; for question 27, manual §11.4;
  for question 29, manual §16.6 and research survey §37.

## Appendices

### Appendix A. Microword reference {#app-microword}

- **Question:** Every field of the 128-bit microword, with its bits,
  codes and sources, in one place.
- **Main sources:** `research/microword-fields.txt`; manual §8.3.

### Appendix B. Nanoinstruction formats {#app-nano}

- **Question:** What does each of the eight Beta chip cycles carry, and
  what do the SPRINT and floating-point instruction parts look like?
- **Main sources:** BETA p. 7; CMIS; rev-4-uwdefs.

### Appendix C. Register maps {#app-registers}

- **Question:** Where is each register of the machine described, in this
  book and in the manual, which keeps the bit layouts?
- **Main sources:** manual §§3.3, 4.3, 5.7, 5.8, 6.2, 8.5, 10.2, 10.3,
  13.3; companion §§2.8, 2.10, 4.3.

### Appendix D. Timeline {#app-timeline}

- **Question:** When did each document, chip and release appear, as far as
  the sources date them?
- **Main sources:** the dates of CHIP83, BETA, DEF5, TS87, SEQSCH, FPALG,
  VAS87, HA88, TR88, PRN51, IMP, TS90, PARIS60, UG61, RN611 and the
  patents.

### Appendix E. Key numbers {#app-numbers}

- **Question:** The machine's main quantities, each with its source.
- **Main sources:** manual Appendix A.

## Term introduction map

Each technical term is explained once, at its defining use in the chapter
named here, and listed in the glossary from that definition. "Id" is what
the chapters write in `data-term`. "Also matches" lists other spellings
the build looks for when it checks that no chapter mentions a term before
the reader has met it; plurals are matched automatically. Terms for
planned chapters are a plan: they may move when the chapter is written.
STYLE.md section 7.1 says how to use, add and move rows.

| Term | Id | Introduced in | Also matches |
|---|---|---|---|
| bit | bit | big-idea | |
| processor | processor | big-idea | |
| memory | memory | big-idea | |
| instruction | instruction | big-idea | |
| microsecond | microsecond | big-idea | |
| serial computer | serial-computer | big-idea | |
| data parallel | data-parallel | big-idea | data parallelism, data-parallel |
| SIMD | simd | big-idea | |
| sequencer | sequencer | big-idea | |
| processor array | processor-array | big-idea | |
| bit-serial | bit-serial | big-idea | |
| word | word | big-idea | |
| floating-point unit | fpu | big-idea | FPU |
| router | router | big-idea | |
| NEWS grid | news-grid | big-idea | |
| virtual processor | virtual-processor | big-idea | |
| VP ratio | vp-ratio | big-idea | |
| CM-1 | cm-1 | big-idea | |
| CM-2a | cm-2a | big-idea | |
| CM-200 | cm-200 | big-idea | |
| front end | front-end | big-idea | front-end computer |
| FEBI | febi | big-idea | front-end bus interface |
| Nexus | nexus | big-idea | |
| sequencer section | sequencer-section | big-idea | |
| partition | partition | big-idea | |
| I/O | io | big-idea | input and output |
| DataVault | datavault | big-idea | |
| framebuffer | framebuffer | big-idea | |
| Paris | paris | big-idea | |
| microcode | microcode | big-idea | |
| nanoinstruction | nanoinstruction | big-idea | |
| processor chip | processor-chip | one-bit-processor | Beta chip |
| node | node | one-bit-processor | |
| bit address | bit-address | one-bit-processor | |
| field | field | one-bit-processor | |
| binary number | binary | one-bit-processor | binary |
| least significant bit | lsb | one-bit-processor | low-order bit |
| ALU | alu | one-bit-processor | arithmetic logic unit |
| truth table | truth-table | one-bit-processor | |
| hexadecimal | hexadecimal | one-bit-processor | hex |
| flag | flag | one-bit-processor | |
| latch | latch | one-bit-processor | |
| cycle | cycle | one-bit-processor | clock cycle |
| LOADA | loada | one-bit-processor | |
| LOADB | loadb | one-bit-processor | |
| STORE | store-cycle | one-bit-processor | |
| carry | carry | one-bit-processor | |
| context flag | context-flag | one-bit-processor | |
| C latch | c-latch | one-bit-processor | |
| two's complement | twos-complement | one-bit-processor | |
| overflow | overflow | one-bit-processor | |
| megahertz | megahertz | one-bit-processor | MHz |
| nanosecond | nanosecond | one-bit-processor | |
| DRAM | dram | memory | |
| page fault | page-fault | memory | DRAM page |
| refresh | refresh | memory | |
| parity | parity | memory | parity bit |
| check bit | check-bit | memory | |
| ECC | ecc | memory | error-correcting code |
| syndrome | syndrome | memory | |
| register | register | memory | |
| RUG | rug | memory | |
| chip select | chip-select | memory | |
| bounds checking | bounds-checking | memory | |
| LOADI | loadi | bit-serial-arithmetic | |
| constant operand | constant-operand | bit-serial-arithmetic | |
| shift-and-add multiplication | shift-and-add | bit-serial-arithmetic | |
| binary point | binary-point | floating-point | |
| floating-point number | floating-point-number | floating-point | |
| exponent | exponent | floating-point | |
| significand | significand | floating-point | mantissa |
| normalization | normalization | floating-point | normalizing |
| hidden bit | hidden-bit | floating-point | |
| IEEE 754 | ieee-754 | floating-point | |
| single precision | single-precision | floating-point | |
| double precision | double-precision | floating-point | |
| exponent bias | bias | floating-point | biased exponent |
| rounding | rounding | floating-point | |
| infinity | infinity | floating-point | |
| NaN | nan | floating-point | |
| underflow | underflow | floating-point | |
| denormal | denormal | floating-point | denormalized number |
| fieldwise | fieldwise | sprint | |
| slicewise | slicewise | sprint | |
| slice | slice | sprint | |
| SPRINT | sprint-chip | sprint | |
| transposer | transposer | sprint | |
| memory bus | memory-bus | sprint | Mbus |
| float bus | float-bus | sprint | Fbus |
| bypass register | bypass-register | sprint | |
| conditionalization register | conditionalization-register | sprint | |
| status transposer | status-transposer | sprint | |
| companion transposer | companion-transposer | sprint | |
| indirect addressing | indirect-addressing | sprint | |
| pipeline | pipeline | sprint | |
| WTL3132 | wtl3132 | weitek | |
| WTL3164 | wtl3164 | weitek | |
| static instruction part | static-part | weitek | |
| dynamic instruction part | dynamic-part | weitek | |
| multiply-add | multiply-add | weitek | |
| hypercube | hypercube | hypercube | Boolean n-cube |
| hypercube dimension | hypercube-dimension | hypercube | |
| router node | router-node | hypercube | |
| cube wire | cube-wire | hypercube | hypercube wire |
| flipper | flipper | hypercube | |
| cube swap | cube-swap | hypercube | |
| relative address | relative-address | router | |
| petit cycle | petit-cycle | router | |
| message combining | combining | router | |
| referral | referral | router | |
| geometry | geometry | news | |
| Gray code | gray-code | news | |
| NEWS order | news-order | news | |
| send order | send-order | news | |
| prefix operation | prefix-operation | scans | scan operation |
| reduction operation | reduction | scans | |
| spread operation | spread | scans | |
| global result bus | global-result-bus | scans | |
| global OR | global-or | scans | |
| I/O line | io-line | io | |
| CMIO bus | cmio-bus | io | |
| I/O controller | io-controller | io | CMIOC |
| CM File System | cmfs | io | CMFS |
| microprogramming | microprogramming | bit-slice | microprogrammed |
| microinstruction | microinstruction | bit-slice | |
| control store | control-store | bit-slice | |
| micro-PC | micro-pc | bit-slice | microprogram counter |
| bit-slice chip | bit-slice | bit-slice | |
| Am2901 | am2901 | bit-slice | IDT49C402, IDT49C402A |
| Am2910 | am2910 | bit-slice | IDT49C410, IDT49C410A |
| subroutine | subroutine | bit-slice | |
| loop counter | loop-counter | bit-slice | |
| pipeline register | pipeline-register | bit-slice | |
| FIFO | fifo | sequencer-board | |
| D-bus | d-bus | sequencer-board | |
| Y-bus | y-bus | sequencer-board | |
| literal field | literal-field | sequencer-board | |
| branch-address bus | branch-address-bus | sequencer-board | |
| condition multiplexer | condition-mux | sequencer-board | |
| dispatch register | dispatch-register | sequencer-board | |
| scratch RAM | scratch-ram | sequencer-board | |
| MADDR | maddr | sequencer-board | |
| PAL | pal | sequencer-board | |
| microword | microword | microword | |
| clock tick | clock-tick | timing | high-speed tick |
| CM clock | cm-clock | timing | |
| microcycle | microcycle | timing | |
| performance monitor | performance-monitor | timing | |
| macroinstruction | macroinstruction | dispatch | |
| dispatch code | dispatch-code | dispatch | |
| dispatch cycle | dispatch-cycle | dispatch | |
| dispatch table | dispatch-table | dispatch | |
| entry point | entry-point | dispatch | |
| trap | trap | traps | |
| trap vector | trap-vector | traps | |
| breakpoint | breakpoint | traps | |
| CM exception | cm-exception | traps | |
| HBUS | hbus | febi | |
| UCSR0 | ucsr0 | febi | |
| writable control store | wcs | cold-boot | WCS |
| cold boot | cold-boot | cold-boot | |
| warm boot | warm-boot | cold-boot | |
| primary layout | primary-layout | cold-boot | |
| alternate layout | alternate-layout | cold-boot | |
| VP set | vp-set | paris | |
| heap field | heap-field | paris | |
| stack field | stack-field | paris | |
| send address | send-address | paris | |
| field ID | field-id | paris | |
| safety checking | safety-checking | paris | |
| IMP | imp | imps-cmis | |
| IMP executor | imp-executor | imps-cmis | |
| CMIS | cmis | imps-cmis | |
| CMOST | cmost | driver | |
| device driver | device-driver | driver | |
| indirect device | indirect-device | driver | |
| timesharing | timesharing | driver | |
| context switch | context-switch | driver | |
| batch queue | batch-queue | driver | |
| *Lisp | star-lisp | languages | |
| C* | c-star | languages | |
| CM Fortran | cm-fortran | languages | |
| C* shape | shape | languages | |
| parallel variable | parallel-variable | languages | pvar |
| PEAC | peac | languages | |
| convolution compiler | convolution-compiler | languages | |
| CMSSL | cmssl | libraries | |
| cmverify | cmverify | libraries | |
| fasl file | fasl | archaeology | |
| SHA-256 | sha-256 | archaeology | |
| OCR | ocr | archaeology | |

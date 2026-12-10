# Array design

The array side is the half of cm2 that the sequencer drives: the processor
chips and their memory, with SPRINT, the FPUs, the router and the cube
wires attached to them. This document specifies the processor chips, which
Thinking Machines' chip specification calls the Beta chip, and their
memory with its error checking; the frame into which every other
array-side part plugs; the sense outputs through which the array side
answers the sequencer, with their latencies; the two engines that model
the chips, a scalar reference engine and a packed engine that must equal
it bit for bit; how the packed engine is sharded across threads and fused
across bundles without changing a result; and cm2's own test-program
format, through which the array side is tested without a sequencer. The
key idea is one step per cycle bundle, always of the same shape: decode
the bundle into the actions it selects, once per group of sections whose
records agree, and reduce each section's chip select to what it addresses
in that section; let every part compute what it drives, resolve each
shared bus in one place and in a fixed order, let every part compute its
next state from the state before the cycle and the resolved buses, and
commit. Every gap in the sources leaves that step as either a modeled stop
or a registered inference, so no gap is silent.

Decisions every reader must know:

- **The array side is one clocked component.** Processor chips, memory,
  SPRINT, the FPUs, the router and the cube wires share the memory bus and
  the cube wires within a cycle, so design §3's two-phase rule applies to
  the array side as a whole, and inside it each bundle is one step:
  decode, drive, resolve, receive, commit, with the memory lanes resolved
  before the buses that depend on them (section 6.1; decision D22 in
  design §15).
- **One decoder.** INSTR's bit layout lives in one table, each row cited
  to BETA p. 7. The decoder, the test-program encoder and the trace
  renderer read it; engines see only the decoded cycle and the action
  entries it selects (section 5.2, invariant I1).
- **One driver per memory lane, and only declared drivers.** A memory pin
  that a write enable selects with no driver, or that two parts drive, is
  a modeled stop. SPRINT's stores, ROUTE's half-word writes and a
  STORE all meet the same rule, and a part that drives any bus its
  action does not declare makes the array fail (sections 6.1, 6.6,
  invariant I3).
- **Each section executes its own sequencer's record.** Every sequencer
  of a machine of several sections drives its own section, from its own
  datapath as well as its microword, and the 1991 software gives the sections
  different chip selects and INSTR words in the same word. The bundle
  therefore carries every array-facing field once per section, as a
  section record in three parts: the cycle fields, from which the
  decoded cycle is computed; the chip select, which only
  `selected_chip()` reads, for its own section; and three inference
  masks, which are no hardware value and serve only the recording of
  inferences. Beside the records the bundle carries the mask of the
  sections it clocks, and a section outside it does not step. Clocked
  sections whose cycle fields agree, the normal case even while their
  chip selects or masks differ, share one decoded cycle; when they
  differ, each group of sections runs on its own cycle, on the parallel
  path as on the serial one. Only the cube wires join sections, and the
  router's traffic travels on them (sections 5.1, 5.2, 6.1, 6.13;
  invariant I14; `design-router.md` §3.1).
- **Check bits are stored, and clean memory costs nothing.** Memory keeps
  each chip's six check bits with its 16 data bits. The packed engine
  stores them as their difference from the check bits of the stored data,
  which is zero for every word written in ECC mode, so the common path
  computes no ECC (sections 5.5, 12.2).
- **Fixed sense latencies, defined in one table** (section 6.10). The
  global latency is the one the 1991 microcode relies on. The read-data
  latency is the reading under which every 1991 routine gets the word it
  expects, although most routines wait one cycle longer; it and the error
  latency are labelled inferences, recorded whenever a sample depends on
  them.
- **Two engines, one definition.** The scalar reference engine is the
  definition. The packed engine, its 128-bit vectors, sharding, fused
  kernels, the flipper shortcut and the decode memo are registered fast
  paths, each defined as equal to its reference and each with an off
  switch (sections 6.11 to 6.14, 6.18, 7.5).
- **The packed engine takes a bundle in one pass when the step bus by
  bus would call no rows or drive hook.** The one-pass step computes the
  chips' drives of the memory lanes, the instruction bus and the global
  lines, their resolution and the chips' receive in one pass, and calls
  every other owner's receive as the step bus by bus does. It does not
  fold the cube pins: in a bundle that latches it runs their drive and
  resolution through `step_bus()`, the function the step bus by bus runs
  every bus with, before any receive, so NEWS, cube swaps and the
  router's wire sends take the one pass too. It takes a bundle in which
  no part gives per-node rows and no part declares a bus, and whose
  chips declare no drive of a folded bus that reads a part's values and
  close the lane rule. A part's receive or a chip's cube send may read
  the resolved lanes only where no clocked section drives or writes a
  memory lane. Every lane then carries the stored word, which both
  steps take from one function: the step bus by bus overlays the
  drivers on it, and the one pass calls it before the cube pins and the
  receives, as SPRINT's loads from memory and a send of R loaded in the
  same cycle need. The test negates the predicates that decide those
  calls and the lanes' drivers on the step bus by bus, through the same
  functions, so the two steps compute the same bundle by construction
  (section 6.12; invariant I20; decision D36 in design §15).
- **Each fact is computed once, at the scope of its inputs.** The
  decode never sees MADDR, which reaches a cycle only as its row, nor
  any configuration but a copy frozen at creation, so the decode memo
  serves every record whose other cycle fields repeat. What a section's
  select entry decides is computed once per decoded cycle and select
  class in a bundle, and only the selection once per section. The
  step's bookkeeping visits what masks name, and a STORE makes one pass
  over its words (section 6.18; invariant I19; decision D35 in design
  §15).
- **Unmodeled parts stop; absent parts are silent.** When a bundle needs
  a part the machine has but a build does not model, to read its state or
  let it drive a bus, the bundle raises a modeled stop; an action that
  would change only that part's own state is skipped, since nothing can
  observe it. A part the configuration leaves out behaves as the
  hardware does without it. The matrix board, whose registers every cold
  boot writes, is a small part with a bounded model (section 7.2).
- **Every gap is a stop or a registered inference.** Inferences live in
  one core table, as fast paths do (design §1.2). The array records each
  one when a result depends on it, as the bundle that rests on it
  executes, so a bundle discarded after a stop records nothing, and
  strict mode turns it into a stop (sections 5.2, 5.7, 7.4).
- **The record is sealed behind one reader.** Work outside the steps,
  such as the front end's readings, records through one recorder, which
  drains the queue first and writes the entry at the next cycle to
  issue, so the entry follows the bundles issued before it, as in
  lockstep. The array owns the record, in a part whose type only
  `array.c` defines, and its one reader refuses while a bundle is
  queued, so every read comes after the queued bundles have recorded
  (sections 7.1, 7.4, invariant I16).
- **A trace sink changes only where the queue is empty.** Attaching
  drains the queue before the sink is installed, and detaching, or
  destroying the array with a sink attached, drains it through the sink
  before the sink is removed. Every bundle that executes therefore
  reaches the sink that was attached when it was issued, as in lockstep,
  and a trace is
  the same with run-ahead on and off (sections 5.9, 7.1, invariant I17).
- **A stop cannot be skipped, by construction.** A stop can be raised
  only by an action entry that declares it, and whether a bundle may stop
  is derived from the entries it selects. Only node-local cycles that
  cannot stop run in parallel or fused, every cross-chip output is an
  order-independent reduction, and a part whose declarations are wrong
  makes the array fail loudly (sections 6.1, 6.13, 7.3; invariants I6,
  I13).
- **Where the 1991 software and the 1987 specification differ, the
  design follows the software.** The 6.1.04 microcode sets instruction
  bits that BETA requires to be 0 and issues a reserved RUG combination in
  words that write nothing, and the 1991 flipper table gives seven of
  BETA's setting names other settings. The design follows the software and
  labels each reading (section 16.2).

## 1. Context

### 1.1 The problem

cm2 models the CM-2 bit for bit (design §1.2). Every change to array-side
state is caused by a cycle bundle passing through the one nanoinstruction
interface (design §4.1), and the array side answers only through sense
outputs that are pure functions of the bundles issued before them (design
§4.2). The architecture leaves to this document what the processor chips
do with each bundle, the bit layouts they decode, which sense outputs they
produce and with which latencies, the engines, and the arguments that
sharding and fusion cannot change a result (design §14). It also settles
four questions the architecture defers here: the latency of an
array-raised error (design §4.2), the latency of each sense output (design
§4.2), which chip of a node supplies which half of the node's 32-bit word
(design §5.1), and the nanoinstruction semantics with their sources
(design §5.3).

The sources are good for the chip and thin around it. Thinking Machines'
chip specification (BETA, revision 139, 19 January 1987) gives the
opcodes, the instruction-bit layout of every cycle, the latches, the RUG
registers, the flipper, the ECC code and the pins. The CMIS manual, the
1991 chip definitions on the CMSS 6.1 tape and the 1991 microcode show how
the software used the chip, and where the software and the specification
disagree, the software is what ran on the machines. The processor boards
and their timing are known only through the sequencer schematics and the
microcode's habits. This document keeps the three kinds of evidence apart:
what a source states, what the software shows, and what is inferred.

### 1.2 Where it sits

The array side sits below the nanoinstruction interface (design §3). This
document refines these parts of the architecture:

| Design section | Refined here |
|---|---|
| §1.2 correctness: gaps in the sources | the stop reasons and the array's inferences (sections 5.7, 9.2, 16.2); the inference registry (section 7.4) |
| §1.3 machine identity | the processor-chip kind, test-program machines, array state in snapshots (sections 5.10, 7.7, 7.8) |
| §2.4 untrusted input and guest actions | guest-derived indices (section 10.2), the test-program parser (sections 5.8, 10.3), restore (section 7.1), the memory budget (section 10.4) |
| §3 structure and two-phase clocking | the array side as one clocked component, and the step (section 6.1) |
| §4.1 the bundle | the array-facing fields, once per section, and their owner parts (section 5.1); the decoder (section 5.2) |
| §4.2 sense outputs and synchronization | the outputs and their latencies, the one draining accessor, error marking (sections 6.10, 7.1, 7.3) |
| §4.3 test programs | the format, parser and runner (sections 5.8, 7.6) |
| §5 processor array | memory and check bits, address reduction, processor state, the engines, sharding and fusion (sections 5.3 to 5.5, 6.11 to 6.14) |
| §7 communication | the chip side of the cube wires, the flipper, the global line; the router's hooks (sections 6.5, 6.9, 6.10, 7.2) |
| §8.3 idle skipping | the array's quiescence horizon (section 6.15) |
| §9.2 Nexus | a section record and read data per section, every section of a ganged partition stepping in the same cycle (sections 5.1, 6.1, 7.3) |
| §9.4 configuration | the `chip` key (section 7.7) |
| §12 verification | the array's test plan (section 11) |
| §13 performance | the array's cost model and benchmarks (section 12) |

It depends on documents that own adjacent decisions:
`design-microword.md` (the field table the bundle is generated from, and
the producer's side of MADDR and chip-select timing), `design-sequencer.md`
(sampling, the error latch, run-ahead, idle skipping), `design-router.md` (the
router, the cube-wire topology, NEWS), `design-sprint-fpu.md` (SPRINT's use
of the memory bus and of INSTR), `design-snapshot.md` (snapshot and binary
trace formats), `design-timing.md` (costs), `design-febi.md` (the
configuration format) and `design-partitions.md` (the clocked mask,
section placement and ganged sequencers).

### 1.3 Terms

- **Bundle**: the array-facing fields one microword issues (design §4.1).
  The bundle of cycle k is the one issued by the microword executed in
  cycle k.
- **Cycle**: one microcycle. The array executes the bundle of cycle k
  during cycle k+1, because a word's nanoinstruction reaches the array
  after the clock edge that ends the word's cycle (companion §2.5). This
  document numbers everything by issue cycle: "the effect of bundle k" is
  the effect of the array cycle that executes it.
- **Step**: the array side's execution of one bundle (section 6.1).
- **Part**: a component of the array side with its own model: the chips
  with their memory, SPRINT, the FPUs, the router, the cube wires, the
  matrix board (the processor boards' own registers), the direct CM
  read/write path, the I/O system.
- **Action**: an entry of one of the decoder's tables that a bundle
  selects. It says what the cycle does to one kind of state and declares
  what else follows from it: the stops and error codes it can raise, the
  buses it drives, the part it involves, and whether it stays within
  each node (section 5.2).
- **Bus**: a set of shared lines that a step resolves as a whole
  (section 6.1): the three groups of memory lanes (LO, HI and check), a
  section's instruction bus in a READ or a register read, the chips'
  cube pins and their global pins.
- **Chip**, **node**, **section**: a processor chip holds 16 processors; a
  node is two chips, 32 processors, the width of a memory word as SPRINT
  sees it (manual §5.2); a section is the set of chips one sequencer
  drives (manual §3.2), at most 16,384 processors. A reference to a part
  of this document always carries a number ("section 6.10"); "section"
  without a number is the machine's.
- **Partition group**: the sections whose sequencers one group host
  operation drives together (decision D25); the bundle names each
  clocked section's (section 5.1). It is distinct from a group of
  sections whose records agree, which share a decoded cycle.
- **Physical chip address**: a chip's number in the whole machine, the
  array's first chip, `first_chip`, plus the chip's index in the array,
  as the 1991 software computes chip-select values (section 6.8).
- **Even and odd chip**, **cube group**: a node's even and odd chips are
  its chips 2n and 2n + 1, by index (section 5.5). The two groups of
  chips that CUBE-CNTL calls even and odd are the **cube groups**, here
  the **even-parity group** and the **odd-parity group**: a chip's group
  is the parity of the number of 1s in its physical chip address
  (inference `cube-chip-parity`, section 6.9). The two splits differ: in
  an array that starts at chip 0, chips 2 and 3 form a node whose
  even chip, 2, is in the odd-parity group.
- **Section record**: the array-facing fields of a bundle as one section's
  sequencer drives them (section 5.1); a bundle holds one per section. A
  record has three parts: its **cycle fields**, every field but chip
  select, from which the decoded cycle is computed; its chip select; and
  its three **inference masks**, `provenance`, `inferred` and `seq_marks`,
  which are no hardware value and which nothing reads but the step's
  recording of inferences. Two records **agree** when their cycle fields
  are equal, whatever their chip selects and masks; sections **differ**
  when their records do not agree.
- **Selection**: what a section's chip select addresses in that section,
  a chip, a board or nothing, with the select table's entry for it
  (sections 5.2, 6.8).
- **Select class**: which of the select table's three entries a
  selection takes, from whether it names a board and the cycle's
  opcode. The **class facts** are what a section's actions decide once
  its class is known, computed at issue once per pair of decoded cycle
  and class in a bundle (section 6.18).
- **Static decode**: everything decode writes into a cycle but its row,
  selections, group and issue cycle, computed from the cycle fields with
  MADDR set to 0. The **decode memo** keeps the static decodes of recent
  records (section 6.18).
- **Section-wide**: state that only bundle fields and constants load,
  such as ALU-SUM, which the model therefore holds once per section
  (section 5.3).
- **Node-local**: a cycle whose effect on each chip depends only on the
  state of that chip's node, the bundle and that node's memory lanes
  (section 6.13).
- **Lane**: one of a chip's 22 memory pins: 16 data lanes, one per
  processor, and 6 check lanes. The data lanes form two halves, pins 0-7
  (LO) and pins 8-15 (HI). "Lane" means a memory pin and nothing else.
- **Row** and **plane**: one bit address across every processor of the
  machine (design §5.1), and a latch or flag held in the same layout.
- **Mode**: ECC mode or parity mode, chosen per chip and cycle
  (section 6.6).
- **Sense output**: a value the array side reports to the sequencer
  (design §4.2). An output has **latency L** when a sample taken in cycle
  M depends only on bundles issued at or before cycle M−L.
- **Modeled stop** and **inference**: design §1.2. A modeled stop halts
  the machine before the stopping bundle takes effect.
- **Unmodeled part**, **absent part**: section 7.2.
- **Marks**: `may_stop`, `may_raise_error` and node locality, derived for
  each bundle from the actions it selects (section 7.3).
- **Deviation**: the XOR of a word's stored check bits and the check bits
  ECC mode computes from its stored data (section 5.5).
- **Written bit**: a section's record that every element of an item has
  been loaded since power-up. A step sets it from its *coverage*, the
  elements its loads reached, each load reaching its *extent*
  (section 6.4).
- **Audit**, **quiet**, **kept window**, **token**, **row match**,
  **quiet repeat**: section 6.17.
- **Reference engine**, **packed engine**, **fast path**, **shard**,
  **fused kernel**: sections 6.11 to 6.14 and 7.5.
- Source tags (BETA, CMIS, SEQSCH, TS87, TS90, ARC61, ARC611) are the
  manual's (section 17). Page numbers are PDF pages of the copies the
  manual identifies, as the manual cites them; SEQSCH is cited by sheet.

### 1.4 What it builds on

This design reuses:

- the bundle and its generation from the field table (design §4.1, §8.2;
  `research/microword-fields.txt`);
- the fast-path registry and the harness that toggles every registered
  fast path under every test (`include/cm2/fastpath.h:37-76`,
  `src/core/fastpath.c:18-27`, `tests/harness.h:3-16`);
- the status and error interface (`include/cm2/error.h:27-38`);
- the resource budget (`include/cm2/budget.h:27-69`);
- the platform layer's VM reservation and threads
  (`src/platform/platform.h:34-76`);
- the configuration model, whose key table drives the parser's and the
  validator's checks (`include/cm2/config.h:86-99`,
  `src/core/config_keys.h:3-13`);
- the manual's account of the chip and its memory (manual §4, §5, §7.3,
  §7.6) and the companion's account of what the sequencer drives
  (companion §2.5, §2.12, §3.9, §3.11);
- the research tool `research/ucdecode.rb`, for the microcode count of
  host measurements §3, and the research survey's checks of the 1991
  definitions and the 6.1.04 image (research survey §19).

### 1.5 Scope

In scope: the chips (all eight cycles, the latches and flags, the RUG
registers the chip owns, the flipper, the memory port with ECC and parity,
error detection and reporting, chip selection), the memory, the step and
the part hooks, the matrix board's registers as far as the 1991 cold boot
uses them (section 7.2), the sense outputs, the engines, sharding and
fusion, test programs, traces, and the array's `cm2-bench` workloads.

Out of scope, with their owners: the router's internals and ROUTE beyond
the chip's pins, which chips the cube controls reach, the cube-wire
topology and NEWS geometry (`design-router.md`); SPRINT, the FPUs and
their use of the memory bus (`design-sprint-fpu.md`, `design-fpu.md`);
the matrix board's
configuration memory and its forced parity errors, and the direct CM
read/write path, which stop here and which `design-matrix-board.md`
covers (section 7.2); the I/O system and its framebuffer beyond their
place among the parts (`design-framebuffer.md`); how the sequencer forms
bundles, samples sense outputs and decides traps (`design-microword.md`,
`design-sequencer.md`); costs (`design-timing.md`); binary snapshot and
trace formats (`design-snapshot.md`).

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| F1 | Execute every bundle as the processor chips do, for all eight CM opcodes, each behavior cited to its source or labelled an inference. |
| F2 | Decode INSTR by BETA p. 7's layout through one table, which engines, test programs and traces share. |
| F3 | Model memory with data and check bits per chip and address: ECC and parity modes, single-bit correction, detection of even-weight syndromes, the write enables, and address reduction to the installed size (design §5.1, §5.2). |
| F4 | Model the RUG registers the chip owns, the flipper, the error registers, the error pin and chip selection; hand accesses to router-owned registers to the router, and accesses to the processor boards' registers to the matrix-board part. |
| F5 | Report each section's global lines, read data and error lines with fixed latencies (section 6.10), through one draining accessor (design §4.2). |
| F6 | Provide the scalar reference engine and the packed engine; the packed engine equals the reference at every bundle for every fast-path set. |
| F7 | Shard the packed engine across threads and fuse recognized bundle runs without changing any observable result. |
| F8 | Turn every control gap into a modeled stop and every data gap into a registered inference recorded when exercised; in strict mode, stop at each exercised inference. |
| F9 | Accept parts through hooks (router, cube wires, SPRINT with its FPUs, matrix board, direct path, I/O) and resolve the memory lanes, the instruction bus, the cube wires and the global lines from their drives, in a fixed order. |
| F10 | Read and restore every state element through checked accessors, for tests, snapshots and the native API. |
| F11 | Run cm2 test programs: parse, execute, check expectations, and report each failure with its file and line. |
| F12 | Trace executed bundles in test-program syntax, the same with run-ahead on and off from a sink's attachment to its detachment (sections 5.9, 7.1, invariant I17). |
| F13 | Report the quiescence horizon (design §3) and mark the bundles that can raise an error or a modeled stop (design §4.2). |
| F14 | Provide `cm2-bench` workloads that measure both engines. |
| F15 | Model the matrix board's registers as far as the 1991 cold boot uses them: the status register and the bus-parity clear (section 7.2). |
| F16 | Execute each section's own record: carry every array-facing field once per section, decode once for sections whose records agree, reduce each section's chip select in that section alone, and run each section's chips on their own cycle when the records differ (sections 5.1, 5.2, 6.1). |
| F17 | Record an inference for work outside the steps at the next cycle to issue, after the bundles issued before it have executed; let the record be read only where no bundle is queued, so every read, and an attached trace, find what lockstep gives (sections 7.1, 7.4, invariant I16). |
| F18 | Audit a window of bundles, test whether a copy of a quiet window's bundle that addresses another row repeats it, and apply copies of a quiet window without executing them, equal to issuing every copy, for the sequencer's active skipping (section 6.17). |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| N1 | Bit-exactness: the engines, every shard count and fusion agree at every bundle on state, sense outputs, stops and inference records (design §1.2, §12.1). |
| N2 | Memory safety: no bundle, test program or restored state causes host undefined behavior or an access outside memory the array owns (design §2.4). |
| N3 | Speed: the packed engine, single-threaded at 8,192 processors, runs at least as many bundles per second as the real machine issues, about 5.25 million (section 12.1); section 12.3 gives the full budgets. |
| N4 | Memory: data rows as design §5.1, plus check storage of one byte per chip and address; in the packed engine both are committed on first nonzero write, and in either engine both are charged in full to the budget when the array is created. |
| N5 | Portability: C17; NEON reached only through the platform layer's SIMD header; Linux x86-64 builds with 64-bit words and no source change outside the platform layer (section 13). |
| N6 | Determinism: no host time, thread schedule or address affects a result (design §11.1). |
| N7 | Readability: the reference engine reads as a transcription of the chip specification, one cycle per function (`docs/style.md`, readability standard). |
| N8 | Test time: the array's suites in `make check` finish within 60 seconds on the primary host (section 11.4). |

### 2.3 Non-goals

- The router's internals, ROUTE beyond the chip's pins, the cube-wire
  topology and NEWS geometry (`design-router.md`).
- SPRINT and the FPUs (`design-sprint-fpu.md`, `design-fpu.md`).
- The matrix board's configuration memory and forced parity errors and
  the direct CM read/write path; bundles that use them stop (section
  7.2). The front-panel lights are built into the array side as
  observation-only state (design §1.2), and `design-panel.md` specifies
  them (section 7.2).
- Electrical behavior: line settling, the pull-up's rise time, glitches
  (design §1.4). Global samples follow the microcode's timing
  (section 6.10).
- The random contents of real latches and DRAM at power-up; the model
  starts from zero (inference `power-up-zero`, section 16.2).
- Processor-chip revisions other than the three kinds the 1991 software
  names (section 5.10).

## 3. Design overview

### 3.1 The core idea

Every bundle becomes one step, and every step has the same shape:

1. **Decode.** The cycle fields of each group of sections whose records
   agree become one decoded cycle, through the decoder's tables: the
   action entries the cycle selects and each part's decoded fields. Each
   section's chip select then becomes that section's selection, through
   `selected_chip()`, and the marks are derived from every section's
   actions. A field value with no defined meaning selects a stop entry.
2. **Drive and resolve, bus by bus, in a fixed order.** For each shared
   bus, every part computes what it drives, and one function resolves
   the bus:
   1. the memory data lanes, driven from the state before the cycle (the
      chips in STORE, RUG-R-A, RUG-R-C and, with the router's output, in
      ROUTE; SPRINT), each resolved to its unique driver or else the
      stored bit;
   2. the memory check lanes, whose drivers may also read the resolved
      data lanes (a ROUTE's check bits are computed from them);
   3. the instruction bus of each section, the cube wires and the global
      lines, whose drivers may also read the resolved memory lanes (a
      READ drives the word it reads through them).
3. **Receive.** Each part computes its next state from the state before
   the cycle and the resolved buses: latches loaded from memory, errors
   detected, registers written.
4. **Commit.** Every part commits, and the sense pipelines advance.

Two consequences carry the design. The order in which parts are evaluated
cannot change a result, because a drive reads only the state before the
cycle and the buses resolved before its own, and a receive reads only that
state and the resolved buses (design §3). And every interaction between
parts passes through a resolution function that sees every driver, so
neither a conflict nor a floating write can go unnoticed.

The chips have two engines behind one interface. The reference engine
transcribes BETA one processor at a time. The packed engine computes 64 or
128 processors per machine word with a branch-free truth-table network, a
masked-swap flipper and table-driven ECC; it shards whole blocks of nodes
across threads and fuses recognized bundle runs. Every optimization is a
registered fast path whose reference is the simpler path, so the harness
runs every test both ways.

### 3.2 Diagram

```text
   sequencer, every slot                    test-program runner
   (the reset word's too)                            |
       |                                             |
       +---------- cm2_array_issue(bundle) ----------+
                               |
                      [ bounded bundle queue ]
                               |  drained by cm2_array_observe()
                               |  or a full queue
                               v
  +------------------------------------------------------------------+
  | step(bundle)                                                     |
  |  1 decode    array_decode() once per group of agreeing records,  |
  |              selected_chip() once per section: actions, marks    |
  |  2 drive and resolve, bus by bus:                                |
  |              memory data lanes -> memory check lanes ->          |
  |              instruction bus . cube wires . global lines         |
  |  3 receive   chips (engine) . SPRINT . router . other parts      |
  |  4 commit    every part; sense pipelines advance                 |
  +------------------------------------------------------------------+
        |                     |                        |
  memory rows and       per-chip registers,      sense pipelines,
  check storage         latch and flag planes    one per section
        |                     |                        |
        +---------- cm2_array_observe(): drain, then a view ---------+
                               |
     sense samples . inspection . trace sinks . snapshots . tests
```

### 3.3 Data flow

Follow one STORE from issue to sample. The sequencer issues the bundle of
cycle k with CM opcode 3, an INSTR holding FLAGW, EDGE, CUBE and PMODE, a
MADDR and WE-CNTL 1. `cm2_array_issue()` decodes it into its actions (the
STORE entry of the opcode table, the entry for its FLAGW, the entry for
WE-CNTL 1), derives its marks, and appends it to the queue. The queue is
drained when something observes the array, for example a SAVE-GLOBAL in
cycle k+2. The step for bundle k then takes the buses in order. On the
memory data lanes, every chip computes each processor's sum and carry from
its A, B and F latches and its section's ALU-SUM and ALU-CARRY tables,
permutes the sums through its flipper, and drives each data lane with the
permuted sum where the processor's condition latch is 1 and with its C
latch where it is 0; resolution finds the chip the only driver of every
lane, with both halves enabled. On the check lanes, each chip drives the
check bits of its word in the cycle's mode. On the global lines, each chip
drives its pin from its condition and carry terms, and resolution ORs the
pins of each section half. In the receive phase each chip writes the carry
into flag FLAGW where the condition is 1 and latches its global latch, the
edge latch and its cube-select latch. The STORE declares no router use:
the step driver notes it in the section's router-pending field, and the
router applies its effect at its next action (section 6.13;
`design-router.md` §6.5). The commit stores every chip's word through
the memory write funnel, commits the latches, and puts the global lines
of bundle k into the section's pipeline, where the sample in cycle k+2
reads them.

### 3.4 Where the pieces live

```text
include/cm2/
  array.h            the array API (section 7.1)
  inference.h        the inference registry (section 7.4)
src/array/
  array.c            queue, step driver, observe and restore, sense pipelines
                     and section_clocked(), the one advance of a section's
                     clock count; the sealed part: inference record and
                     trace sink
  audit.c            audits, the row match and the quiet repeat (6.17)
  bundle_fields.c    the bundle fields the array side consumes, with owners
  instr_fields.c     the INSTR layout of each opcode, cited to BETA p. 7
  decode.c           array_decode(), array_select(): cycles, selections, stops,
                     activity cells, class facts, the marks and the decode
                     memo (6.18)
  rug.c              the RUG register map: owner, fields, access, sources
  ecc.c              check-bit tables and syndrome classes
  flipper.c          the exchanger table of BETA Table I
  ref_engine.c       the scalar reference engine
  packed_engine.c    the packed engine on 64-bit words
  packed_kernels.h   its word operations: truth tables, flipper, lanes
  packed_neon.c      the same on 128-bit vectors, where the platform has them
  packed_memory.c    rows, deviation store, commit bitmaps, write funnel
  generator.c        random machines, states and bundle streams, and the
                     engines' comparison, for the differential suite, the
                     bundle fuzzer and cm2-bench
  shard.c            shard workers, barriers, reductions
  fused.c            fused kernels and their recognizer
  board.c            the matrix-board part (section 7.2)
  testprog.c         test-program parser
  testrun.c          test-program runner
  digest.c           the array's state digest over the canonical walk
  snapshot.c         the array's section of a snapshot, over the canonical
                     walk (section 7.8)
  trace.c            trace sink rendering test-program text
src/core/
  inference.c        the inference table (section 7.4)
src/platform/
  simd.h             128-bit vector operations for the packed engine
  random.c           host random bytes, for cm2-nano's staging names
tools/cm2-nano.c     the test-program runner (section 7.6)
tools/cm2-bench.c    benchmarks, with the array workloads of section 12.4
tests/test_array_*.c unit, pinned and differential suites
tests/array/*.cm2t   test programs
tests/fuzz/fuzz_testprog.c, tests/fuzz/fuzz_bundles.c
```

## 4. Invariants

**I1. One decoder.** Every section record reaches chip semantics only as
an `array_cycle_t` that `array_decode()` produces from its cycle fields,
reading INSTR's fields through `instr_fields[]`, and as the selection
that `selected_chip()` makes of its chip select (section 5.2). The
test-program encoder, the trace renderer and the bundle disassembly of
`cm2-nano -v` read the same table.

- *Why it holds.* The engine interface takes `const array_cycle_t *` and
  never the bundle, and `array_cycle_t` carries named fields only. The
  table is the only place a bit position is written down, so a corrected
  layout is a one-row change (design §4.1).
- *What would break it.* An engine or part reading raw bundle fields; a
  shift constant for an INSTR field anywhere but the table.
- *Check.* A unit test asserts, for each opcode, that the table's fields,
  the must-be-zero bits and the don't-care bits partition bits 15:0
  exactly; an encode-decode round trip over every value of every field of
  every opcode; `make check` fails if an engine source file names the
  bundle type.

**I2. Reads see the state before the cycle.** Within a step, every value a
part computes depends only on the state before the step, the bundle and
the buses resolved before it.

- *Why it holds.* The step of section 6.1 resolves the buses in a fixed
  order. A drive reads the state before the step and the buses resolved
  before its own, and writes only its own slot; a receive reads that state
  and every resolved bus. In each range the parts' receives run before the
  chips' receive, the parts keep their next state apart from their current
  state until the commit, and nothing but the chips' receive writes chip
  state or memory before the commit. The front-panel lights' receive,
  which runs after every range's receives, reads no chip state, only the
  light inputs the chips gathered from the state before the step
  (section 6.1). The serial path writes the chips' next state into
  scratch. The parallel path writes it in place, which is
  safe for two reasons. It runs only node-local cycles (section 6.13), in
  which every 64-bit word's next value depends only on the same word of
  the inputs: a chip never straddles a word, the flipper permutes within a
  chip, and each step function reads a word before it writes it. And every
  other receive of the range has returned before the chips' receive writes
  anything, so none reads a word the chips have written. In a node-local
  cycle, the only kind the parallel path runs, `array_step_read()` serves
  only the chips of the range (section 7.2), so no receive reads a word
  of another shard either. Whatever a receive reads through
  `array_step_read()` is therefore the state before the step, on every
  path.
- *What would break it.* A drive that reads a bus resolved after its own;
  an in-place update in a cycle whose output word depends on another word,
  such as a cube-wire transfer on the parallel path; a part reading
  another part's next state; a part's receive that runs after the chips'
  receive of its range, which the step driver's one loop excludes; a
  part that writes chip state, for which its hooks have no means.
- *Check.* The reference engine computes into separate next-state copies,
  so the differential suite exposes an in-place hazard. Pinned cases read
  and write the same element in one cycle: a STORE whose write flag is
  the flag the preceding LOADA read, the RUG-W-A and RUG-W-C pipeline of
  BETA p. 11, a LOADA from the address the preceding STORE wrote, and a
  READ whose corrected word reaches the instruction bus in its own cycle.
  A node-local test part that keeps, through `array_step_read()`, R in a
  LOADB and the row's word in a STORE must see the values before the step
  on the serial and the parallel path.

**I3. One driver per lane, and only declared drivers.** In every step,
every memory lane selected by a write enable has exactly one driver,
every lane has at most one, and every driver of every bus is one that
the actions of its section declare: its cycle's and its selection's.

- *Why it holds.* One `resolve()` function per bus is the only code that
  chooses the bus's value (section 6.1). The memory lanes' function counts
  the drivers of each lane and turns "written with no driver" and "two or
  more drivers" into modeled stops before anything commits. Every
  function compares each driver with the buses its action declared, and a
  mismatch fails through `array_fail()`.
- *What would break it.* A part that writes memory outside the resolve
  phase. A part that drives a bus its decode did not declare is caught by
  the comparison.
- *Check.* Unit tests for each case: a LOADA with WE-CNTL 1 and no SPRINT
  (floating write), a STORE with a SPRINT store (conflict), a ROUTE half
  write with the chip driving the check lanes, a test part that drives an
  undeclared group (internal error); the bundle fuzz target.

**I4. One memory write funnel.** Every change to memory, from a step, a
restore or a test-program `init`, goes through its engine's write funnel,
which stores data and check representation together and keeps the commit
bitmaps and the mark summary's row bits.

- *Why it holds.* The memory stores are private to `packed_memory.c` and
  `ref_engine.c`, and their write funnels are their only writers.
- *What would break it.* A store into a row outside the funnel.
- *Check.* Restore-then-read round trips with explicit check bits; the
  differential suite, in which the reference engine stores raw check bits
  and the packed engine deviations, so a funnel that loses one diverges.

**I5. Guest-derived indices are reduced where they are formed.** The row
index is reduced by the one row accessor's mask; a section's chip-select
value becomes a chip index or a board only through `selected_chip()`, by
comparison with the physical chip addresses of that section; RUG register
numbers, flag numbers, cube-select values, WDS and WDR values, truth
tables and syndromes index tables that cover their fields' whole range
(design §2.4).

- *Why it holds.* Two checked accessors, `memory_row_index()` and
  `selected_chip()`, and tables of 2^width entries for every other field
  (section 10.2).
- *What would break it.* A table shorter than its field's range, or an
  index formed outside the two accessors.
- *Check.* A `_Static_assert` ties each table's length to its field's
  width; the bundle fuzz target runs under ASan and UBSan.

**I6. The thread count changes nothing.** For every shard count, the
packed engine produces the same state, sense outputs, stops and inference
record after every bundle as with one thread.

- *Why it holds.* Shards own disjoint ranges of whole 1,024-processor
  blocks. A bundle runs on the parallel path only when its marks say it is
  node-local and cannot stop, and both marks are derived from the action
  entries its sections select (invariant I13). The parallel path runs the
  same step functions as the serial path over each shard's blocks, a
  section at a time; a raise or a failed check there sets the shard's fail
  bit, which fails the array with `CM2_ERR_INTERNAL` after the barrier, so
  a wrong declaration fails loudly instead of skipping a stop. Per-shard
  outputs are kept per bundle and combine by OR (global and error
  lines), by AND (the coverage of loads, section 6.4), by
  unique driver per section (read data) and by union (inferences), none of
  which depends on order. Section-wide state (ALU-SUM, ALU-CARRY, the edge
  latch, the written bits, the source fields) and the mark summary are
  computed by the step driver bundle by bundle, never by a shard, and the
  driver records each bundle's inferences in issue order. The one
  machine-wide fact a run's loads and writes read, the may-deviate bit
  of a row, the driver sets before the run, with the engine's flag that
  some row may deviate, through `mark_row_may_deviate()`, for every row
  a write of the run may deviate, so a bundle reads the deviations an
  earlier bundle of its run stored (sections 6.13, 7.3).
- *What would break it.* A step function touching another shard's
  blocks; a reduction that depends on order; a shard writing
  section-wide or machine-wide state; a raise or a check that bypasses
  the step's functions; a write of a run that may deviate a row whose
  may-deviate bit the driver left clear; a shard that writes the bit or
  the engine's flag that some row may deviate.
- *Check.* Sharded against unsharded runs on random bundles at every
  shard count the machine allows up to 16 (1 to 8 at 8,192 processors, 1
  to 16 at 65,536); a test part that declares no stop and raises one must
  fail with `CM2_ERR_INTERNAL` on the serial and on the parallel path;
  the suite under ThreadSanitizer. Two pinned runs reload, in the same
  run, a row an earlier bundle wrote with a deviation. Each first
  restores the data and deviation units of the rows it uses as
  committed and sets Parity-p on every chip, so its bundles meet the
  eligibility of section 6.13, and each must equal the run with the
  path off bit for bit:
  - a parallel run of 64 bundles at 65,536 processors with eight
    shards, SPRINT modeled, in which a STORE writes row r in parity
    mode, a SPRINT memory-bus write beside a NOP reloads r two bundles
    later and a LOADA reloads it after that; `parallel-bundles` must
    grow by the run's length, against `array-shard` off;
  - a fusible LLS run of 16 repetitions in parity mode whose STORE
    writes the row the next repetition's LOADA reads; `fused-bundles`
    must grow by the run's length, against `array-fuse` off.

  A counter that does not grow fails the test, so a case that misses
  its path is caught.

**I7. Fusion changes nothing.** A fused kernel leaves memory, planes,
registers, sense pipelines, the inference record and the cycle count
exactly as bundle-by-bundle execution would.

- *Why it holds.* A fused kernel is a loop interchange of the parallel
  path: it runs the same step functions, word by word, with the run's
  bundles in order inside each word. Every state write is therefore the
  one section 6.3 defines; every raise, error and inference goes through
  the same funnels into per-bundle slots; and the driver advances the
  pipelines, the written bits and the inference record bundle by bundle
  from those slots, exactly as after a parallel run (section 6.14).
  Admission asks only that every bundle of the run is eligible for the
  parallel path and passes the owner test of section 6.14,
  `array_cycle_chips_only()`, so that the run's receives are step
  functions, and that the run matches a recognized pattern. The owner
  test judges a part by the parts the section uses, which include every
  part whose hooks the step calls (section 6.14), so a part the test
  passes has no hook the step would call. It needs no
  condition about errors, modes or inferences, because the kernel handles
  them as the unfused path does.
- *What would break it.* A step whose result for one word depends on
  another word, which node-local cycles exclude (invariant I2); a fused
  kernel that computes with code of its own instead of the step
  functions; a run admitted with another owner acting, a part or the
  front-panel lights, whose receive could not run before each bundle's
  step functions, as an owner the test does not see would allow, or a
  test that judged parts by a rule other than the step's.
- *Check.* A unit test of the owner test (section 11.2, "Fusion
  admission"); fused against unfused runs built from the patterns and
  then perturbed by the general bundle and state generators, in any
  field and any state, not chosen from a list of conditions (section
  11.4).

**I8. The engines agree.** For every fast-path set, the packed engine
equals the reference engine at every bundle: canonical state, sense
outputs, stops and inference record.

- *Why it holds.* Both implement the semantics of section 6.3 on the same
  decoded cycles, and every packed shortcut is a registered fast path
  defined as equal to its reference.
- *What would break it.* Any divergence; there is no tolerance.
- *Check.* The differential suite (section 11.4) and the differential
  fuzz target.

**I9. Sense outputs are functions of the bundle prefix.** The sense
outputs reported for cycle M depend only on the bundles issued before
cycle M, and on state restored before them.

- *Why it holds.* Nothing but bundles enters the array while it runs:
  `cm2_array_restore()` drains the queue first and is part of the prefix,
  as snapshots and test programs use it. The latencies are fixed by the
  pipelines of section 5.6, not by when the queue is drained. The marks,
  whose values can depend on when the queue was drained, decide only where
  work runs (invariant I13).
- *What would break it.* A sense value that depends on when a drain
  happened.
- *Check.* A test runs a bundle stream once draining after every bundle,
  once draining only at the end and once draining at random points, with
  a sample after each bundle recorded through the pipelines, and compares;
  the sequencer's run-ahead and lockstep pair (design §12.1).

**I10. No gap is silent.** Every field value and state combination the
sources leave undefined either raises a named modeled stop or applies a
registered inference, which is recorded when exercised.

- *Why it holds.* Decode tables cover each field's full range, and each
  entry is a defined action, a stop or an action that records an
  inference; no table has a default branch. Stop reasons and inferences
  are enumerations indexing tables with designated initializers.
- *What would break it.* A table entry that silently does nothing for a
  code the sources do not define.
- *Check.* A unit test classifies every entry of every decode table,
  checks that no entry of the select table reads or writes memory
  (section 5.2), and checks that every stop reason and inference has a
  name and evidence.

**I11. Section-wide latches are single values per section.** ALU-SUM,
ALU-CARRY and the edge latch are loaded only from bundle fields or
constants [BETA pp. 6-9], and so is the router-pending field, which
notes the LOADAs and STOREs since the router's last action
(`design-router.md` §6.5); every chip of a section receives its
section's record, so the model holds one value of each per section, and
a difference between chips of one section cannot be represented.

- *Why it holds.* By representation.
- *What would break it.* A source showing a per-chip load of one of them,
  which would turn it into per-chip state.
- *Check.* None needed beyond the type; the section tests of section
  11.2 load different values in different sections.

**I12. Padding stays zero.** Bits beyond the processor count in the
packed engine's planes and rows hold zero.

- *Why it holds.* Planes and rows start zero, every store into the last
  word of a plane or row is masked, and restore refuses nonzero padding.
- *What would break it.* An unmasked store into the last word.
- *Check.* After random bundles at 32 and 96 processors (partial words), a
  test reads the padding directly; the differential suite compares
  canonical forms, which exclude padding, so this test is the one that
  catches a padding bug.

**I13. The marks hold.** Every bundle that stops was marked `may_stop`,
and every bundle that raises an error was marked `may_raise_error`. No
observable result depends on either mark.

- *Why it holds.* A bundle stops before its step only with its
  decode-time stop, which sets `may_stop` (section 5.2), and in its step
  only through `array_raise()`, which accepts a reason only from an
  action of the raising section that declares it, an entry its cycle or
  its selection selected or an acting part's declaration, or from
  `resolve()` for a lane rule that the declared drivers leave open;
  `may_stop` is the
  OR of the same declarations over every section, the lane rule over the
  declared drivers, and strict mode (section 7.3). An error is raised only
  through `array_raise_error()`, which accepts a code only from an action
  that declares it, and a memory-check code only when the bundle's
  `may_raise_error` mark is set. Anything else fails the array with
  `CM2_ERR_INTERNAL`. The marks steer only where work runs (the parallel
  path, the sequencer's run-ahead) and stay out of canonical state,
  snapshots and comparisons.
- *What would break it.* A receive that writes the stop slot itself,
  which the step's interface prevents: receives return nothing and reach
  the step only through its functions. A summary that misses a way a word
  can come to fail its check is caught by the error funnel's test of the
  mark.
- *Check.* Test parts with wrong declarations must fail with
  `CM2_ERR_INTERNAL`; the differential suite and the bundle fuzz target
  drain at random points, so marks computed against different summaries
  are exercised; the drain-independence test of invariant I9.

**I14. Each section executes its own record.** Every chip computes its
step from its own section's decoded cycle, selection and section-wide
latches, and only the cube wires carry a value from one section to
another, the router's traffic included (`design-router.md` §3.1).

- *Why it holds.* What `array_decode()` writes into a cycle depends on
  the cycle fields and on nothing that differs between sections: it and
  the parts' decode hooks take `const cm2_cycle_fields_t *`, which holds
  neither chip select nor the record's inference masks, so the sections
  that share a cycle receive what each would have decoded alone. A
  section's selection is a function of its own chip select and its
  cycle's opcode, computed by `array_select()`, and its inference masks
  are kept per section in the queued bundle, never in the cycle
  (sections 5.1, 5.2). The step driver is the only caller of step
  functions, drives and receives, and hands each a range inside one
  section, on every path, with that section's cycle, selection and
  latches, and no range in a section outside the bundle's mask (sections
  6.1, 6.13). The memory lanes, the instruction bus,
  the global and error lines and the matrix boards are resolved per chip
  or per section (section 6.1). The cube-wire part, the one part that
  joins sections, joins a wire only where both ends' sections are
  clocked and in one partition group (`design-router.md` §6.1).
- *What would break it.* A step function, or a part of reach
  `CM2_ARRAY_REACH_OWN_SECTION`, reading the cycle, the selection or the
  chip state of another section, which the accessors refuse for such a
  part (section 7.2); a decode that reads chip select, the masks or
  another section's record, which the decode's argument type prevents;
  a cycle member computed from the selections or the masks of the
  sections that share it, such as recorded uses written into the shared
  cycle per section; a parallel or fused run that steps a section's
  blocks on another section's cycle or section-wide values.
- *Check.* A property test runs machines of several sections, with the
  chips and a test part of reach `CM2_ARRAY_REACH_OWN_SECTION`, on
  streams whose section records differ, in chip select alone, in the
  inference masks alone and in cycle fields, and that move nothing through the
  cube wires or the router, and compares each section, its recorded
  inferences included, with a machine of one section given that
  section's records (section 11.4); the differential suite with
  records that differ between sections. SPRINT, with its FPUs, and the
  I/O system reach their own section only, so the accessor checks cover
  them; their designs run the same comparison with their models, which
  covers what each keeps in its own state, and `design-router.md` tests
  the cube wires and the router against the rule of section 6.1.

**I15. A written bit hides no power-up value.** When a section's written
bit for an item is set, every element of the item in the section has been
loaded by a step since power-up, or a restore of the bit itself set it.

- *Why it holds.* A step sets a bit only for an item its actions declare
  in `writes`, and only when its coverage, the elements its loads of the
  item reached, holds every element of the section (section 6.4). Each
  load hands its store its *extent*, the elements section 6.3's table says
  it reaches, as a mask, so an element the load keeps never counts as
  loaded, whatever the state. Restoring an element sets no bit
  (section 7.1).
- *What would break it.* A load stored with a wider mask than its extent,
  such as a masked load written as an unmasked store of the merged word;
  a bit set from the declaration alone; a packed masked store applied to
  fewer words than its range.
- *Check.* Unit tests give each partial extent of section 6.3's table one
  element left out and expect the bit clear, and none left out and expect
  it set (section 11.2); the differential suite compares the written bits
  after every bundle, so the packed engine's coverage equals the
  reference engine's (section 11.4).

**I16. Every read of the record is lockstep's.** Every read of the
machine's inference record returns what a lockstep run's record holds at
that point, and an attached trace shows each entry
`cm2_array_record_inference()` writes after the bundles issued before
it.

- *Why it holds.* Three facts:
  1. **The recorder drains first.** `cm2_array_record_inference()`
     executes every queued bundle before it writes, so its entry follows
     theirs in the record and in a trace, as lockstep writes it. Its
     callers queue no bundle that can stop ahead of it
     (`design-sequencer.md` §6.14), and a stop its drain meets fails the
     array with `CM2_ERR_INTERNAL` (section 7.1).
  2. **Every other write is in execution order.** A bundle's entries are
     written as it executes, a sample's as it reads the view of its
     cycle, and `cm2_array_restore_inference()` drains before it writes
     (sections 7.1, 7.4).
  3. **Every read comes after the queued bundles.** The array owns the
     record, and `cm2_array_inferences()`, its one reader, refuses while
     a bundle is queued and on a failed array (section 7.4), so no read
     can find the record before a queued bundle has written its entries.
- *What would break it.* A recorder that writes before it drains; a way
  to read the record other than `cm2_array_inferences()`, or a version
  of it that reads with a bundle queued.
- *Check.* The compiler holds point 3 outside `src/array/array.c`: the
  record lives in the array's sealed part, whose type only that file
  defines, so a read of it by any other route in any other file does
  not build (section 7.4). Inside `array.c`, the attach's dump of the
  record reads it through `cm2_array_inferences()` as well, and review
  holds that one file to the rule. A unit test holds the refusal: a
  read with a bundle queued stops the process (section 11.2). The
  recording unit tests (section 11.2); the recording and traces
  property test (section 11.4), which compares the records of an array
  that lets bundles queue and of a lockstep one at every observe; the
  sequencer's Recording test, which compares the record and the array
  trace of a host access over queued bundles with lockstep's
  (`design-sequencer.md` §11.2); the sequencer's run-ahead pair, which
  compares the record at every FEBI access (`design-sequencer.md` S5).

**I17. A trace does not depend on when the queue drains.** What a trace
sink receives, from its attachment to its detachment or the array's
destruction, is a function of the bundles issued and of where each
other call falls among them: a sample at the cycle it samples, every
other call after the bundles issued before it. It is therefore the same
whether the caller observes the array after every issue, as lockstep
does, or lets bundles queue.

- *Why it holds.* A sink receives a bundle's records, the bundle and
  the sense outputs after it, when the bundle executes, and bundles
  execute in issue order, each once, so those records keep issue order
  wherever the drains fall. Every other record comes from a call, at its
  place among the bundles: a restore,
  `cm2_array_restore_inference()`, a repeat's skipped copies and
  `cm2_array_record_inference()` drain the queue before they pass
  anything; a sample reads a view of the cycle it samples,
  whose earlier bundles have all executed and whose later ones have not
  (section 7.1); a stop follows its bundle, and the bundles issued after
  it are discarded unexecuted with run-ahead on and off alike. What
  remains is the sink itself, which must be the one lockstep would have
  passed a bundle to: the sink attached when the bundle was issued. The
  sink therefore changes only where the queue is empty:
  `cm2_array_trace_attach()` drains before it installs a sink and
  refuses an array that has one, and `cm2_array_trace_detach()`, which
  `cm2_array_destroy()` calls when a sink is attached, drains through
  the sink before it removes it (section 7.1). Those two functions are
  the only writers of the sink, which lives in the array's sealed part
  beside the record, so no file but `array.c` can change it (section
  7.4).
- *What would break it.* A detach or a destroy that removes the sink
  with bundles queued, which then execute untraced or are discarded
  though lockstep traced them; an attach that installs its sink before
  draining, so that bundles issued before it reach the trace; a call
  that passes a record to the sink before draining what was issued
  before it.
- *Check.* The detach unit tests (section 11.2), among them a
  non-stopping LOADA from unwritten memory issued just before a detach,
  whose bundle line the trace must hold so that its replay records
  `power-up-zero` as lockstep's does; the recording and traces property
  test (section 11.4), which compares every stretch of trace byte for
  byte
  against a lockstep array, attachments, detachments and destructions
  with a sink attached included; the sequencer's run-ahead pair, which
  compares the two runs' traces (`design-sequencer.md` S5).

**I18. A quiet repeat equals issuing its copies.** When the audit found a
window of p bundles quiet and its token is still valid, applying n
copies of it through `cm2_array_quiet_repeat()`, each bundle's record
equal to the window's or differing only in MADDR lines the row match
matched, leaves every element of canonical state, every sense output a
later sample takes, the inference record and the stop record as issuing
the n copies one by one does.

- *Why it holds.* Section 6.17's induction. The audit compares every
  kind of the item table where its installer installs it, or at the
  window's end for the pipelines, by one rule per kind that the build
  requires, so the window changed nothing but the counters and the
  places of the pipelines' outputs, whose forms it left as it found
  them. A matched copy reaches a row that holds what the window's row
  held in everything a step and the marks read of it, so each copy
  computes what its original computed, which changes nothing, records
  only what its original recorded and stops nowhere. The token is valid
  only while the array runs in the state the window left, with no
  bundle issued, no restore and no trace sink attached since.
- *What would break it.* An element of canonical state installed outside
  the installers the audit's rules name; a step or an issue that reads
  the address other than through the row accessor, `memory_row_index()`
  and the may-deviate bit, or the cycle count other than through
  `array_step_bundle_cycle()`; an owner whose state the commit does not
  install that the owner test admits; a change of state outside
  execution that does not pass `cm2_array_restore()`; a pipeline
  compared entry by entry instead of by its form, or written back under
  the wrong count.
- *Check.* Unit tests that plant a change of each kind of the item table
  in a window, a section latch changed and changed back among them, and
  expect it not quiet with the kind named (section 11.2); the audit's
  verdict checked against the canonical walk before every audited
  window of the differential suite and after each of its bundles, so a
  change the audit does not see fails there (section 11.4); and the
  sequencer's active-skipping pair, which runs with
  `array-quiet-repeat` on and off (`design-sequencer.md` §11.4).

**I19. A decoded cycle is a function of its record.** A record's *key*
is its cycle fields with MADDR set to 0, together with the heard bit:
whether some section of the section's partition group latches its cube
pins (`design-router.md` §6.1). Everything issue writes into a decoded
cycle other than its issue cycle, group, row and sections' selections
is a function of the key and the array's parameters. The row and its
alias are a function of MADDR, the memory size and two things the
static decode decides, whether the cycle uses MADDR and whether a part
takes per-node rows. The decode memo rests on it (section 6.18).

- *Why it holds.*
  - `decode_static()` sets MADDR to 0 in its copy of the fields before
    it reads them, and reads nothing else but the heard bit and the
    parameters.
  - The parameters are not part of the key, because they cannot change:
    an array's parameters are fixed when it is created and reachable
    afterwards only as `const` (section 7.1), so every entry of one
    array's memo was made under the same ones.
  - A part's decode hook receives the fields masked to its own members,
    MADDR 0, and its frozen configuration, a copy the array makes at
    creation (section 7.2).
  - `bind_row()` alone reads MADDR, after the static decode, on every
    path.
  - Every pointer the decode writes into a cycle or its stop points at a
    static decode table, a part's static action or a static name, so a
    byte copy of a decoded cycle is the same cycle.
- *What would break it.* A configuration that holds a pointer to state
  that changes; a member of the cycle set from MADDR inside the static
  decode; a pointer into the decoded cycle itself, which a copy would
  leave pointing into a memo slot that a later miss replaces; a
  parameter changed after creation.
- *Check.* The differential suite's reference machine decodes every
  record, the memo off, so every stream compares the memo with decoding
  (section 11.4); the memo unit tests force misses that replace slots
  holding cycles still queued, and compare with the memo off (section
  11.2); the frozen-configuration test changes a test part's
  configuration after creation and expects the decodes made before
  (section 11.2); the run-ahead and lockstep tests, since run-ahead
  decodes up to 4,096 bundles before they execute, already fail on a
  decode that reads dynamic state (section 11.2).

**I20. The one-pass step leaves out only what the step bus by bus would
not do.** In every bundle the packed engine takes in one pass, the step
bus by bus would call no part's rows or drive hook, and the chips
declare no drive of a bus their pass computes that reads a part's
values. A part's receive or a chip's cube send may read the resolved
lanes there only if no clocked section drives or writes a memory lane.
The one pass runs the cube pins' drive and resolution through
`step_bus()`, the function the step bus by bus runs every bus with,
before any receive. It calls every other hook the step bus by bus
calls, in the same order within each section, and serves the parts and
the cube sends the lanes the step bus by bus would resolve.

- *Why it holds.*
  - The step bus by bus calls a hook other than a receive, value or
    commit hook in three places, each behind one predicate:
    `call_part_rows()` behind the cycle's `node_rows_parts`,
    `call_part_drives()` behind `declares_bus()`, and `resolve_cube()`
    behind `bundle->latching`. The admission negates the first two
    through the same functions, defined beside `step_bus_by_bus()`
    (section 6.12), so a change to one of those predicates changes the
    admission with it. It reads no owner and no list of actions.
  - The one pass makes the third call itself, inside `step_bus()`, in
    every bundle whose `cube_bus` is set. The decode sets `cube_bus`
    wherever `latching` is set and wherever some clocked section's
    chips declare the cube pins. These are the two predicates under
    which the step bus by bus's cube bus does anything: the first calls
    the resolve hook, the second the chips' drive.
  - The cube bus reads on the one pass what it reads on the step bus by
    bus: the state before the step, the bundle, the router's state
    before the step through its value hook, and, where a send drives R
    as its cycle loads it (`array_cube_send_reads_lanes()`), the
    resolved lanes, which carry the stored word on both steps by the
    fill's argument below. Both steps run it before every receive, so
    whatever it raises, records or fails, each receive sees the same
    (section 6.12, *Bundles that latch*).
  - The admission asks `declares_bus()` and the lanes' gate only of the
    parts in the section's `hook_parts`, which loses none: both hold
    only for a part whose slot acts or which the select entry names,
    `declares_bus()` only for a modeled one, and those are the parts in
    `hook_parts`; an unmodeled part's slot carries a stand-in
    declaration that reads nothing, and an absent part never acts.
  - The chips' pass computes their drives of the memory lanes, the
    instruction bus and the global lines from the chips' state and the
    stored row. A drive of those buses that reads a part's value, such
    as a ROUTE's, is one it does not compute, and the admission refuses
    it from the declarations of the chips' actions, since each declares
    the values its own work reads. A cube send's drive, which may read
    the router's wire output, runs in the cube bus on both steps. Those
    declarations are read by one function, `array_chips_declared()`,
    from which `declares_bus()` also answers for the chips.
  - Every lane accessor and the admission call one gate,
    `array_part_reads_lanes()` (sections 5.2, 7.2). A lane read by a
    part the gate refuses fails on both steps.
  - Both steps take the lanes' stored words from one function,
    `fill_stored_lanes()`. The step bus by bus calls it before any lane
    resolves and `resolve_memory()` overlays the declared drivers on
    it. The one pass calls it before the cube pins and the first
    receive, in a bundle whose `lanes_read` is set: some clocked
    section's part may read the lanes, or its chips' cube send may.
  - In such a bundle the overlay changes nothing. The admission
    requires `array_lanes_undriven()` of every clocked section, which
    asks the two predicates `resolve_memory()` acts on. No driver
    declares a memory lane, by `declares_bus()`, from which
    `check_drivers()` names the only drivers `resolve_memory()` reads,
    so there is no level to overlay and no conflict. No write enable is
    set, so no floating-write stop arises.
  - Only `fill_stored_lanes()` and `resolve_memory()` write
    `step->data` and `step->check`, so between the one pass's fill and
    its last receive nothing writes them.
  - The two step functions share the callers of the parts' receives,
    the lights' receive and the commit, and the functions that settle
    the instruction bus and the global lines.
  - While a part receives in the one pass, the only buses resolved are
    the cube pins, which serve only the chips (`array_step_cube_pins()`),
    and the memory lanes, only in a bundle whose `lanes_read` is set.
    Every accessor that serves a resolved bus refuses one that has not
    resolved (`step->resolved`). A part that reads another bus there
    fails the array, and so does a chips' cube drive that reads the
    lanes in a bundle whose `lanes_read` is clear, so a read the gate
    or `array_cube_send_reads_lanes()` missed shows as a failure, not
    as a different machine state.
- *What would break it.* A hook call added to the step bus by bus behind
  a predicate the admission does not negate; a resolution rule written
  into `resolve_instr()` or `resolve_global()` instead of the settle
  functions both steps call; a cube-bus rule written into
  `step_bus_by_bus()` instead of `step_bus()`; a cube drive that reads
  more than section 6.1's drive contract gives it, the state before the
  step, its cycle and the buses resolved before its own; a part-facing
  accessor that serves a bus without testing that it has resolved; a
  lane accessor that skips the gate, or a gate other than the
  admission's function; a chips' entry whose drive reads a value another
  entry declares; a way for a part outside the section's `hook_parts` to
  declare a bus or read the lanes; `array_step_read()`
  serving a step caller a non-canonical item, such as the
  `chips-alone-bundles` counter (section 7.2); a lane driver that
  `resolve_memory()` reads without `declares_bus()` naming it; a lane
  stop that `resolve_memory()` raises on a predicate
  `array_lanes_undriven()` does not test; a third writer of
  `step->data` or `step->check`; a one-pass fill that skips a clocked
  section or runs after the cube pins or a receive.
- *Check.* Seven tests in sections 11.2 and 11.4:
  - The hook-observation test. Spies wrap every modeled part's rows,
    drive, resolve and value hooks, and the step bus by bus runs a
    differential stream and the pinned cases. In every bundle the
    admission takes, the spies see no rows or drive call, and a resolve
    call or a value call before the first receive only while the cube
    pins are the bus being resolved. At the first receive the step holds
    no error code and no failure, and holds a stop or a record only in
    a bundle whose `cube_bus` is set. The expectation comes from
    the calls the step makes, not from the admission's definition.
  - The pinned admission cases, every CUBE-CNTL code under each opcode
    that can latch, the router's wire sends under WDS 19, and a ROUTE
    whose router action declares no memory read among them.
  - The unit-scale engine pair, which runs every pinned and test-part
    case on both steps and compares state, outputs and records.
  - The engine pairs, on streams that strobe one bundle in eight, latch
    on the cube wires under legal codes, use the router's values and
    registers and the matrix boards, and on some seeds model SPRINT.
    They name a diverging bundle that the admission took and the owner
    test refuses.
  - The cube send's lanes test: a predicate that misses a cube send's
    lane read fails the array instead of sending another R.
  - The lane-gate tests.
  - The stored-words test: in each engine, `stored_words()` gives every
    chip of the range the word the engine's committed read gives, on
    machines with a partial block too, and writes no entry outside it.

  `design-sprint-fpu.md`'s differential suite covers SPRINT's words,
  its loads from memory on the one pass among them.

## 5. Data model

### 5.1 The bundle's array-facing fields

The bundle's section records are generated from the field table (design
§4.1). Each sequencer of a machine of several sections drives the
array-facing lines of its own section only [SEQSCH sheets 33, 36; manual
§3.2], so the bundle carries the array-facing fields once per section: a
*section record* for each section of the machine, record s formed by the
sequencer of section s. Beside the records it carries `clocked`, the
mask of the sections whose sequencers execute it, which no field of the
table declares (`design-partitions.md` §5.5). The array side consumes the
fields below, each once per section, and reads the records of the
clocked sections only. `bundle_fields.c` lists the
fields with their owner part, the other parts that read them and their
idle value, and a unit test checks that list against the field table's
`cycle` and `select` members, so a field the table adds without an
array-side owner fails the build. A part's decode sees only the fields
the list gives it (section 5.2), so each part's design adds the part to
the rows of the fields its decode reads; the table shows the readers
that this document's own models and SPRINT's evidence need (section
7.2). Each record also carries three inference masks, which are not
hardware values and which no part reads; they follow the table.

| Bundle field | Width | Owner part; other readers | Idle | Meaning and source |
|---|---|---|---|---|
| `cm_op` | 3 | chips; the router reads it too (section 7.2; `design-router.md` §6.4) | 0, NOP | CM opcode [BETA p. 7; companion §3.11] |
| `instr` | 16 | chips; SPRINT, the router and the I/O system read it too (section 7.2; `design-router.md` §6.4) | — | INSTR<15:0> after the ARG-INSTR merge [BETA p. 7; companion §3.11] |
| `maddr` | 20 | memory, for every access at the cycle's row, the chips' or a part's (section 5.5); the I/O system reads it as a register command's register (companion §2.8; section 7.2); MADDR also addresses a matrix board's configuration EEPROM, which the bounded board model never reads (section 7.2), and the design that models the EEPROM lists the board | — | the twenty MADDR lines in effect for this bundle's nanoinstruction, carrying the address as the memory-size code places it [companion §2.5; manual §5.3; `design-sequencer.md` §6.7] |
| `we_cntl`, `odd` | 2, 1 | memory | WE-CNTL 0 | WE-CNTL and the odd flip-flop, which make WE HI and WE LO [companion §3.11] |
| `chip_select` | 13 | chips when bit 12 is clear; the matrix board when it is set | — | the chip-select register in effect for this bundle [SEQSCH sheets 33, 36; manual §5.8]; the record's selection input, which only `selected_chip()` reads (sections 5.2, 6.8) |
| `enc_a` | 4 | chips: code 14; front-panel lights: code 2 | 0, NOP | CM-PARITY-ERROR, LATCH-LED [companion §3.9] |
| `enc_b` | 3 | matrix board: code 2; direct CM path: code 5 | 0, NOP | MATRIX-PARITY-ERROR, CM-RW [companion §3.9] |
| `cube_cntl` | 3 | chips only: their SENDR and LATCHR pins (section 6.9); the cube-wire part sees what the chips drive on their cube pins, never the field | 0 | CUBE-CNTL-SF [companion §3.11] |
| `io_cntl` | 3 | I/O system; chips, for the I/O-line entries (section 6.3) | 0, NOP | IO-CNTL-SF [companion §3.11] |
| `io_select` | 10 | I/O system | 0, no board | the I/O select register's bits 9:0 in effect for this bundle, after the issuing word's own load: the backplane mask in bits 9:2 and the I/O board number in bits 1:0 [SEQSCH sheet 33; `design-framebuffer.md` §5.2] |
| `sprint_op` | 3 | SPRINT | 0 | SPRINT-OP-SF [companion §3.11] |
| `fp_instr`, `fp_ld_stat`, `fp_dynamic` | 24, 1, 1 | SPRINT, which models each node's FPU (`design-sprint-fpu.md` §7.3) | 0 | the FPU's instruction and its strobes: LD STAT, and STALL carried negated, so that 0 is idle [companion §2.12; `design-microword.md` §5.5] |

`instr`, `maddr` and `chip_select` have no idle value of their own: they
are data, which matter only to an opcode that reads them, and 0 serves
where none does. The other codes of `enc_a` and `enc_b`, the new-page
signal, the cycle length and the refresh and synchronization controls
belong to the sequencer and the cost model. The bundle carries raw codes,
and each owner decodes the codes it owns in one place (design §4.1).

A section record has three parts. Its *cycle fields* are every row of
the table but chip select, and the decoded cycle is computed from them
alone. Chip select stands apart because it is the one field whose
meaning depends on the section that receives it: a value names a chip by
its physical address, so it names a chip of one section and nothing in
the others (section 6.8). Every other field is decoded without knowing
the section, and each section applies the result to its own chips:
MADDR names the same row of every section's memory, INSTR the same
instruction. The decode therefore never receives chip select.
`array_decode()` and the parts' decode hooks take the cycle fields
only, and `selected_chip()` reduces each section's chip select to that
section's selection (sections 5.2, 6.8). Sections whose cycle fields
agree share one decoded cycle whatever their chip selects, and the
shared cycle cannot depend on one section's chip select, since no
decoder sees it. MADDR reaches the decoded cycle only as its row: the
decode receives the cycle fields with MADDR set to 0, and one function
binds the row from MADDR afterwards, so records that differ only in
MADDR share everything else the decode computes (section 6.18,
invariant I19; decision D35 in design §15).

The record's *inference masks* stand apart for another reason: they
are not hardware values. `provenance` holds a bit for each value of the
record that may rest on a contested reading of the issuing word: MADDR,
chip select, the I/O select and the odd flip-flop that the word itself
loads, and INSTR<11:4> taken from a nonzero ALU byte in LIT-32 or
FP-NULL.
`inferred` holds a bit for each inference whose use formation finds the
word itself implies, and `seq_marks` a bit for each reading the
sequencer's execution of the word rests on, each named as the inference
registry names it (`design-microword.md` §5.5, §6.5;
`design-sequencer.md` §6.13). No sequencer line carries any of them to
the processor boards, and two sections can drive identical values while
their masks differ, as when one section's word reloads the MADDR value
it already holds and the other's loads nothing. The masks therefore
must not decide which sections share a decoded cycle: they sit outside
the cycle fields, no decode sees them, and nothing reads them but the
step's recording of inferences, section by section (sections 5.2,
6.8).

```c
/*
 * The fields of one section record from which the decoded cycle is
 * computed: every row of the table above but chip select, each kept zero
 * above its width. Generated with the bundle from the field table, as is
 * cm2_cycle_fields_equal(), which compares two sets member by member.
 */
typedef struct cm2_cycle_fields {
	uint32_t	maddr;
	uint32_t	fp_instr;
	uint16_t	instr;
	uint8_t		cm_op;
	uint8_t		we_cntl;
	uint8_t		enc_a;
	uint8_t		enc_b;
	uint8_t		cube_cntl;
	uint8_t		io_cntl;
	uint16_t	io_select;
	uint8_t		sprint_op;
	bool		odd;
	bool		fp_ld_stat;
	bool		fp_dynamic;
} cm2_cycle_fields_t;

/*
 * One section's array-facing fields, as its own sequencer drives them,
 * and the three masks only the inference recorders read.
 */
typedef struct cm2_section_record {
	cm2_cycle_fields_t	fields;
	uint16_t		chip_select;	/* for selected_chip() alone */
	uint8_t			provenance;	/* CM2_PROVENANCE_ bits */
	uint8_t			inferred;	/* CM2_INFERRED_ bits */
	uint32_t		seq_marks;	/* CM2_SEQ_MARKS_ bits */
} cm2_section_record_t;
```

`cm2_bundle_t` holds `cm2_section_record_t section[CM2_ARRAY_MAX_SECTIONS]`
beside the timing records only the cost model reads, the mask `clocked`
and `uint8_t group[CM2_ARRAY_MAX_SECTIONS]`, which names each clocked
section's partition group by its lowest clocked section and holds 0 for
every other section (`design-router.md` §5.1). The cube wires read the
groups alone: a wire joins two chips only within one group (section
6.1).
The field table marks chip select as the record's selection input and the
three masks as `recorder` members, and the generator places every other
array-facing field in `cm2_cycle_fields_t`. A field whose decoding depended
on the receiving section could not be decoded once for several sections, so
it would be marked the same way; no other field of the table has such a
meaning. Cycle fields are compared with the generated function, never with
`memcmp()`, which would read padding.

Five obligations fall on the producer, `design-microword.md` and
`design-sequencer.md`. First, `maddr`, `chip_select` and `io_select` carry
the values in effect for the bundle's own nanoinstruction, which include a
value loaded by the issuing microword: the pairing is a strong inference
for MADDR (companion §2.5), the 1991 slice-read routine loads the
chip-select register in the very word that issues its second READ, which
reads the other chip [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`, EXECUTE-READ-32], and
the I/O select follows the same registered timing (inference
`io-select-same-word`, `design-framebuffer.md` §5.8).
Second, a literal field the microword's LIT-VERT does not select is zero in
the bundle, where a format selects the fields the hardware takes from the
literal under it (`design-microword.md` §5.2): the cube and I/O controls
carry NOP outside their formats, and the FPU instruction is 0 outside
formats 4 and 5 (`design-microword.md` §5.2, §6.5). The hardware takes some
fields in more formats than the assembler's documentation names.
*Inference:* INSTR<11:4> comes from bits 56-63 in every format, LIT-32
included, as 28 LOADI words of the 6.1.04 image require (companion §3.6).
Third, record s holds what the sequencer of section s drives, field by
field as that sequencer forms it. A field taken from the microword's bits
is the same in every record while the sequencers run in lockstep (design
§9.2). A field formed from the sequencer's datapath carries that
sequencer's value: the chip-select register, the I/O select register and
MADDR load from the sequencer's ALU, ARG-INSTR XORs the Y bus into
INSTR's FLAG, ALU and PMODE bits, and FPARG-INSTR XORs it into the FPU
instruction
(`research/microword-fields.txt`, fields YBUS-DEST-SEL, LD-MADDR, ARG-INSTR
and FPARG-INSTR; companion §3.11). The producer forms every field from its
source, so where a value can differ is a fact of the field table, and the
array side keeps no list of it: it compares the cycle fields whole and
reduces each section's chip select on its own (section 5.2). Fourth, each
record carries its inference masks, and nothing records an inference of the
producer's before the array executes the bundle (`design-microword.md`
§6.5). The array, as the executor, records them then, section by section:
the step driver every bit of the section's `inferred` and `seq_marks`, and
of its provenance those of MADDR, the odd flip-flop, the ALU byte and the
I/O select where the section's cycle uses the value (section 5.2); the
selection's observers that of chip select (section 6.8). A bundle that a
stop discards therefore records nothing, however far the sequencer ran
ahead. Fifth, the bundle's
`clocked` is nonzero and names sections of the machine only, and the
records of the sections outside it are zero: the scheduler sets it from the
cores that execute the slot, the reset word's included, and the
test-program runner from the program (`design-partitions.md` §5.5). Its
`group` is canonical: for every clocked section s, `group[s]` ≤ s,
`group[group[s]]` = `group[s]` and section `group[s]` is clocked, and
every other entry is 0. The scheduler sets it from the route R0
derives, as it sets the mask, and the test-program runner from the
bundle line's `group.s=` names, each clocked section the line does not
name in the group of the lowest clocked section (section 5.8).
`cm2_array_issue()` refuses any other form with `CM2_ERR_INVALID`, as
it refuses a zero mask: no producer in cm2 issues either, but an
embedder that builds a bundle from zero can, and its bundle is invalid
input rather than a broken invariant (section 7.1; `design-router.md`
§5.1).

The 1991 software makes the records differ in the same word on
purpose. Each sequencer keeps its own chip offset, the lowest physical
chip address in its section, which cold boot finds on every sequencer
separately and keeps in that sequencer's scratch RAM [ARC61 tape 2,
cm-optional `defs/beta/f6101/scratch-ram-defs.lisp`,
`chip-offset-for-this-uc`;
`paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`,
find-uc-chip-offset-internal]. Slice-write, time-sharing and router
routines add it to their chip-select values, so that every section
addresses its own chip [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-read-write.lisp`;
`paris/hardware/common/f6101/time-sharing-uc.lisp`;
`paris/hardware/router/f6102/backward.lisp`]. The routine that copies
each sequencer's scratch RAM into CM memory, for time sharing, also
differs in INSTR: each sequencer loads its chip select with its own
offset, passes words of its own scratch RAM into INSTR through the
ARG-INSTR merge in a LOADI, and stores them into its own section's chip
[ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/time-sharing-uc.lisp`,
copy-sram-to-memory]. The Lisp routine that saves the scratch RAMs has
it copy every word, with the chip count divided by the number of
sequencers [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/time-sharing.lisp`, save-sram-to-memory],
and the 6.1.04 run-time library names its entry
(`_UDE_COPY_SRAM_TO_MEMORY`) [ARC611 `lib.sun4/libcmrts-1.1-CM2-6104.a`].
The scratch RAMs differ between sequencers at least in the word that
holds the chip offset, so at least one of the copy's LOADIs carries a
different INSTR word in each section. A broadcast routine passes read
data into a LOADI's INSTR in the same way [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge-uc.lisp`,
physical-broadcast-slice-16]. It reads through the direct path, which,
by a note in the assembler's definitions, gives every sequencer valid
data (manual §3.2), and whose bundles stop here (section 7.2).

A record per section is the design's answer to these differences. It
needs no list of the fields that may differ, it follows the wiring, in
which each sequencer drives its own section, and it also runs sequencers
whose control flow has diverged. It costs room for one decoded cycle per
section in each queue entry and a comparison of the cycle fields at issue
(section 12.1). One record for every section with chip select excepted,
per-section INSTR only where a cycle uses it as data, and ganged time
sharing left out of scope are section 15's alternatives.

Chip select differs between sections far longer than the words that
load it, because the register keeps a value until the next load. The
router's backward pass loads each sequencer's own offset in
`bwd-init-for-vp-bank`, to read its section's petit-cycle count, and
runs its whole petit-cycle loop under that value: neither
`bwd-do-petit-cycle`, `do-petit-cycle`, `bwd-llsr` and `bwd-route` nor
any routine they call loads the register [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/backward.lisp`, `sprint-router.lisp`]. The
scratch-RAM copy ends without resetting it [`time-sharing-uc.lisp`,
copy-sram-to-memory], and the direct slice-write and slice-read routines
leave each section's offset plus twice the chip number plus one
[`cmis/uc/f6101/mi-read-write.lisp`]. The chips look at chip select only
in READ, LOADI and RUG cycles (section 6.8), and while the sequencers
stay in step the words that follow these loads have equal cycle fields
in every section (section 16.3, question 2), so they share one decoded
cycle. No 1991 routine this design read forms a per-section
MADDR: the routines above take it from constants and from registers
loaded alike in every sequencer, so MADDR stays among the cycle fields.
A routine that formed one would make the records differ, which is
correct and costs only speed (section 12.1).

### 5.2 The decoded cycle

`cm2_array_issue()` turns a bundle's section records into decoded cycles
when the bundle is issued, in three steps:

1. It groups the sections whose records agree, in section order, and
   decodes each group's cycle fields once, into one `array_cycle_t`
   that the group's sections share: the static decode of the fields
   with MADDR set to 0, served by the decode memo where it holds them,
   and then the row from MADDR (section 6.18). A bundle whose sections
   agree, the normal case, is decoded once.
2. For each section, `array_select()` reduces the section's chip select
   to its selection through `selected_chip()` (section 6.8), stores it in
   the section's entry of its cycle's `selection[]`, and picks the select
   table's entry for it from the selection and the cycle's opcode. The
   entries of sections outside a cycle's group are never read.
3. It takes the bundle's decode-time stop, if any, and derives the
   bundle's marks over every section's actions (section 7.3), walking
   the actions once per pair of decoded cycle and select class
   (section 6.18).

Engines and parts read the cycles and nothing else. What the decode
writes into a cycle is a function of its cycle fields with MADDR set to
0, the heard bit, the machine's parameters and the parts' frozen
configuration, and its row a function of MADDR, never of chip select or
dynamic state, so it is the same for each section that shares the cycle
(invariant I19). `array_select()` writes only `selection[s]`, a function
of section s's chip select and the cycle's opcode. Neither depends on
when the queue was last drained; of what issue derives, only the
bundle's `may_raise_error` mark also reads the mark summary of section
7.3.

**Decode-time stops.** A section has a decode-time stop when its cycle
selects a stop entry for a field value with no defined meaning, when
the unmodeled-part rule of section 7.2 stops one of its cycle's actions
or its select entry, or when the cycle breaks the bus-read rule below.
Each is a reason with the action it comes from. The bundle stops with
the decode-time stop of the lowest section that has one, before its
step changes anything; within that section the order of section 6.1
picks among them, by reason and then by action. The stop record names
`ARRAY_NO_CHIP`. A section's decode-time stops depend only on its own
record, so the stop is the same however the sections are grouped.

**The bus-read rule.** In a cycle where an action declares `reads_bus`,
the section's sequencer does not drive INSTR. An action that takes a
value from INSTR would then read a word the bus does not carry, and a
second bus read would share the bus with the first. A cycle in which an
action declares `reads_bus` and another action also declares
`reads_bus` or reads INSTR has the decode-time stop `bus-read-conflict`
(section 9.2), naming the two.

Readership is per action, from declarations, never from a list of
commands:

- The chips read INSTR under an opcode whose row of the INSTR table
  reads a bit, `instr_read_bits()`. That is every opcode but NOP, whose
  bits are don't-care, and READ, whose selected chip drives them [BETA
  pp. 7-8].
- A part's action declares `reads_instr` where its work takes a value
  from INSTR. These are the router's actions, SPRINT's operations that
  have an INSTR layout (SOP, ISOP, SPRINT-RUG, LBL and LBH) and the I/O
  system's register write (`design-router.md` §6.4;
  `design-sprint-fpu.md` §6.1; `design-framebuffer.md` §7.2).
- An action that declares neither reads nothing the bus could change.
  SPRINT's NOP, its settle-only action and its FPU work, whose
  instruction is the separate field `fp_instr`, therefore share a cycle
  with a READ, as block commands do.

`reads_instr` is a member of its own because `reads` cannot carry it:
the bits of `reads` are item kinds of the array's state (section 6.4),
and INSTR is a field of the bundle. `bundle_fields.c` keeps listing the
parts that may read `instr`, for the provenance recorders, which may
over-record; an action that declares `reads_instr` belongs to a part
the list names, which decode checks of every acting part slot (section
7.2).

The rule stops no word of the 6.1.04 CM-2 image, in either layout: no
register command there carries a CM opcode other than NOP or a SPRINT
opcode, and no READ carries a SPRINT opcode or an I/O command (research
survey §70, findings 1, 2 and 6). Those counts read CM-OP-SF and
SPRINT-OP-SF in every format, the FPU formats 4 and 5 included, since
neither field depends on the format (`research/microword-fields.txt`).
A READ word's FPU fields were not counted, and the rule reads none of
them. The CM-200 image and TMC's diagnostic microcode were not counted.

```c
/* The CM opcodes [BETA p. 7]. */
typedef enum array_op {
	ARRAY_OP_NOP,
	ARRAY_OP_LOADA,
	ARRAY_OP_LOADB,
	ARRAY_OP_STORE,
	ARRAY_OP_READ,
	ARRAY_OP_LOADI,
	ARRAY_OP_ROUTE,
	ARRAY_OP_RUG,
	ARRAY_OP_COUNT
} array_op_t;

/*
 * A RUG operation, numbered by R/W + 2 A/C + 4 NEWS, the values of
 * INSTR<2:0> [BETA pp. 7, 9-10].
 */
typedef enum array_rug_op {
	ARRAY_RUG_W_C,		/* register <- C, A <- memory */
	ARRAY_RUG_R_C,		/* C <- register, memory <- flip(A) */
	ARRAY_RUG_W_A,		/* register <- A, C <- memory */
	ARRAY_RUG_R_A,		/* A <- register, memory <- flip(C) */
	ARRAY_RUG_RESERVED_4,	/* write, C, NEWS: modeled stop */
	ARRAY_RUG_NEWS,		/* R and cube-in <- memory */
	ARRAY_RUG_RESERVED_6,	/* write, A, NEWS: no-op, an inference */
	ARRAY_RUG_CUBE		/* cube-in <- memory */
} array_rug_op_t;

/* The halves of every chip's data lanes that the DRAM latches. */
typedef struct array_write {
	bool		lo;		/* WE LO: pins 0-7 */
	bool		hi;		/* WE HI: pins 8-15 */
} array_write_t;

typedef struct array_loada {
	uint8_t		flagr;		/* INSTR<2:0>: flag read into F */
	bool		bsel;		/* INSTR<3>: also load B */
	uint8_t		aluc;		/* INSTR<11:4>: carry table */
} array_loada_t;

typedef struct array_loadb {
	uint8_t		cond;		/* INSTR<2:0>: flag read into COND */
	bool		inv;		/* INSTR<3>: invert it */
	uint8_t		alus;		/* INSTR<11:4>: sum table */
} array_loadb_t;

typedef struct array_store {
	uint8_t		flagw;		/* INSTR<2:0>: flag written */
	bool		edge;		/* INSTR<7>: edge latch */
	uint8_t		cube;		/* INSTR<11:8>: XOR into cube-select */
} array_store_t;

typedef struct array_rug {
	array_rug_op_t	op;		/* INSTR<2:0> */
	uint8_t		reg;		/* INSTR<8:4> */
} array_rug_t;

typedef struct array_route {
	uint8_t		cycle;		/* INSTR<5:0> */
	uint8_t		check;		/* INSTR<7:6> */
	uint8_t		xor_bits;	/* INSTR<11:8> */
	uint8_t		snarf;		/* INSTR<14:12> */
	bool		odd;		/* INSTR<15> */
} array_route_t;

/*
 * The buses a step resolves (section 6.1), as bits of a mask: the three
 * groups of memory lanes and the other shared lines (section 1.3).
 */
#define ARRAY_BUS_LO		0x01	/* data pins 0-7 */
#define ARRAY_BUS_HI		0x02	/* data pins 8-15 */
#define ARRAY_BUS_CHECK		0x04	/* check pins 0-5 */
#define ARRAY_BUS_INSTR		0x08	/* a section's INSTR bus in a bus read */
#define ARRAY_BUS_CUBE		0x10	/* the chips' cube pins */
#define ARRAY_BUS_GLOBAL	0x20	/* the chips' global pins */
#define ARRAY_BUS_MEMORY	(ARRAY_BUS_LO | ARRAY_BUS_HI | ARRAY_BUS_CHECK)

/*
 * The most sections a machine has (section 7.1) is CM2_ARRAY_MAX_SECTIONS,
 * 4, defined once in include/cm2/bundle.h beside cm2_bundle_t
 * (design-microword.md section 5.5), which the array includes.
 */

/* What one section's chip-select value addresses in it (section 6.8). */
typedef enum array_select_kind {
	ARRAY_SELECT_CHIP,	/* a chip of the section */
	ARRAY_SELECT_BOARD,	/* a board of the section: bit 12 set */
	ARRAY_SELECT_NONE	/* no chip or board of the section */
} array_select_kind_t;

/* How an action involves a part other than the chips (section 7.2). */
typedef enum array_part_use {
	ARRAY_PART_USE_NONE,		/* the chips and memory only */
	ARRAY_PART_USE_INTERNAL,	/* changes only that part's own state */
	ARRAY_PART_USE_OBSERVABLE	/* reads its state or lets it drive */
} array_part_use_t;

/*
 * An action: one entry of a decode table. It names what a cycle does to
 * one kind of state and declares everything else the cycle can do because
 * of it (sections 6.3, 7.3). Memory among its reads means the chips load
 * the resolved lanes, and so may raise the memory-check errors.
 */
typedef struct array_action {
	const char		*name;		/* for stop records, traces */
	array_part_use_t	 use;
	/* The part used, unless use is ARRAY_PART_USE_NONE. */
	cm2_array_part_t	 part;
	uint32_t		 stops;		/* bit r: may raise stop r */
	uint8_t			 errors;	/* bit n: may raise error n */
	/* The ARRAY_BUS_ bits it drives whenever selected. */
	uint8_t			 drives;
	/* The ARRAY_BUS_ bits it drives in some states only. */
	uint8_t			 may_drive;
	/*
	 * The section's sequencer releases its instruction bus in this
	 * cycle: the bus carries its one driver's word, or 0xFFFF with
	 * none, and the read-data pipeline records the word. The chips'
	 * READ entry and the I/O system's register read declare it.
	 */
	bool			 reads_bus;
	/*
	 * Part actions only: the part's work takes a value from the
	 * bundle's INSTR field. What the chips read of INSTR is the INSTR
	 * table's row for the opcode, instr_read_bits().
	 */
	bool			 reads_instr;
	bool			 node_local;	/* acts within each node only */
	/*
	 * Bit p: the chips may read part p's values under the action,
	 * through array_step_part_value() (section 7.2). Scheduling counts
	 * the part; the step calls none of its hooks for the read.
	 */
	uint8_t			 value_parts;
	/* Bit i: item kind i is read (section 6.4). */
	uint64_t		 reads;
	/* Bit i: item kind i is loaded, all or part. */
	uint64_t		 writes;
	/*
	 * Part actions only (section 7.2). The check lanes it drives carry
	 * E of the resolved data lanes, which the resolver computes (6.6).
	 */
	bool			 ecc_check_lanes;
	/* Memory at the part's per-node rows, not the cycle's row (6.1). */
	bool			 node_rows;
	/* May change what the part's issue hook reads (section 7.3). */
	bool			 arms;
	/* May drive the late global line of its chips' halves (6.10). */
	bool			 late_global;
	/*
	 * Acts only so the part's hooks run and it settles: reads none of
	 * the part's bundle fields and declares nothing but an internal
	 * use, so the part consumes no field in the cycle (section 7.2).
	 */
	bool			 settle_only;
	/*
	 * The front-panel lights' action only: it loads the lights' items,
	 * so a cycle that holds it is never idle.
	 */
	bool			 loads_lights;
	/*
	 * The I/O table's entries only: what the entry loads into the
	 * chips' io-line elements, which have no written bit, so no entry
	 * declares them among its writes: nothing, each chip's value from
	 * the I/O part (READ-BLOCK), or released (WRITE-BLOCK). Both
	 * engines load the lines from it after the opcode's step function,
	 * so a LOADA in the same cycle reads the lines before the step; a
	 * load makes the cycle active (design-framebuffer.md §§5.3, 7.2).
	 */
	array_io_load_t		 io_load;
} array_action_t;

/*
 * Whether part p may read the resolved memory lanes in cycle: its slot
 * acts and its action declares a memory read. A part that acts only
 * through an entry, as the matrix board does through the select entry,
 * reads no lanes. The lane accessors' validator and the one-pass
 * admission both call this function, so a part that may read the lanes
 * takes the one pass only in a bundle in which no clocked section drives
 * or writes a lane, whose stored words the one pass fills before the
 * receives, and keeps the step bus by bus otherwise.
 */
bool
array_part_reads_lanes(const array_cycle_t *cycle, int p)
{
	const array_part_cycle_t *slot = &cycle->parts.slot[p];

	return (slot->acts && (slot->action.reads &
	    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY)) != 0);
}

/*
 * The chips' decode tables indexed by cycle fields; a cycle selects at
 * most one entry of each. The select table is indexed per section.
 */
typedef enum array_table {
	ARRAY_TABLE_OPCODE,	/* the opcode, and for RUG the operation */
	ARRAY_TABLE_RUG_REG,	/* the RUG register and the access */
	ARRAY_TABLE_FLAG_READ,	/* FLAGR or COND */
	ARRAY_TABLE_FLAG_WRITE,	/* FLAGW */
	ARRAY_TABLE_WRITE,	/* WE-CNTL */
	ARRAY_TABLE_CUBE,	/* CUBE-CNTL: SENDR and LATCHR (section 6.9) */
	ARRAY_TABLE_FORCE,	/* ENC-FLD-A's forced parity error */
	ARRAY_TABLE_IO,		/* IO-CNTL: the I/O line's read or write entry */
	ARRAY_TABLE_COUNT
} array_table_t;

/*
 * One section's selection: what its chip select addresses in that
 * section, and the select table's entry for it (section 6.8).
 */
typedef struct array_selection {
	array_select_kind_t	 kind;
	uint32_t		 index;		/* the chip, or the board,
						   from the array's first */
	uint32_t		 first_chip;	/* a board's first chip,
						   from the array's first */
	uint8_t			 board_reg;	/* a board's chip-select<4:0> */
	const array_action_t	*entry;		/* the select table's entry */
	/*
	 * The modeled parts the section's cycle involves, bit p for part p:
	 * hook_parts, those whose hooks the step calls; used_parts, those
	 * and the parts whose values an action reads, which scheduling
	 * counts; field_parts, the used parts but a part whose slot only
	 * settles, the parts whose bundle fields the cycle consumes.
	 */
	uint8_t			 hook_parts;
	uint8_t			 used_parts;
	uint8_t			 field_parts;
	/*
	 * The section's cell of its activity histogram, from the decoded
	 * cycle and this selection: ((op << CM2_ARRAY_PART_COUNT) |
	 * field_parts) << 1 | strobe, strobe being whether the cycle
	 * latches the lights.
	 */
	uint16_t		 activity_cell;
} array_selection_t;

/* What a step may do, derived at issue (section 7.3). */
typedef struct array_marks {
	bool		may_stop;
	bool		may_raise_error;
	bool		node_local;
} array_marks_t;

typedef struct array_cycle {
	uint64_t		cycle;		/* issue cycle */
	array_op_t		op;
	union {
		array_loada_t	loada;
		array_loadb_t	loadb;
		array_store_t	store;
		uint16_t	loadi_data;	/* INSTR<15:0> */
		array_rug_t	rug;
		array_route_t	route;
	} u;
	uint32_t		row;		/* 0 unless uses holds MADDR */
	bool			row_aliased;	/* lines above the size set */
	array_write_t		write;
	/* INSTR<15> in LOADA, LOADB, STORE and RUG. */
	bool			pmode;
	bool			parity_bad;	/* forces CM-PARITY-ERROR */
	uint16_t		mbz_set;	/* set must-be-zero bits */
	uint8_t			uses;		/* CM2_PROVENANCE_ bits used */
	uint8_t			group;		/* bit s: section s runs it */
	/* The selection of each section in group. */
	array_selection_t	selection[CM2_ARRAY_MAX_SECTIONS];
	const array_action_t	*actions[ARRAY_TABLE_COUNT];	/* NULL: none */
	array_part_cycles_t	parts;		/* each part's slot (7.2) */
} array_cycle_t;

/*
 * A queued bundle: one decoded cycle per group of agreeing sections, and
 * what issue derived over every section (sections 6.1, 7.3).
 */
typedef struct array_bundle {
	uint64_t	cycle;		/* issue cycle */
	array_marks_t	marks;		/* over every section's actions */
	/* Section 5.7; reason ARRAY_STOP_NONE: none. */
	array_stop_t	decode_stop;
	uint8_t		ncycles;	/* 1 when every section agrees */
	/* By section: the index of its decoded cycle in cycles. */
	uint8_t		cycle_of[CM2_ARRAY_MAX_SECTIONS];
	uint8_t		provenance[CM2_ARRAY_MAX_SECTIONS];	/* by section */
	uint8_t		inferred[CM2_ARRAY_MAX_SECTIONS];	/* by section */
	uint32_t	seq_marks[CM2_ARRAY_MAX_SECTIONS];	/* by section */
	array_cycle_t	cycles[];	/* room for one per section */
} array_bundle_t;

/*
 * Decode the cycle fields of one group of sections into cycle: the
 * entries of the decode tables, each part's slot, decoded from the
 * fields bundle_fields.c lists for the part, the uses of the entries
 * and the parts' declarations, the row where they use MADDR, and the
 * write enables: decode_static(), which sets MADDR to 0 first, then
 * bind_row() (section 6.18), without the decode memo. Reads fields, the
 * parameters and the parts' frozen configurations only. Sets *stop to the
 * cycle's first decode-time stop in the order of section 6.1, or to the
 * reason ARRAY_STOP_NONE.
 */
void	array_decode(const cm2_array_params_t *params,
	    const cm2_cycle_fields_t *fields, array_cycle_t *cycle,
	    array_stop_t *stop);

/*
 * Reduce section s's chip select to cycle->selection[s] through
 * selected_chip(), with the select table's entry for it. Sets *stop to
 * the decode-time stop the unmodeled-part rule gives the entry, or to the
 * reason ARRAY_STOP_NONE.
 */
void	array_select(const cm2_array_params_t *params, uint32_t s,
	    uint16_t chip_select, array_cycle_t *cycle, array_stop_t *stop);
```

Each decode table has one entry for every value of its index, and every
entry is an `array_action_t`: an action proper, an action whose reason in
`stops` the decoder raises at once (a decode-time stop, for a field value
with no defined meaning), or an action that records an inference. Every
table but one is indexed by a cycle field. The select table is indexed for
each section by a class that `array_select()` derives from the section's
selection and its cycle's opcode: no board addressed, whose entry declares
nothing, a READ that addresses a board, or a LOADI that does
(section 6.8); its entry is the selection's `entry`, and it is the only
action whose choice depends on chip select. The action is the unit the
rest of the design reasons about.
Section 6.3's table is the source of each action's state changes and of
its `reads` and `writes` sets; its `stops`, `errors`, buses and node
locality are what the marks are derived from (section 7.3); and a step
can raise a stop or an error, or drive a bus, only through an action
that declares it (section 6.1). Because each table has one index and
contributes at most one action, a cycle's actions fit `actions[]`, and
a section's select entry its selection, by construction. A part's slot
in `parts` carries its decoded fields, in a
type its design document defines, and one `array_action_t` declaring what
the part can do in the cycle.

The INSTR layout is one table, the only place bit positions are written:

```c
/* One INSTR field of one opcode [BETA p. 7]. */
typedef struct instr_field {
	const char	*name;		/* test-program and trace name */
	array_op_t	 op;
	uint8_t		 low_bit;
	uint8_t		 width;
} instr_field_t;

extern const instr_field_t	instr_fields[];
extern const size_t		instr_field_count;
/* Per opcode: the INSTR bits BETA p. 7 requires to be 0. */
extern const uint16_t		instr_mbz_mask[8];
```

| Opcode | Fields (bits) | Must be 0 | Don't care | Source |
|---|---|---|---|---|
| LOADA | `flagr` 2:0, `bsel` 3, `aluc` 11:4, `pmode` 15 | 14:12 | none | BETA p. 7 |
| LOADB | `cond` 2:0, `inv` 3, `alus` 11:4, `pmode` 15 | 14:12 | none | BETA p. 7 |
| STORE | `flagw` 2:0, `edge` 7, `cube` 11:8, `pmode` 15 | 6:3, 14:12 | none | BETA p. 7 |
| READ | none: the selected chip drives the pins | none | all: no chip reads them | BETA pp. 7-8 |
| LOADI | `data` 15:0 | none | none | BETA p. 7 |
| ROUTE | `cycle` 5:0, `check` 7:6, `xor` 11:8, `snarf` 14:12, `odd` 15 | none | none | BETA p. 7 |
| RUG | `rw` 0, `ac` 1, `news` 2, `reg` 8:4, `pmode` 15 | 3, 14:9 | none | BETA p. 7 |
| NOP | none | none | all | BETA p. 7 |

The 1991 definitions name the same fields at the same positions [ARC61
tape 2, cm-optional `defs/beta/f6101/beta-chip-instructions.sbin4`,
`beta-chip-rug-instructions.sbin4`; research survey §16, finding 49]. A
cycle that sets must-be-zero bits ignores them and records the inference
`instr-unused-bits-ignored` (section 16.2). The bits of a NOP, which BETA
marks don't-care, and of a READ, whose instruction pins the chips drive
rather than read, are ignored without a record: the 6.1.04 microcode puts
SPRINT controls in them (research survey §19, finding 2).

**Inference masks.** Issue copies each section's `provenance`, `inferred`
and `seq_marks` into the queued bundle, one entry per section beside
`cycle_of`, and never into a decoded cycle, which sections share: the masks
decide nothing about which sections share a cycle, and no decode or part
sees them (section 5.1; invariant I14). The decode derives `uses`, the
`CM2_PROVENANCE_` bits of the marked values the cycle's declarations use,
from facts its entries and its acting parts' declarations already hold.
Both follow from the cycle fields alone, so `uses` is the same for every
section that shares the cycle:

- MADDR, when an entry or an acting part's declaration reads or writes
  memory: memory among its `reads` or `writes`;
- the odd flip-flop, when the write entry follows it, as WE-CNTL 2's
  single enable does (section 6.6), or the opcode is ROUTE, whose
  INSTR<15> formation takes from the flip-flop;
- the ALU byte, when the opcode's row of the INSTR table above reads any
  of bits 11:4, as a field or as must-be-zero bits, which the decode
  reads to record `instr-unused-bits-ignored`: every opcode but NOP and
  READ does; `array_decode()` takes that mask per opcode as the
  complement of `instr_dont_care_mask[]`, which a unit test holds equal
  to the union of the opcode's `instr_fields[]` and `instr_mbz_mask[]`,
  so the table stays its one source and the decode pays a constant cost.

**The row.** The decode computes `row` and `row_aliased` through
`memory_row_index()` only in a cycle whose `uses` holds MADDR, and
leaves both at 0, their idle values, in every other cycle. The row is
the one value derived from MADDR that every action and part can read,
and so it carries MADDR only in a cycle whose use of MADDR the step
driver records (below). A part that needed the row in another cycle
would read 0, which its own tests see, as a part that reads an unlisted
field reads it as idle; a part that needs MADDR itself reads `maddr`
from its fields and is listed for it.

A part's decode sees only the fields `bundle_fields.c` lists for the
part, as owner or reader: `array_decode()` hands it a copy of the
group's cycle fields in which every other member is zero, its idle
value. Each row of `bundle_fields.c` gives its member's offset and size
in `cm2_cycle_fields_t`, compile-checked with `offsetof` and `sizeof`,
so the copy is one loop over the rows, and the unit test that holds the
rows to `cm2_bundle_members[]` also holds every member to being copied
or zeroed. A part therefore cannot depend on a field the list does not
give it: a list that left out a field the part needs would make the
part read it as idle, which the part's own tests see. Of the marked
values, the decoded cycle a part reads through `step` carries only what
the declarations derive from them: INSTR's fields, the write enables
and the row, each of which depends on its marked value only in a cycle
whose `uses` already holds that value; a part that needs MADDR itself
reads `maddr` from its fields.

**Recording.** For each section the step driver forms the union of its
cycle's `uses` with the bits of the fields that each part acting in the
section's cycle or select entry is listed as reading (`maddr` for
MADDR, `odd` for the odd flip-flop, `instr` for the ALU byte), and the
I/O select's bit where the I/O system, the owner and only reader of
`io_select`, acts on its fields. No select entry reads or writes memory
(section 6.3), which the unit test that classifies the decode tables
checks, so the decode's `uses` already covers every declared memory
access. The union is a local
value of the driver: the shared cycle keeps the `uses` its decode
derived, and no section writes into it. The driver then records, bundle
by bundle in issue order on every path, naming `ARRAY_NO_CHIP` (section
6.1):

- every bit of the section's `inferred`, as the registry entry of the
  bit's name: `instr-route-odd`, `static-fparg-absent` and
  `opcode-ignores-bound-error`, whose marking conditions already imply a
  dependent result (`design-microword.md` §6.5);
- every bit of the section's `seq_marks`, in the same way: the
  readings `design-sequencer.md` §6.13 lists, set only where the core
  applied the reading;
- the inference of every bit set both in the section's `provenance` and
  in the union: `maddr-same-word`, `odd-before-change`,
  `alu-byte-every-format` and `io-select-same-word`.

A cycle that uses no marked value records none of the second kind, and chip
select's provenance bit is recorded with the selection's outcome instead
(section 6.8). The driver records when it executes the bundle, so a bundle
discarded after a stop records nothing, and the record does not depend on
how far the sequencer ran ahead (section 7.3). It resolves each bit name of
`inferred` and `seq_marks`, from `cm2_bundle_members[]`, to its registry
entry once, when the array is created, and fails creation with
`CM2_ERR_INTERNAL` naming a bit the registry lacks, which every test that
creates an array would show. It keeps one row per provenance bit, giving
the field whose listed readers count as using it and the inference it
records, or the selection for chip select's; a unit test holds those rows
to the member's bit names, so a bit the table adds without a recorder fails
the suite. The inferences are `design-microword.md`'s,
`design-sequencer.md`'s and, for the I/O select, `design-framebuffer.md`'s,
and section 16.2 lists them with the others the array records on another
document's behalf.

The rule decides from declarations, not from what a step computes, so it
can add a record that no result depends on, but never miss one. It does
so in three places:

- An entry's declaration covers every state of its cycle: a READ
  declares the selected chip's memory read even in a section whose
  selection names a board or nothing. `memory-address-alias` is decided
  the same way (section 5.5).
- A part's memory access at its own per-node rows (section 7.2) counts
  as a use of MADDR. That can put `maddr-same-word`'s first cycle in a
  run before the first access that uses the row. Runs of the recovered
  microcode exercise the inference anyway: 11,765 words of the 6.1.04
  image load MADDR while issuing a CM operation (research survey §21,
  finding 11).
- A part listed as reading a field counts as using it in every cycle it
  acts in, whether or not its operation there reads the marked bits:
  SPRINT, listed as reading INSTR, acting in a LIT-32 or FP-NULL word
  with a nonzero ALU byte. No such word of the 6.1.04 image issues a
  SPRINT operation (same finding).

The masks add the over-records of their own marking, which
`design-microword.md` §6.5 lists: a load of the value a register
already holds is marked, and `opcode-ignores-bound-error` is marked,
and so recorded, for a SPRINT operation that nothing executes, because
SPRINT is unmodeled in the build or, on an engine-test machine, absent
(sections 5.8, 7.2).

Recording in each part instead would put the rule into every part's
design, and a part that missed it would drop records. The declarations
the driver reads are ones the design already relies on: the memory
declarations decide the written bits (section 6.4), and the list is the
only way a field reaches a part's decode. With the row idle wherever
the declarations do not use MADDR, no value derived from a marked value
reaches an action or a part in a cycle whose use of it the driver does
not record, so the rule never misses a record.

### 5.3 Processor state

Per processor, each held as a plane [BETA pp. 5-6]: the latches A, B and
C; F, the flag latch LOADA loads; COND, the condition latch; R, the latch
LOADB and RUG-NEWS load, which feeds SENDR and the router; CUBE-IN, the
cube-in latch; the four general flags, numbered 0 to 3 and named
carry, context, test and overflow by the 1991 definitions (manual §4.1);
and `flag6`, the router request flag REQUEST, which a STORE with FLAGW 6
and a write of RUG register 1 load and the router's grant reads
(`design-router.md` §§5.2, 6.6).

Section-wide (invariant I11), one value per section: ALU-SUM and
ALU-CARRY, the 8-bit sum and carry tables, and the edge latch
[BETA pp. 6-8]; and the router-pending field, `router-pending` in
programs, which notes a LOADA (bit 0) and a STORE (bit 1) since the
router's last action and holds the last STORE's CUBE field in bits 5:2
(`design-router.md` §§5.2, 6.5).

Per chip:

| Element | Width | Loaded by | Read by | Source |
|---|---|---|---|---|
| CS latch | 1 | LOADI, READ, RUG: the chip-select pin, under the chip's own section's value | no cycle, under the model's reading of the status register's cs field (inference `status-cs-sense`); LOADI's COND takes its section's selection (section 6.8) | BETA pp. 6, 8-9, 16 |
| I/O latch | 1 | LOADA: the I/O pin, which the chip's I/O line gives: 1 where the line is high, 0 where it is low or released | status bit 2; LATCHR with WDR 29 | BETA pp. 6-7, 16, 24 |
| I/O line | 2: released, low or high; 3 is outside the element's bound | the I/O-line entries, in a block command's cycle: a READ-BLOCK's from the I/O system's value for the chip, a WRITE-BLOCK's released (section 6.3) | LOADA: the I/O latch | research survey §67, findings 1-3 (inference `io-block-lines`, `design-framebuffer.md` §5.3) |
| global latch | 1, active low | STORE: NOR over the processors of (COND AND carry) | status bit 3; SPREAD | BETA pp. 8, 16, 18 |
| cube-select latch | 4 | STORE: CUBE XOR cube-sel-xor | SENDR and LATCHR | BETA pp. 8, 23-24 |
| flip0, flip1 | 16, 16 | RUG write | STORE, RUG-R-A, RUG-R-C | BETA pp. 16, 18-20 |
| error register | 16 | RUG write; errors | RUG read; the error pin | BETA pp. 14, 16, 21 |
| parity-p, pin-test-p | 1, 1 | RUG write of the status register | the memory mode; pin test | BETA p. 16 |
| WDR, WDS, cube-sel-xor | 5, 5, 4 | RUG write of cube-control | LATCHR, SENDR, STORE, BSEL | BETA pp. 16, 23-24 |
| pending error | codes 6, syndrome 6, suppress 1 | a cycle that raises an error | the next cycle | BETA pp. 14, 21, 29 |
| serial number | 4 | constant for the chip kind | status bits 5-8 | BETA p. 16 (section 5.10) |

Three *source fields*, which say what last loaded a latch, serve
inference detectors and nothing else; they are distinct from the
record's provenance (section 5.1), which says what a microword did. Two
are section-wide, because the cycle that loads ALU-SUM or COND loads it
in every chip of its section, and the step driver keeps them per section
(section 6.13): whether ALU-SUM was last loaded by a RUG read, and what
last loaded COND, one of six values: a RUG read; a LOADI, by whether its
selection named a chip or board of the section or nothing, and by whether
its own word loaded the chip select (section 6.8); or any other cycle.
One field holds the six, so a combination that no load can leave has no
representation. The third field, per chip, `io-from-pin`, is whether the
I/O latch holds a value a LOADA took from a line no board drove, which
each LOADA sets or clears (section 16.2).

The I/O line is the level the I/O system leaves on the chip's I/O pin,
not a latch of the chip. Only the I/O-line entries load it, in every
chip of each clocked section of a block command's cycle, and LOADA reads it
from the state before the step, as every load reads. Its power-up value,
released, is what a line holds while no board drives it rather than a
power-up content of the chip, so the line has no written bit (section
6.4) and a read of it records no `power-up-zero`; a released line's
latched value records `io-pin-released` where it is read. The item
writer refuses 3, as it refuses a `cond-source` past its last value, so
a restore or a test program's `init` cannot leave a line in no state
(`design-framebuffer.md` §§5.3, 7.2).

The router owns the per-chip state that is the router's: RBI, RBP, the
heart and the router's RUG registers [BETA pp. 6, 15-17], declared in
its state schema (`design-router.md` §5.3). REQUEST is the chips'
`flag6` plane, and the router keeps neither RBO nor EMPTYP
(`design-router.md` §§5.2, 6.14). The array side never reads or writes
the router's state except through the router's hooks (section 7.2).

At power-up every element is zero and every memory word is zero with
valid check bits (inference `power-up-zero`). The software initializes
the RUG registers and clears the flags at power-up [BETA p. 26], and cold
boot clears memory [TS87 p. 30].

### 5.4 RUG registers

A RUG register is up to 16 bits wide, and bit i of its value moves to or
from processor i's A or C latch in a RUG cycle [BETA p. 9]. Fields are
packed from bit 0 in the order of the 1991 definitions, which match BETA's
map [ARC61 tape 2, cm-optional `defs/beta/f6101/chip-specification.sbin4`].
`rug.c` holds the map as a table of 32 entries, one per register number,
which covers the 5-bit REG field.

| # | Register | Owner | Fields, from bit 0 | A RUG read returns | A RUG write |
|---|---|---|---|---|---|
| 0 | empty-p | router | [BETA p. 15] | the router's value | the router |
| 1 | request | chips | REQUEST, bit i for processor i: the `flag6` plane | the plane | sets the plane |
| 2-16 | match-box, heart dimension state, cell address | router | [BETA pp. 15-16] | the router's value | the router |
| 17 | flip0 | chips | flipper control bits 0-15 | the value | sets it |
| 18 | flip1 | chips | flipper control bits 16-31 | the value | sets it |
| 19 | error | chips | signal-all-errors, error-enable, global-enable, led-enable, syndrome (6), error code (6, bit 10 + n for code n) | the value | sets every field |
| 20 | message-p | router | [BETA p. 16] | the router's value | the router |
| 21 | status | chips | parity-p, pin-test-p, input latch, global latch, cs, serial number (4); bits 9-15 unused | the value, unused bits 0 | sets parity-p; pin-test-p (1 is a modeled stop); the input and global latches (inference `rug-spy-writable`); ignores the rest |
| 22 | cube-control | chips | which-dims-receive (5), which-dims-send (5), cube-sel-xor (4); bits 14-15 unused | the value, unused bits 0 | sets the fields |
| 23-25 | router-mode, bad-wire-bits, parity-errors | router | [BETA p. 17] | the router's value | the router |
| 26 | cube-out | chips | 12 bits, read-only | per chip: under WDS 19 the router's wire output; under any other WDS the stop `unknown-rug-read` | ignored |
| 27 | cube-in | chips | the cube-in latches, read-only | CUBE-IN | ignored |
| 28 | heart | router | [BETA p. 17] | the router's value | the router |
| 29 | spread | chips | NOT global latch, in all 16 bits; read-only, unaffected by global-enable | the value | ignored |
| 30 | illegal-30 | chips | none | 0, and the illegal-RUG error (inference `illegal-rug-read`) | the illegal-RUG error |
| 31 | sink | chips | none | 0 | ignored |

Sources: BETA pp. 14-18, which the 1991 map matches register by register
and field by field (research survey §19, finding 8); the error code's
one-bit-per-code reading, the 1991 error finder [ARC61 tape 2,
cm-optional `hardware/error/f6101/find-cm-error.lisp`]; writes of status,
error and "spy" fields only, the 1991 write mask [ARC61 tape 2,
cm-optional `defs/beta/f6101/interpret-rug.lisp`,
`rug-register-write-mask`]. BETA's entry for the status register says
every field but parity-p is read-only, and the same entry types the
input and global latches as spy fields, which its comments describe as
loaded both by the chip and from the RUG, and pin-test-p as a status
field (BETA pp. 15-16); the 1991 write mask writes all three. The model
writes them (inference `rug-spy-writable`). The cs field reads 1 when
the chip is selected in the RUG cycle that reads it, since BETA's comment
names the chip-select pin (inference `status-cs-sense`). Under WDS 19
cube-out shows the router's wire output, the bits the chip sends on its
cube pins, as TMC's heart tester reads it (inference
`cube-out-register`, `design-router.md` §5.2); under any other WDS a
read stops in the chip's receive, because no source says what the
register holds there. Register 1, REQUEST, is the chips' `flag6` plane:
a write sets it from A or C and a read loads A or C from it
(`design-router.md` §5.2). Unused bits read as 0, inference
`rug-unused-bits`.

The router's registers take their field widths from the router's buffer
counts, which differ between the chip kinds: the 1991 constants give 5
buffers, 4 injectors and 4 combining buffers, the Beta kind's, where BETA's
comments give 7 buffers and 6 injectors, and BETA's commented sizes for
registers 3-16 follow from 7 buffers and 6 combining buffers (research
survey §19, finding 8; manual §21). The counts size fields of registers
0, 2, 3-16, 20, 23, 25 and 28: empty-p and eject-p, the match boxes,
whose number the combining buffers fix, the heart state and cell
address, message-p, inject-p and desperation-route-p, the parity errors,
and heart-out and deliver-p [ARC61 tape 2, cm-optional
`defs/beta/f6101/chip-specification.sbin4`, `constant.lisp`]. The router
part builds those entries from the chip kinds (`design-router.md`). The
chip-owned registers use none of those counts, so their layout is the
same in every kind.

### 5.5 Memory and check bits

For every chip c and row a, memory holds 16 data bits D and 6 check bits K
(manual §5.1, §5.5). The code [BETA pp. 21-22]:

- **ECC mode:** K = E(D), where bit k of E(D) is the parity of D AND m_k,
  inverted for k = 0 to 3, with m_0 = 0xB607, m_1 = 0x6D38, m_2 = 0xDBC0,
  m_3 = 0x07B6, m_4 = 0x386D, m_5 = 0xC0DB (bit i of m_k is memory pin i).
  E(0) = 0x0F. Each data bit enters exactly three checks, and the sixteen
  syndrome columns E(1 << i) XOR E(0) are distinct.
- **Parity mode:** K = P(D) = (D AND 0x3E) OR parity(D): check pin 0
  carries the even parity of the 16 data pins and check pins 1-5 copy data
  pins 1-5.

The model takes rows 0-3 as XNOR, as BETA p. 22's table marks them and
as the 1991 check-bit generator does, which inverts the low four bits
[ARC61 tape 2, cm-optional `defs/beta/f6101/ecc.lisp`; research survey
§19, finding 7]. The note under the table says rows 0-2. Which bits the
chips themselves invert is manual §22 question 3 (section 16.2).

**Node words.** A node's 32-bit word at row a holds its even chip's 16
data bits in bits 15:0 and its odd chip's in bits 31:16 (manual §5.2),
and processor p is pin p mod 16 of chip p / 16, with the chips numbered
from 0 within the array. Processor p is therefore bit p of its row, and a
node's word is the aligned 32-bit word at bit 32n of the row
(design §5.1). Chip-select values name chips by physical address, the
chip's number plus the array's first chip (section 6.8).

**Addresses.** `maddr` holds the twenty MADDR lines, which carry the
address as the memory-size code of sequencer register 2 placed it
(section 5.1; `design-sequencer.md` §6.7). `memory_row_index(memory,
maddr)` is the one row accessor. A memory of 2^m bits decodes lines 0 to
m − 1 (manual §5.3, an inference the manual rates strong), so it returns
maddr AND (memory_bits − 1) and reports whether lines above the installed
size were set. The decode calls it for a cycle's row only when the
cycle's declarations read or write memory, and leaves the row 0
otherwise (section 5.2) and in a cycle whose part action declares
`node_rows`, where the part's rows replace it (section 6.1). An access
that uses a reported row, by a cycle whose actions read or write memory
or by a part, records the inference `memory-address-alias` (design
§5.2); a cycle that touches no memory records nothing, since nothing it
does depends on the row. When
the section's provenance marks MADDR as its own word's load, the step
driver records `maddr-same-word` for a cycle whose actions read or
write memory, or in which a part listed as reading `maddr` acts
(section 5.2; `design-microword.md` §6.5). MADDR addresses more than
memory: a matrix board's configuration EEPROM takes its address from it
(manual §5.8), and so do the I/O boards' registers (companion §2.8).
The bounded board model stops on the EEPROM's register and never reads
it (section 7.2), so `bundle_fields.c` does not list it; the design
that models the EEPROM lists it as a reader of `maddr`, for the
provenance recording of section 5.2. `bundle_fields.c` lists the I/O
system, whose register commands take the register from MADDR
(`design-framebuffer.md` §5.2), so the step driver records
`maddr-same-word` for it as for any reader. Their decodes still see
MADDR as 0, and they read the lines in the step, through
`array_step_maddr()` (section 6.18; decision D35 in design §15).
SPRINT's per-node
addresses go through the same function and the same board wiring: the
array places SPRINT's RAS/CAS register on the lines wired to the same
DRAM pins and decodes those lines as it decodes MADDR's, with one wiring
table for both (`design-sequencer.md` §6.7).

**The wiring table.** `array_board_wiring[]` gives the DRAM address
input each line drives: lines 0-7, 16 and 18 drive the column inputs
A0-A9, and lines 8-15, 17 and 19 the row inputs A0-A9. No drawing of
the processor boards has been found. *Inference (strong):* the table is
the wiring under which the sequencer's rearrangement under the 1-Mbit
code and SPRINT's RAS/CAS register under its 1M setting reach the same
pin with every address bit (manual §5.3; research survey §23). A memory
of 65,536, 262,144 or 1,048,576 bits per processor has parts with the
inputs A0-A7, A0-A8 or A0-A9, which are lines 0-15, 0-17 or 0-19. An
alias is therefore one of lines: a line above the installed size that
is set is a line the memory ignores, and a result that uses the row
rests on `memory-address-alias`. Under the 1-Mbit code on a
262,144-bit machine line 18 carries p9, so an access records the
inference whenever p9 is set. Under SPRINT's 64K setting the register
puts p8 and p9 on lines 16 and 18 as well as on row lines, and a
65,536-bit memory ignores lines 16 and 18; decoding them records the
same inference where a result uses the row.

Every memory size of design §9.4, 262,144 bits per processor included,
decodes its lines this way. Under the code that matches its size a
memory decodes the address modulo the size, and under the 1-Mbit code,
which cold boot's memory probe runs under, the smaller memories alias as
the hardware's do, so the probe sizes each memory as the hardware does
(manual §16.4; section 16.3, question 6).

**Reference engine.** Two flat arrays, `uint16_t data[rows][chips]` and
`uint8_t check[rows][chips]`, the second holding K XOR E(0), so that
zero-filled memory holds the zero word with valid check bits. The engine
reserves and commits both when it is created, and the host supplies zero
pages on first touch. It serves tests and differential runs, whose
machines are small.

**Packed engine.** Three structures, each reserved as virtual address
space and committed one unit at a time:

- data rows, P/8 bytes per row rounded up to a power of two of at least
  16 bytes, processor p at bit p (design §5.1);
- the deviation store: one byte per chip and row holding Δ = K XOR E(D)
  in its low six bits, its rows rounded the same way;
- a commit bitmap per store, one bit per unit.

A unit is a host page, or one row where a row is larger than a page; the
power-of-two row stride makes every row lie within one unit. The price
is address space and, in units the machine writes, memory: where P/8 is
not a power of two the stride exceeds the row, by a third at 49,152
processors (6 KiB rows in 8 KiB strides), and budget B5 counts the
stride, not the row. A unit is
committed by the first write that leaves a nonzero byte in it; a write of
all zeros to an uncommitted unit leaves it uncommitted, because it
already reads as zero (design §5.1). A read of a row in an uncommitted
unit uses a static zero row instead of touching it. Nothing is ever
decommitted. A bitmap of rows whose deviation may be nonzero, set by the
write that stores a nonzero deviation and never cleared, lets a write of
zero deviations to a row that never had one skip the deviation store.

The deviation is the representation because it makes clean memory free.
A full ECC-mode write stores Δ = 0, so the deviation store stays
uncommitted for every word written that way, and an ECC-mode read takes
its syndrome from Δ directly, with no check-bit computation at all; a read
of a row whose deviation unit is uncommitted needs no deviation access.
Computing check bits for a whole row costs 146 ns per row write at
8,192 processors, about 14% of an `array-lls` triple's 3 × 345 ns, whose
STORE writes one row (sections 12.1, 12.2), so storing K would add
that much to every write.

**The write funnel.** Every write of chip c's lanes at row a, in either
engine, goes through one function. From the resolved data lanes W
(16 bits), the resolved check lanes V (6 bits), the halves written and
the old word D, it stores

- D' = W in the written halves and D in the others, and
- K' = V,

and the packed engine keeps Δ' = V XOR E(D'). A chip that drives its own
lanes drives V = G(W) in the cycle's mode (section 6.6), so a full write
in ECC mode stores Δ' = 0 and one in parity mode Δ' = P(W) XOR E(W). A
write of one half (inference `partial-write`) stores the check bits
driven for the whole bus against the merged word, so its deviation is
whatever V XOR E(D') comes to. The reference engine stores K' XOR E(0)
(above). The funnel also reports the row to the mark summary when
`array_write_may_deviate()`, the one test of section 7.3, holds for the
chip's write. It reports through the step: on the serial path the report
sets the summary's bit for the row, and on the parallel path and in a
fused run the driver has set that bit before the run, so the funnel
only checks it (sections 6.13, 7.3). For the written bits, it
folds into the step's coverage of the cycle's row whether the chip's
write loaded the whole word there: both halves, at that row, the one
row every node of the section used in a cycle that takes a part's
per-node rows (section 6.4).

**Budget.** The array charges data rows, deviation store, bitmaps, the
mark summary's row bits and planes to the machine's budget when it is
created, at their full size, and never when a page is committed. A
machine the budget cannot hold therefore fails at creation, naming the
bytes it needs, and a run never fails partway for memory; no guest action
can grow the charge past the limit (design §2.4). The price is that the
default budget has to admit the largest configured machine: for 65,536
processors with 1 Mbit each, 8 GiB of rows and 4 GiB of deviation store;
for 8,192 with 64 Kbit, 96 MiB in all. Charging pages as they are
committed is section 15's alternative.

### 5.6 Sense pipelines

Each section keeps the outputs of the last three bundles that clocked
it, the count of those bundles, and its RDATA register:

```c
/*
 * Whether a bundle read the bus in a section, a READ or a register read,
 * and whether anything drove it.
 */
typedef enum array_read {
	ARRAY_READ_NONE,	/* no bus read */
	ARRAY_READ_DRIVEN,	/* a chip or board drove the section's bus */
	ARRAY_READ_UNDRIVEN	/* nothing did: the bus reads 0xFFFF (6.8) */
} array_read_t;

/* What one bundle drove toward the sequencer of one section. */
typedef struct array_bundle_outputs {
	uint8_t		global_lines;	/* bit h: the line of half h */
	uint8_t		late_global_lines;	/* bit h: a part's late global */
	uint8_t		error_lines;	/* bit h: CM ERR<h> */
	bool		global_cycle;	/* a STORE or ROUTE in this section */
	array_read_t	read;
	uint16_t	read_data;	/* the bus; 0 without a bus read */
} array_bundle_outputs_t;

typedef struct array_section_pipeline {
	array_bundle_outputs_t	recent[3];	/* by clocked count mod 3 */
	uint64_t		clocked;	/* bundles that clocked it */
	uint16_t		rdata;		/* the read-data register */
	bool			rdata_undriven;	/* taken from an undriven bus */
} array_section_pipeline_t;
```

A half is 8,192 processors of the section, so `global_lines`,
`late_global_lines` and `error_lines` use bit 1 only in sections larger
than 8,192 processors, and a section holds at most 16,384 (sections
6.10, 7.1). The late global lines carry a part's global output, which
the sample takes one cycle after the chips' (section 6.10); they are 0
in every bundle whose parts drive no late global. Section 6.10 defines
the sample of cycle M in terms of `recent[]` and `rdata`; three entries are
all the latencies need. A sample reads `recent[]` only relative to the
count, the d-th last bundle's outputs in entry (`clocked` − d) mod 3, so
what a pipeline gives every later sample is its *form*: the three
outputs oldest first, entry (`clocked` + i) mod 3 for i = 0, 1, 2, then
`rdata` with `rdata_undriven`. `cm2_array_pipeline_form()` computes the
form from a section's five PIPELINE values (section 7.1), and the audit
compares pipelines by it (section 6.17). `recent[]` is indexed by the
section's count of clocked bundles modulo 3, not by the machine's cycle
k, because a section
outside a bundle's mask does not step and its pipeline does not advance
(`design-partitions.md` §6.11); in a machine of one section, and in a gang
whose sections are always clocked together, the count advances with k and
the index is the same. A *bus read* is a bundle whose cycle in the section
declares `reads_bus` in some action, `array_cycle_reads_bus()`: a READ, or
a register read of the I/O system (section 6.1; `design-framebuffer.md`
§6.3). A bus that nothing drives in a bus read reads 0xFFFF, the inference
`undriven-bus-ones` (section 6.8), and `ARRAY_READ_UNDRIVEN` and
`rdata_undriven` carry that fact to the sample, which records it.

One function, `pipeline_record()`, records a bundle's outputs into
`recent[]`, advances the count and moves a bus read's word that leaves it
into `rdata`, and it produces each in one canonical form: lines only of
the section's halves, and global lines only with `global_cycle`;
`read_data` 0 without a bus read and 0xFFFF for an undriven one; `rdata`
0xFFFF whenever `rdata_undriven` is set. Restore accepts that form only
(section 7.1).

The count advances in one function, `section_clocked()`, which adds the
same number to one cell of the section's activity histogram (section
9.3): `pipeline_record()` calls it for each bundle it records, and the
idle and the quiet repeat for the copies they advance past (sections
6.15, 6.17). `cm2_array_restore()` is the count's one other writer and
sets it directly, so every bundle by which the count grows is counted
in the histogram exactly once (`design-panel-page.md` §5.3, invariant
S3).

### 5.7 Stops and inferences

A modeled stop leaves the array as it was after the previous bundle and
records:

```c
/* No single chip; the largest value, so it sorts after every chip (6.1). */
#define ARRAY_NO_CHIP	UINT32_MAX

typedef struct array_stop {
	uint64_t		cycle;		/* the bundle that stopped */
	array_stop_reason_t	reason;		/* section 9.2 */
	uint32_t		chip;		/* the chip, or ARRAY_NO_CHIP */
	const array_action_t	*action;	/* raising action, or NULL */
	cm2_inference_t		inference;	/* strict-inference's, else 0 */
} array_stop_t;
```

`array_stop_reason_t` is a closed enumeration whose values are written
in it, indexing a table of names, descriptions and sources (section
9.2). The action names the part for
`part-unmodeled` (section 7.2); a snapshot or trace stores it by name.
Precedence compares the fields one after another (section 6.1), and a
field that does not apply holds a fixed value, NULL or 0, so it never
decides between two stops.
Inferences belong to the core registry (section 7.4); the array's are
listed with their evidence in section 16.2. A machine's inference record
holds, for every inference exercised, the first cycle that exercised it.
The machine's array owns the record and keeps it in its sealed part,
which only `array.c` can reach (section 7.4). It is read only through
`cm2_array_inferences()`, which refuses while a bundle is queued
(section 7.4, invariant I16).

### 5.8 Test programs

A test program is cm2's own format (design §4.3): ASCII text, one
statement per line, naming bundle fields symbolically. It describes a
machine, initial state, bundles and expectations. The file extension is
`.cm2t`.

```text
program    = header *line
header     = "cm2-array-test" SP "1" LF
line       = [statement] [SP* comment] LF
comment    = "#" *printable
statement  = machine / strict / cite / init / bundle / repeat / expect
machine    = "machine" 1*(SP key SP value)        ; once, before anything else
strict     = "strict" SP ("on" / "off")
cite       = "cite" SP 1*printable
bundle     = op *(SP name ["." section] "=" value)
repeat     = "repeat" SP count SP bundle
           / "repeat" SP count SP "period=" period  ; then period bundle lines
init       = "init" SP target *(SP name "=" value)
           / "init" SP "inference" SP inference-name SP "cycle=" value
           / "init" SP "written" SP "all"
expect     = "expect" SP target *(SP name "=" value)
           / "expect" SP "stop" SP stop-name
             [SP "inference" SP inference-name]  ; strict-inference only
           / "expect" SP "inference" SP inference-name
           / "expect" SP "inferences" SP ("none" / 1*(SP inference-name))
op         = "nop" / "loada" / "loadb" / "store" / "read" / "loadi"
           / "route" / "rug" / "rug-w-a" / "rug-w-c" / "rug-r-a"
           / "rug-r-c" / "rug-news" / "rug-cube" / "raw"
value      = decimal / "0x" hex / symbol
section    = DIGIT                         ; below the machine's sections
```

- **Machine.** Keys `processors` (a multiple of 32, 32 to 65,536),
  `memory-bits` (a power of two, 64 to 1,048,576), `chip` (`beta`,
  `boxer` or `stud`) and, optionally, `sections` (1 to 4, dividing the
  processors into equal sections, each at most 16,384 processors, and of
  whole 1,024-processor blocks when there are two or more; default 1, so a
  machine of more than 16,384 processors names it) and `first-chip` (the
  physical address of the machine's first chip, a multiple of 32 from 0 to
  4,096 minus the chip count; default 0). Every part takes its state
  from the machine line's keys, each spelled as `cm2_array_part_name()`
  names the part. A part without
  variants takes a *part key* whose value is its state, `absent`,
  `unmodeled` or `modeled`: `router`, `cube-wires`, `matrix-board` and
  `direct-path`. By default the router, the cube wires and the direct
  path are unmodeled and the matrix board has the model of section 7.2.
  A part with variants takes, under the same name, its own key syntax
  from its design, whose value is the variant rather than a state:
  SPRINT, with its FPUs, takes the keys `sprint` and `fpu` of
  `design-sprint-fpu.md` §7.5, so a line that names `sprint` has the
  part with the build's model and one that does not has no SPRINT; the
  I/O system takes the key `io`, with the configuration's values, `none`
  or `framebuffer:B:I`, under the rules of `design-framebuffer.md` §7.7,
  which give a framebuffer only sections of 8,192 or 16,384 processors,
  so a line that names `io` has the modeled part and one that does not
  has no I/O system. The
  array's rule for part states (section 7.2) is the parser's rule too,
  so a line that makes the router, the cube wires, the matrix board or
  the direct path absent is refused. A modeled part has the build's
  model: the matrix board's of section 7.2, and the router and the cube
  wires those of `design-router.md`, which come together, so a line that
  models one and not the other is refused, as is one that models the
  direct path, which no build models. The test runner derives these
  rules and the parts it installs from two tables, `part_keys[]` (each
  part's key and default) and `part_models[]` (each model's parts,
  installer, release, identity check and power-up check), with the
  array's rule from `array_check_part_state()`, and checks after
  installing that the machine has exactly the parts the line names,
  each at power-up but a SPRINT its `init sprint` lines changed. These
  small machines exist only in the engine-test harness (design §9.4).
- **Header, strict and cite.** The header is exactly the bytes the
  grammar gives. `cite` may come only after the machine line and needs
  text; `strict` comes at most once, before any init, bundle or expect.
- **Bundles.** Every bundle accepts the bundle fields `addr`, `we-cntl`
  (`none`, `hi-lo`, `lo-on-odd` or 0-3), `odd`, `chip-select`, `cube-cntl`,
  `io-cntl`, `io-select` (the I/O select's bits 9:0,
  `design-framebuffer.md` §5.2), `sprint-op` (a number or `nop`, `sop`,
  `lbl`, `lbh`, `rug`, `isop`), the FPU fields `fp-instr`, `fp-ld-stat`
  and `fp-dynamic`
  (`design-sprint-fpu.md` §7.5), `enc` (`cm-parity-error`, `latch-led`,
  `matrix-parity-error`, `cm-rw`; at most one ENC-FLD-A and one ENC-FLD-B
  code), and one name for each bit of a member whose member line names its
  bits, each 0 or 1: the member's name, with each "_" as "-" as `we_cntl`
  becomes `we-cntl`, then "-" and the bit's name, all in lowercase:
  `provenance-maddr`, `provenance-chip-select`, `provenance-io-select`,
  `provenance-odd` and `provenance-alu-byte`; `inferred-instr-route-odd`,
  `inferred-static-fparg-absent` and `inferred-opcode-ignores-bound-error`;
  and one `seq-marks-` name for each bit of `seq_marks`, such as
  `seq-marks-seq-start-at-zero` and `seq-marks-io-ready-always`. The
  parser takes those names and their bit
  positions from `cm2_bundle_members[]`, as it takes every field's width
  (`design-microword.md` §5.5), so no table of its own repeats them. Every
  bundle also accepts `clocked`, the mask of the sections it clocks:
  nonzero, below 2 to the power of the machine's sections, and every
  section when not named (`design-partitions.md` §5.5); it takes no section
  suffix. A name sets its field in the record of every section the mask
  clocks, the others staying zero; the same name with a section suffix,
  `name.s=`, given after it, sets the field in section s's record only, and
  a suffix naming a section outside the mask is refused. The suffix works
  for every field a bundle accepts, INSTR fields and `raw`'s `opcode=` and
  `instr=` included, so a program can give sections any records, as ganged
  sequencers can (section 5.1). Each opcode accepts its INSTR fields by
  the names of section 5.2. An opcode that takes no INSTR field, `nop`
  or `read`, takes instead the INSTR names of the SPRINT operation its
  line gives without a section suffix
  (`design-sprint-fpu.md` §7.5), and those names, with section suffixes,
  set INSTR in every section, whatever operation a suffix gives the
  section. A trace writes a bundle with INSTR bits the first clocked
  section's layout does not name, an unused bit or a bit of another
  section's layout, as `raw`. Flags are numbers
  or the names `carry`, `context`, `test`, `overflow`, `flag4`, `flag5`,
  `com-e` and `zero`; RUG registers are numbers or their names from
  section 5.4. `rug` takes `rw`, `ac` and `news` explicitly; `rug-w-a`
  and its siblings set them. `raw` takes `opcode=` and `instr=` and
  reaches every bit pattern, unused bits included. A field not named is
  0, the idle value of every field that has one (section 5.1), so a
  STORE that should write memory names
  `we-cntl=hi-lo`. A ROUTE whose odd flip-flop differs from INSTR<15> is
  written as `raw` with `odd=`, since `route`'s `odd=` sets both. The
  parser and the trace renderer read one description of the names a line of
  each opcode takes (`program_syntax.c`): for each name, the field it sets
  and how its values are written (a number, a symbol of a shared table, a
  RUG register name, or a named code); the widths and bit names come from
  `cm2_bundle_members[]`, as above. The RUG names' preset bits and ROUTE's
  `odd`, which also sets INSTR<15>, are part of that description. `enc`
  names two fields; the code given decides which.
- **Groups.** A bundle line may give `group.s=g`, which puts clocked
  section s in the partition group that section g names, g being the
  group's lowest clocked section (section 5.1; `design-router.md`
  §5.1). `group` takes only the suffix form, since a plain `group=`
  could only restate the default, and g is a number, never a symbol,
  checked below the machine's section count before it is stored. Each
  clocked section the line does not name is in the group of the lowest
  clocked section, so a line that names no group runs its sections in
  one group. The parser refuses a line that gives one section's group
  twice and, as for every suffix, one whose s lies outside the mask.
  Once the line is read, it checks the groups with
  `cm2_bundle_groups_canonical()`, the predicate `cm2_array_issue()`
  applies, and refuses the line when it fails, so the runner never
  issues a bundle that issue refuses.
- **Repeat.** `repeat N bundle` issues the bundle N times, N from 1 to
  1,048,576. `repeat N period=P` issues the period made of the P bundle
  lines that follow it N times, through one `cm2_array_repeat()` call
  (section 7.1), with P from 2 to 32 (`CM2_ARRAY_PERIOD_MAX`); the P lines
  are bundle statements, each with an optional comment. A line before the
  period is complete that holds another statement, or none, is refused, as
  is a period whose bundles do not all have the same `clocked` mask, which
  `cm2_array_repeat()` requires (section 7.1). A repeat runs through
  `cm2_array_repeat()` whether or not its bundles are idle, and the call
  issues the copies one by one when they are not.
- **Init.** `init` restores elements through `cm2_array_restore()`
  (section 7.1). Its targets are the item kinds of section 7.1, by the
  names of the shared item table, in which `machine` names the section
  kind, so every element restore accepts can be initialized: `memory chip=
  row= data= [check=]` (check defaults to E(data)); `plane NAME chip=
  value=` with NAME one of `a`, `b`, `c`, `f`, `cond`, `r`, `cube-in`,
  `flag0` to `flag3` and `flag6` (bit i is processor i of the chip);
  `chip chip= FIELD=...` for the per-chip elements of section 5.3, the
  chip-owned RUG fields and the per-chip source field; `machine
  [section=] FIELD=...` for the section-wide latches `alu-sum`,
  `alu-carry`, `edge` and `router-pending` and the
  source fields `alu-sum-source` (`rug-read` or `other`) and
  `cond-source` (`rug-read`, `loadi-selected`, `loadi-unmatched`,
  `loadi-selected-same-word`, `loadi-unmatched-same-word` or `other`), for
  one section or, without `section=`, for every section;
  `written ITEM [section=] value=` for the written bit of an item of
  section 6.4, with ITEM named as the target that restores it (`memory
  row=`, `plane NAME`, `chip FIELD`, `machine FIELD`); `pipeline section=
  entry= FIELD=...` for an entry of `recent[]`, and `pipeline section=
  rdata= rdata-undriven=`, `section=` required in both; `pipeline
  section= clocked=N`, the section's count of clocked bundles (section
  5.6), never above the cycle count, since a section is clocked at most
  once per bundle, so that it shares the cycle count's range; and `counter
  cycle=`, at most 2^63 − 2^26 − 1, so that every bundle a program can
  issue still ends below 2^63. A restore sets no written bit (section
  6.4), so a program that wants an item to count as written says so with
  `init written`; `init written all` sets every written bit of every
  section, each memory row's included, one restore each, and so covers a
  written bit the item table adds without an edit to any program.
  `init inference NAME cycle=N` restores an entry of the
  inference record through `cm2_array_restore_inference()` (section
  7.1), NAME as the inference registry names it and N below 2^63; the
  entry keeps the earlier of its cycle and any later use, and a trace
  writes one such line for each entry the record holds when it attaches
  (section 5.9). The keys of init and expect lines come from one
  description that the parser and the trace renderer share
  (`program_syntax.c`), as bundle names do: each element's indices under
  the key of each index its kind uses, its fields under their names in
  the item table, a plane's, a written bit's and a RUG read's value under
  `value=`, and the packed fields of a pipeline entry and of the
  read-data register with their bit positions, which a unit test checks
  against the array's packing.
  SPRINT's target, `init sprint` and `expect sprint`, is that of
  `design-sprint-fpu.md` §7.5.
- **Expect.** The same targets as `init`, read through the view;
  `rug chip= reg= value=` (what a RUG read would return);
  `sense [section=] [global=] [read=] [error=] [halt=]`, the sense outputs
  a microword would sample in the cycle after the last bundle so far and,
  with `halt=`, the halt sample there, naming at least one output;
  `section=` may be left out only on a machine of one section. `global=`,
  `error=` and `halt=` hold one bit per sense line of the section, two for
  a section of more than 512 chips and one otherwise, the same rule the
  array uses (section 6.10), and `pipeline` entries take the same widths.
  `stop NAME`, the last bundle stopped with that reason, passes only when
  the stop falls in the last bundle statement before it, or at a sample
  after it; `stop strict-inference inference NAME` passes only when the
  stop also names that inference; `inference NAME`, the record holds it;
  `inferences none` and `inferences NAME ...`, the record holds exactly
  the inferences named, each named once, and no other.
- **Order.** Statements run in order. `init sprint` lines come before
  every other `init` line, every bundle and every `expect`: the runner
  applies them together, in one checked restore of SPRINT's power-up
  state when it creates the part, before the part is in the array
  (`design-sprint-fpu.md` §7.5), so placing them first keeps the text's
  order the run's. After `expect stop` only `expect` and `init
  inference` statements may follow. The `expect` statements see the
  state before the stopping bundle; an `init inference` line there
  replays an entry recorded after the stop (section 5.9).
- **Limits.** A file is at most 1 MiB; a line at most 8,192 bytes,
  without its LF, and 256 tokens. The line limits are derived from the
  longest line a trace writes: a repeat of a bundle that names each of
  its fields and mask bits in all four sections with different values,
  each value its field's longest, and puts each section in a group of its
  own, plus the repeat prefix, the opcode name, the comment on unnamed
  fields and the cycle comment. A unit test renders that line for every
  opcode and, on a line that takes SPRINT's names, every SPRINT
  operation, from the tables the parser and the renderer share, and
  fails when it exceeds either limit, so a name added to the tables
  raises the limits in the same change. The longest
  is a `read` or `nop` bundle whose SPRINT operation is an SOP: its 20
  fields, the SOP's eight INSTR fields and twelve bundle fields, give
  about 1,340 bytes and 80 tokens, and the 36 mask bits of section 5.1,
  four of `provenance`, three of `inferred` and 29 of `seq_marks`, add
  about 4,520 bytes and 144 tokens (estimated: each name given once
  plainly and once with each of three suffixes), and the three
  `group.s=` names add 30 bytes and 3 tokens.
  Numbers are checked against their field's range before use; a program
  issues at most 2^26 bundles. Bytes outside printable ASCII, tab and LF
  are refused.
- **Diagnostics.** A malformed program is refused with
  `path:N: message`, or `path: message` when no line applies; the tool
  quotes a path only when it holds a control byte, a byte above 0x7e, a
  quote, a backslash or a colon (section 7.6). A failed expectation
  reports the line, the expected and the observed values, the cycle, the
  engine and the fast-path set.

A sample, the first bit of an add (section 6.16):

```text
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta
cite CMIS p. 16; BETA pp. 4-5, 11
init plane flag0 chip=0 value=0x0000      # carry clear
init memory chip=0 row=0 data=0x00f0      # bit 0 of operand A
init memory chip=0 row=8 data=0x0f0f      # bit 0 of operand B
loadb addr=8 cond=zero inv=1 alus=0x96    # B, unconditional, sum table
loada addr=0 flagr=carry aluc=0xe8        # A and C, carry table
store addr=0 flagw=carry we-cntl=hi-lo    # sum to A's bit, carry to flag 0
expect memory chip=0 row=0 data=0x0fff
expect plane flag0 chip=0 value=0x0000
```

### 5.9 Traces

The array's trace sink renders a run as a test program that starts from the
state the run had when the sink attached, which is a running state: a sink
does not attach to a stopped array (section 7.1). Its replay runs on the
engine-test machine its machine line describes, so the machine line
carries every part with the traced array's state of it: each part key
of section 5.8 with the part's state, and SPRINT's keys `sprint` and
`fpu` with its variants when the array has SPRINT; the trace then
renders SPRINT's operations as `design-sprint-fpu.md` §7.6 gives. A
replay never runs on other parts than the run: the sink refuses, with
`CM2_ERR_UNSUPPORTED`, to attach to an array the test runner would not
rebuild from that line, one with a part state section 5.8 refuses, a
part modeled by another model than the runner's, or a modeled part off
its power-up state, which a machine line cannot start a part from,
since the init lines below cover only the array's own items. It
writes the header, the machine line and, in strict mode, `strict on`;
then that state, one `init`
line for each element of the canonical state of section 7.8 that differs
from its power-up value, in the order of the traversal of section 7.8,
written bits and the cycle count included, so a trace attached at power-up
has none; then the machine's inference record, one `init inference` line for
each entry with its first cycle (section 5.8), since the record is part of
how a run ends and a replay must start from it as from the state; then each
executed bundle as a bundle line with its cycle in a comment, with
`clocked=` when its mask is not every section, with section suffixes for
the fields in which a clocked section's record differs from the first
clocked section's, each restore made while it is
attached, of an element or of the record, as the `init` line that makes
it, at its place among the bundles, each entry
`cm2_array_record_inference()` writes as an `init inference` line after
the bundles issued before it, since the recorder drains first (section
7.1), the stop as `expect stop`, an entry the
recorder writes after the stop as an `init inference` line after
`expect stop`, and, when asked, the sense outputs after each bundle as
comments. The shown outputs
are inspection, which records nothing, so they must not execute on replay:
an `expect sense` line takes a sample, which records the inferences it rests
on and in strict mode can stop. The `init` lines go through
`cm2_array_restore()` and `cm2_array_restore_inference()` like those of any
program, and a restore changes only its element or its entry, so the replay
starts from exactly the traced state and record and pins the run it came
from.

A bundle line, the stopping bundle's included, carries `group.s=` for
each clocked section s whose group is not the lowest clocked section's,
so a bundle in one group carries none (section 5.8). A replay reads
those names back into the bundle's `group`, so it issues every bundle
in the groups the run issued it in, and a cube wire the run cut between
two groups is cut again (`design-router.md` §6.1).

The copies of an idle period that `cm2_array_repeat()` skipped are
written as `repeat` statements of at most 1,048,576 periods, a period of
one bundle as `repeat N bundle` and a longer one as `repeat N period=P`
followed by its P bundle lines; each sample the sink receives (section
7.1) is written as the `expect sense` line that takes it; a stop in a
bundle is written as that bundle's line followed by `expect stop`, and a
stop at a sample as `expect stop` after the sample's line.
`expect sense` lines record, on replay, the inferences their samples
rest on. A text trace may be bounded: past its bound it writes a comment
saying so and stops, and the caller is told it was cut.

Two limits bound what a text trace covers. The router and SPRINT keep
state of their own outside the array's canonical state, so
the sink refuses an array with a modeled part off its power-up state
(above). And a trace longer than the file limit of section 5.8 does not
replay as a program; its lines always fit the line limits. The binary
trace format of `design-snapshot.md` serves both cases: it starts from
a snapshot, which holds every part's state, and has no line limits. A
trace of a run of Thinking Machines microcode is derived from
proprietary material and is kept only in `historical/` (design §2.3).

A trace ends when its sink detaches, or when the array is destroyed
with the sink attached. Either first executes the queued bundles
through the sink, through the first stop or failure (section 7.1), so
the trace holds every bundle a lockstep run's trace holds, up to the
last one issued before the end,
and the inferences those bundles rest on reach the replay through them
(invariant I17). A replay ends as the run it came from stood when its
trace ended: in the same canonical state, with the same stop record if
it stopped (reason, cycle, chip, action, part and inference), and with
the same inference record. A run that a host failure or an internal
error ended has no such end to reproduce (section 9.1).
`cm2_testprog_result_t` carries a digest of the state with the stop and
one of the inference record, which the unit tests and the fuzz target
compare. The stop belongs in the digest because the state a stop leaves
is the state before the stopping bundle, and in strict mode the
stopping inference is not in the record.

### 5.10 Configuration and machine identity

The processor chip comes in three kinds, Beta, Boxer and Stud, which the
1991 software tells apart by the serial-number field of the status
register: 1, 2 and 4 [BETA p. 16; ARC61 tape 2, cm-optional
`defs/beta/f6101/router-memory.lisp`, whose documentation strings give the
three numbers, and `paris/hardware/router/f6102/router-uc.lisp`, whose
router initialization tests them; research survey §16, finding 9; §19,
finding 14]. The 1991 constants document their chip serial-number
variable as 0 for the Alpha chip and 1 to 3 for the three kinds, which
differs for the Stud [ARC61 tape 2, cm-optional
`defs/beta/f6101/constant.lisp`; research survey §19, finding 14]; the
model reports 4, the value the router initialization tests (section 16.2).
The kinds differ in their router's buffer, injector, combining-row and
match-box counts (manual §21), which set the router registers' widths
(section 5.4); no other difference is known. The configuration names the
kind with a `chip` key (section 7.7), and the array reports it in every
chip's serial-number field; the router part takes its counts from it.

A test program names its machine. A snapshot names its machine by the
configuration hash, which covers the processor count, the memory size,
the section count, the first chip and the chip kinds, and a restore onto
a different machine fails (design §1.3; `design-snapshot.md` §5.4).

## 6. Algorithms and behavior

### 6.1 The step

Bundles are executed in issue order, one step each. A step runs the shape
of section 3.1 over bundle k, each section on its own decoded cycle and
selection (section 5.2). Only the sections in the bundle's mask
`clocked` take part: a section outside it gets no decoded cycle, no part
acts in it, its sense pipeline does not advance and nothing is recorded
for it, and sections share a decoded cycle only among the clocked ones
(`design-partitions.md` §6.11):

```text
step(b):
    if b has a decode-time stop:                        # taken at issue
        stop(it); return                                # (5.2); nothing
                                                        # has changed
    note bundle k-1's errors for recording (6.7)
    settle each part whose action in some clocked section's cycle
        declares node_rows                              # (7.2)
    for each range r inside one clocked section s, with its cycle c:
        the one part p whose action in c declares node_rows:
            p.rows(step, r, rows)                       # serial path only
    for each range r inside one clocked section s:
        fill_stored_lanes(step, s, r)                   # every chip's stored
                                                        # word at its row
    for bus in data lanes, check lanes, instruction bus, cube wires,
               global lines:                            # the fixed order
        for each range r inside one clocked section s, with its cycle c:
            for each driver d whose actions in c or c.selection[s]
                    declare it may drive bus:
                d.drive(step, bus, r, slot[d])          # reads pre and the
                                                        # buses resolved so far
        buses[bus] = resolve(bus, slots, b)             # may stop
    for each range r inside one clocked section s, with its cycle c:
        each part p acting in c or c.selection[s]:
            p.receive(step, r)                          # may stop, raise
                                                        # errors, record
        chips.receive(step, r)                          # last in the range;
                                                        # the only receive
                                                        # that writes chip
                                                        # state or memory
    for each range r inside one clocked section whose cycle includes
            the lights' action:
        lights.receive(step, r)                         # reads only the
                                                        # light inputs
    if step.stop: discard; stop(step.stop); return      # nothing has changed
    commit: memory funnel (written lanes), chips, parts, pending errors,
            clocked sections' sense pipelines (bundle k's outputs),
            written bits (6.4),
            the mark summary's committed facts (7.3)
```

Here `pre` is the state before the step, read through `step`. A drive
reads only `pre`, the decoded cycle and selection of its range's section
and the buses resolved before its own, and writes only its own slot; a
receive reads only `pre`, the same cycle and selection and the resolved
buses. The parts' receives keep their next state apart until the commit.
The chips' receive runs last in its range and alone writes chip state and
memory before the commit, into scratch on the serial path and in place on
the parallel path (section 6.12), so every receive reads `pre` on every
path (invariant I2). The front-panel lights' receive comes after every
range's receives. It reads only the light inputs, which the chips gather
from `pre`, the lights' own state and the bundle's cycle, and it raises
and records nothing (`design-panel.md` §6.1, P1), so its place among the
receives changes no result. It comes last so that the packed engine's
one-pass step, whose chips gather the inputs in their pass, calls it at
the same place (section 6.12).

The order of the buses is what lets a value cross from one bus to a
later one within the cycle, as the hardware does: a ROUTE's check lanes
are computed from its resolved data lanes
(section 6.6), a READ drives the instruction bus with the word it reads
(section 6.8), and a cube-wire transfer can send a value loaded from
memory in the same cycle (section 6.9). `resolve()` is one function per
bus:

- **Memory lanes,** data and then check. For every chip and each lane of
  the group, count the drivers. A lane with two or more drivers raises the
  stop `bus-conflict`. A lane that a write enable selects (section 6.6)
  and nobody drives raises `floating-write`. Otherwise the lane's value is
  its driver's, or, if undriven, the stored bit at the row: the memory
  drives every lane it does not write, which is how a read reaches the
  chips. The stored bits are already on the lanes: `fill_stored_lanes()`
  wrote every clocked chip's stored word there before any bus resolved,
  and the resolver overlays the drivers' levels on it (section 6.12).
  The row is the cycle's, or in a cycle whose part action declares
  `node_rows`, the row that part's rows hook gave the chip's node, for
  reading and for the write funnel alike. A part whose action declares
  `ecc_check_lanes` drives the check lanes it declares with E of the
  resolved data lanes, which the resolver computes, and its drive hook is
  not called for them (section 6.6).
- **Instruction bus.** Per section whose cycle reads the bus, which one
  predicate, `array_cycle_reads_bus()`, decides from the `reads_bus` of
  the cycle's actions: in a READ, the word of the chip the section's
  selection names, the register of the board it addresses, or nothing;
  in a register read, the readback register of the I/O board the
  section's I/O select names, or nothing (`design-framebuffer.md` §6.3);
  nothing reads 0xFFFF (section 6.8). `resolve_instr()` gathers each
  section's drivers from the slots; `settle_instr_bus()`, which the
  one-pass step calls too (section 6.12), holds the rule: it tests
  `array_cycle_reads_bus()`, gives the one driver's word or 0xFFFF, and
  writes the section's bus read for the pipeline, so a bus read the one
  pass takes, a register read on a machine without a board among them,
  settles as it would bus by bus. The bus-read rule (section 5.2) keeps
  a READ and a register read out of one cycle, and each admits one
  driver per section, so a section has at most one bus read and one
  driver, and a second driver is an internal failure. In every other
  section the sequencer drives the bus and the chips read INSTR from
  their section's decoded cycle.
- **Cube wires.** In a bundle in which some section's cube entry
  latches, the cube-wire part's `resolve` hook gives every chip's pins
  at once from the chips' drives, joining a wire only where both ends'
  sections are clocked and in one partition group; in any other bundle
  no chip drives the pins and nothing resolves (section 6.9;
  `design-router.md` §6.1).
- **Global lines.** Per section half, the OR of the chips' global pins,
  which the chips drive in ROUTE with the router's message-present term
  (section 6.10).

The rows hook runs on the serial path only, before the drives, for a
part whose action declares `node_rows`: it gives each node of its range
a row through `memory_row_index()`, recording `memory-address-alias`
through the step where it reduced a node's lines (section 5.5). Before
the step begins the array settles every such part through
`array_part_settled()`, the one caller of its settle hook (section 7.2),
so the hook reads the state the bundle starts from and need not
re-derive work the part keeps in flight; settling changes no canonical
value, so the step is the same either way. The rows are the step's,
read by the lane resolution, the write funnel, the memory checks and the
coverage of section 6.4, and such a bundle never runs on the parallel
path (section 6.13). Every reader takes a chip's row through one
accessor, `array_cycle_memory_row()`, which gives the part's row for the
chip's node in such a cycle and MADDR's row otherwise; a reader that
takes a whole row at once asks `array_cycle_row()`, which refuses, as
an internal failure, a cycle that takes per-node rows, so no reader can
fall back on the row 0 the decode leaves there. A row beyond the
memory, or a cycle that takes two parts' rows, fails the array with
`CM2_ERR_INTERNAL` (section 7.2).

Every driver of every bus is compared with the buses its action declared,
`drives` and `may_drive`, in the driver's section: the chips' actions in
its cycle, among them the cube entry, its select entry, and each acting
part's declaration. A driver outside them, or a bus declared in `drives`
and left undriven, fails the array with `CM2_ERR_INTERNAL`.

**Sections.** Every range the step driver hands a step function, a drive
or a receive lies inside one section, on every path, and `step` gives it
that section's decoded cycle, selection and section-wide latches.

A range is a run of whole 1,024-processor blocks, and a machine of two or
more sections has sections of whole blocks (section 7.1). A section is
therefore always a range, and one range type serves the sections, the
shards and the parts. The constraint removes the case of a block split
between sections instead of handling it. It excludes no machine that
existed, since every ganged configuration has sections of 8,192 or 16,384
processors (manual §3.2); it excludes only test machines with sections
smaller than a block.

The parallel and fused paths take bundles whose clocked sections each
decode to a cycle; the sections need not agree, and each keeps its own
selection and section-wide values (section 6.13). A shard whose blocks lie
in two or more sections runs each step function once per clocked section,
on its blocks in that section, and leaves the blocks of unclocked sections
untouched, so the rule holds there too. What crosses sections is then what
the buses and parts connect:

- the memory lanes connect a chip only to its own node's memory, SPRINT
  and FPU (manual §5.2), so each chip resolves its lanes under its own
  section's cycle;
- each sequencer's instruction bus reaches only its own section's
  processor boards [SEQSCH sheets 33, 36; manual §5.8] and the I/O
  boards of the backplanes it drives (`design-framebuffer.md` §6.2), and
  a board lies within one section (section 6.8), so a bus read in one
  section reaches no other;
- each sequencer receives two global lines and two CM error lines from
  its own section, one per half of the section by the inference
  `section-halves` (section 6.10), and takes the error lines into its own
  status logic [SEQSCH sheets 5, 38, 40-41]. A section's lines carry only
  its own chips, since each sequencer section is a complete parallel
  machine [TS87 p. 12; manual §3.2], and each chip drives its pins under
  its own section's cycle. What the lines do to the sequencers is the
  sequencer side's to model. A CM error that traps does so through
  vector 0, whose source is the Nexus's error line NEXUS ERROR; that the
  line carries the Nexus composite error, which a CM error sets, is an
  inference (companion §4.7; manual §8.5). The Nexus ORs the composite
  errors of a partition's sequencers, so an error in one section's chips
  traps every sequencer of the partition, the faulty one first for a
  parity error (`design-partitions.md` §6.5, `nexus-error-combine`), and
  it ORs the ganged sections' globals, the manual's inference (manual
  §7.6; `design-partitions.md` §6.6);
- the cube wires connect chips of different sections. Each chip drives its
  cube pins under its own section's cycle, SENDR from its section's
  CUBE-CNTL and WDS from its own register, in a bundle in which a section
  of its own partition group latches (section 6.9), and latches under
  its own, with LATCHR and WDR. A wire joins its two chips when both
  ends' sections are clocked and in one partition group, and then
  carries what its ends drive: nothing, which reads 0
  (`cube-pin-undriven`); one driver's value; or, when both ends drive
  and a chip latches, the stop `cube-wire-conflict`. A wire to a chip
  of a section the bundle does not clock or of another group is cut and
  carries only its own chip's drive (`cube-group-cut`;
  `design-router.md` §6.1). Within one section chips already send and
  latch on different terms, since the cube table treats the two cube
  groups differently and WDS and WDR are per chip (section 6.9), so the
  cube-wire part needs no rule for records that differ and declares the
  reach `CM2_ARRAY_REACH_ANY_RECORDS` (section 7.2). That the far chip's
  drive arrives in the same cycle rests on the sequencers stepping in
  lockstep, design §9.2's inference;
- the router connects no sections itself: its traffic leaves a chip on
  the cube pins, so the cube wires carry it, and the router part
  declares the reach `CM2_ARRAY_REACH_OWN_SECTION` and every action
  node-local (`design-router.md` §§3.1, 7.2).

Neither the cube wires nor the router read chip select. A chip meets them
on its cube pins, LatchR and SendR, and on its memory, global and error
pins; chip select reaches it on a pin of its own, LED-CS, which it samples
in READ, LOADI and RUG cycles [BETA pp. 6, 8-9, 28]. Records that differ
only in chip select therefore agree for both parts and run as one cycle.
Nothing else passes between sections: the section-wide latches, the
source fields and the written bits are kept per section (sections 5.3,
6.4), and so are the sense pipelines (section 5.6).

**Raising.** A step changes the machine beyond its state writes only
through five functions of `step`, which every step function and part hook
uses:

- `array_raise(step, action, reason, chip)` is the only way to stop.
  `action` must be one of the raising section's actions, an entry its
  cycle or its selection selected or an acting part's declaration, and
  it must list `reason` in `stops`. `resolve()` raises the two lane
  reasons through the same function, which accepts them when the lane
  rule of section 7.3 leaves them open on the declared drivers. Any
  other call fails the array with `CM2_ERR_INTERNAL` naming the bundle,
  the action and the reason. `chip` is the raising chip, or
  `ARRAY_NO_CHIP` for a raise that no single chip makes, such as a
  strict-mode stop for an inference that the step driver records or that
  the decoded cycle alone decides.
- `array_raise_error(step, action, code, chip)` is the only way to raise
  an error code (section 6.7). It accepts a code that `action` lists in
  `errors`, and a memory-check code (2, 3 or 4) or the part code (7) only
  when the bundle's `may_raise_error` mark is set; anything else fails
  the array with `CM2_ERR_INTERNAL`.
- `array_record(step, inference, chip)` is the only way a step records an
  inference. In strict mode it raises `strict-inference`, naming the
  inference, `chip` and no action, which strict mode's `may_stop` covers.
  The step driver records the inferences it decides from what it keeps
  itself and from the bundle's declarations: `power-up-zero` from the
  written bits (section 6.4), those that source fields carry (section
  6.13), those the section's `inferred` mask names, those of the values
  the section's provenance marks and its cycle uses (section 5.2), and
  those the decoded cycle and the section's selection alone decide,
  such as must-be-zero bits (section 5.2) and an aliased row the
  cycle's actions use (section 5.5), through `record_cycle_inferences()`
  (section 6.18). It records them bundle by bundle in issue order on
  every path, naming `ARRAY_NO_CHIP`, except that a selection's outcome
  names the selected chip where the selection names one. Every other
  inference is recorded by the step function that exercises it, on
  whatever range it runs, so every path collects the same set for the
  bundle. It names the chip whose state exercises it, for a node's
  state the node's even chip, so that the record is the same whichever
  range makes it. The step collects the
  inferences recorded for a bundle and writes them into the machine's
  record when it commits, with the bundle's cycle; a bundle that stops
  commits nothing, so only its stop record survives, which names the
  inference of a strict-mode stop.
- `array_output(step, section, half, outputs)` contributes to the
  bundle's sense outputs (section 5.6).
- `array_part_late_global(step, action, chip)` asserts the late global
  line of the half that holds `chip` (section 6.10). It accepts only an
  acting part's action that declares `late_global`, and a chip the
  caller reaches; anything else fails the array with `CM2_ERR_INTERNAL`.

**Precedence.** When a step raises several stops, it keeps the least in
one order, which compares the fields of the stop record (section 5.7) one
after another: the chip, `ARRAY_NO_CHIP` coming after every chip by its
value; then the reason, by its value (section 9.2); then the action, in
the order of the actions of a section, its cycle's entries in
`array_table_t` order, its select entry, then the parts' declarations in
`cm2_array_part_t` order, with no action after every action; then the
inference, in the registry's order. The last key separates two
`strict-inference` stops that name the same chip, or none, and differ only
in their inference, such as a LOADA's must-be-zero bits and its aliased
address, which both name no chip. Every field of the record but the
bundle's cycle takes part, so two stops that the record would show
differently are always ordered, and the stop depends on neither the path
nor the order of evaluation. Decode-time stops, which name
`ARRAY_NO_CHIP`, are taken at issue, by section first and then by the same
order (section 5.2); they never meet a step's raises, because a bundle
with one never steps.

On the serial path these functions write the step's stop slot, pending
errors, the machine's inference record with the bundle's cycle, and the
bundle's outputs. On the parallel path and in fused kernels they write
per-shard, per-bundle slots that the driver reduces after the barrier.
Every check of the step (an undeclared stop or error code, a memory-check
code without the mark, a driver outside its declaration) fails through one
function, `array_fail()`. On the serial path it fails the array at once.
On the parallel path it sets the shard's *fail bit* and keeps one failure:
the first by bundle in the run, then by chip, with `ARRAY_NO_CHIP` last,
then by action in the order above, then by the check that failed and what
it names (a reason, an error code, a bus or an inference), so that two
failures the report would show differently are ordered. There every raise
of a stop goes to `array_fail()` too, since a cycle on those paths
declares no stop. After the barrier the driver fails the array with
`CM2_ERR_INTERNAL` when any fail bit is set, naming the failure that the
same order picks over the shards, so a failure on a chip is reported at
that chip whatever the shard count (sections 6.12 to 6.14). A receive
returns nothing and has no other way to change these, so a stop or an
error that no action declares cannot be raised silently on any path
(invariant I13).

A modeled stop leaves the array as it was after bundle k−1: memory,
latches, registers, pending errors and sense pipelines are unchanged, and
bundles queued after k are discarded. The stop record names bundle k's
cycle, the reason, the chip the precedence picked, the action and, for
`strict-inference`, the inference (section 5.7).

The packed engine runs this step with the step functions of section 6.12,
in place on the parallel path and into scratch on the serial path, which
commits only after the checks, exactly as the pseudocode does.

### 6.2 Truth tables and the ALU

Each processor's ALU has three inputs, the A and B latches and the F
latch, and two outputs, sum and carry. ALU-SUM and ALU-CARRY are 8-bit
truth tables, and bit n of a table is the output for n = 4A + 2B + F
[BETA pp. 4-5]. The outputs exist only inside a cycle: STORE uses both,
and RUG-R-A and RUG-R-C route memory data past them (section 6.3).

The reference engine indexes the table: `(table >> (4*a + 2*b + f)) & 1`,
with a, b and f each 0 or 1, so the shift is at most 7. The packed engine
computes the same function with seven bitwise selects per word, as design
§5.4 gives it; the 256 tables and 8 input combinations are tested
exhaustively in both engines.

### 6.3 Cycle semantics

The table gives, per opcode, what each processor and chip does. "mem"
is the corrected word the chip reads at the cycle's row (section 6.6);
"flip(x)" is x permuted by the chip's flipper (section 6.5); a bracket
names the parts involved. Every row is cited; deviations from the
specification and inferences are named in the last column and argued in
section 16.2.

| Opcode | Loads | Drives | Mode | Errors checked | Source and notes |
|---|---|---|---|---|---|
| NOP | nothing | nothing | none | none | BETA p. 7. Bundle k−1's pending error is still recorded and signalled (inference `pending-error-any-opcode`) |
| LOADA | ALU-CARRY ← ALUC; F ← flag FLAGR (flag 6: the router's grant [router, observable]); A, C ← mem; I/O latch ← 1 where the chip's I/O line is high, else 0; `io-from-pin` ← whether the line is released; if BSEL, B ← cube-in, or ← the route bus where the chip's WDS is 19 [router, observable] | nothing | PMODE or Parity-p | instruction parity, memory | BETA pp. 6-7, 16, 23. What LOADA does to the router's latches (RBI, heart-out and the parity latches; inference `router-transfers`, where BETA p. 17 says it resets heart-out) the router-pending field notes for the router's next action (section 6.13; `design-router.md` §6.5). The I/O line is chip state that only the I/O-line entry loads (section 5.3), so a LOADA involves no part; a released line latches 0 (inference `io-pin-released`) |
| LOADB | ALU-SUM ← ALUS; COND ← flag COND XOR INV (flag 6: the router's grant [router, observable]); B, R ← mem | nothing | PMODE or Parity-p | instruction parity, memory | BETA pp. 6, 8 |
| STORE | where COND: flag FLAGW ← carry (flag 6: the `flag6` plane ← R in every processor, whatever COND, inference `request-write`, BETA p. 5; flags 4, 5 and 7: nothing, 4 and 5 by inference `reserved-flag-write`; section 6.4); global latch ← NOR over processors of (COND AND carry); edge latch ← EDGE; cube-select ← CUBE XOR cube-sel-xor | data lanes: flip(sum) where COND, C where not; check lanes; global pin | PMODE or Parity-p | instruction parity | BETA pp. 8, 16, 18, 29. The condition term of the global, section 6.10. No memory read, so no memory check (section 16.2). What STORE does to the router's latches (RBI from RBP, the parity command from CUBE), the router-pending field notes for the router's next action (section 6.13; `design-router.md` §6.5) |
| READ | CS latch | the selected chip: instruction bus ← mem, unpermuted | Parity-p | the selected chip: memory | BETA pp. 8, 21, 29. No instruction parity check. The word driven is the corrected one (inference `read-data-corrected`) |
| LOADI | A ← INSTR, bit p to processor p (inference `loadi-bit-order`); C ← mem; ALU-SUM ← 0xF0; COND ← chip selected; CS latch | nothing | Parity-p | instruction parity; memory (inference `memory-check-in-loadi`) | BETA pp. 6, 8-9, 11-12, 29 |
| ROUTE | RBP ← the half of the data lanes `odd` names, pins 8-15 when it is 1 and pins 0-7 when it is 0; router state [router, observable] | the other half ← the router output (inference `router-buffer-write`) [router, observable]; check lanes ← P of the resolved data lanes (inference `route-check-lanes`); global pin ← the router's message-present term [router, observable] | parity | instruction parity, memory (the stored check bit 0, section 6.7), message parity [router] | BETA pp. 9, 21, 29; manual §4.3; `design-router.md` §§6.4, 6.14, 6.15 |
| RUG-W-A | register REG ← A; C ← mem | nothing | PMODE or Parity-p | instruction parity, memory | BETA pp. 9, 11 |
| RUG-W-C | register REG ← C; A ← mem | nothing | PMODE or Parity-p | instruction parity, memory | BETA pp. 9, 11 |
| RUG-R-A | A ← register REG; ALU-SUM ← 0xF0; COND ← 0 | data lanes ← flip(C); check lanes | PMODE or Parity-p | instruction parity | BETA pp. 6, 9, 12 (section 16.2: p. 12's slip) |
| RUG-R-C | C ← register REG; ALU-SUM ← 0xF0; COND ← 1 | data lanes ← flip(A); check lanes | PMODE or Parity-p | instruction parity | BETA pp. 6, 9, 12 |
| RUG-NEWS | R, cube-in ← mem | nothing | PMODE or Parity-p | instruction parity, memory | BETA pp. 9-10, 24 |
| RUG-CUBE | cube-in ← mem | nothing | PMODE or Parity-p | instruction parity, memory | BETA p. 10 |
| RUG op 6 | nothing | nothing | none | instruction parity | reserved [BETA p. 10]; treated as a no-op (inference `rug-reserved-no-op`): the 1991 microcode issues it only in words that write nothing (section 16.2) |
| RUG op 4 | — | — | — | — | reserved [BETA p. 10]; modeled stop `reserved-rug-op` |

Every RUG operation also latches the CS latch [BETA pp. 6, 9]. The
register a RUG operation names is read or written through the RUG map of
section 5.4: a router-owned register goes to the router part, a read as
[router, observable] and a write as [router, internal]; a chip register
follows that table's read and write columns, and a read of register 26
is an observable router use, served on the chips whose WDS is 19.
"Mode" names what selects parity mode; ECC mode applies otherwise
(section 6.6). In every
cycle but NOP and READ, a section record that forces CM-PARITY-ERROR
raises the instruction-parity error on every chip of its section
[BETA pp. 7, 21; companion §3.9];
the cycle still executes (inference `parity-error-executes`). A READ
with a forced parity error raises nothing on the chips.

The Drives column is what the opcode entries declare (section 5.2). The
lanes a STORE, RUG-R-A or RUG-R-C drives are in `drives`, since every chip
drives them. READ's instruction bus and STORE's global pin are in
`may_drive`: in each section only a selected chip drives the bus, and
Global-Enable gates the pin (section 6.10). The READ entry also declares
`reads_bus`, as the I/O system's register read does (section 6.1). No
part drives in ROUTE: the chips drive the written half with the router
output and the global pin with the router's message-present term, both
read through the router's `value` hook (section 7.2). ROUTE has two
opcode entries, split by `odd` through the PMODE slot of the opcode
index, which is INSTR bit 15 for every opcode: with `odd` 1 the entry
drives LO and the check lanes, with `odd` 0 HI and the check lanes, and
each declares the global pin in `may_drive`, the router's observable
use and the
memory-check errors (`design-router.md` §7.4). The cube table declares
the cube pins (section 6.9). The select table's entries for a READ and a
LOADI that address a board are observable uses of the matrix board,
since what a board register does beyond the board is not known, and are
not node-local;
the READ entry declares the instruction bus in `may_drive` for the board.
Both declare `part-unmodeled`, which the board raises for a register its
model does not cover (section 7.2). A section's select entry follows its
own selection, so a board drives only its own section's bus.

The I/O table, `ARRAY_TABLE_IO`, is indexed by IO-CNTL. Codes 3 and 5,
READ-BLOCK, select the read entry: it declares the I/O system in
`value_parts` and loads `io-line` in every chip of each clocked section
with `array_step_part_value()`'s answer for the value kind
`ARRAY_VALUE_IO_LINE`, the line the I/O system drives on the chip or
released. Codes 4 and 6, WRITE-BLOCK, select the write entry, which
loads every chip's `io-line` released and declares no value part, since
a board drives no line in a write. The other codes have no entry, the
table's slot in the cycle being NULL, as an action that declares nothing
is. Neither I/O-line entry drives a bus, so neither meets
the value condition of section 6.12. With the I/O system absent the
read entry's answer is 0, released, as for every absent part, so every
line stays released; with it modeled, each entry shares its cycle with
the part's block command, whose action is not node-local
(`design-framebuffer.md` §§5.3, 7.2). In the packed engine both entries
run in the section receive that both steps end in, after the opcode's
step function and beside the cube latch: the read entry writes each
chip's line of the next line array from its value read, and the write
entry writes the section's words of the next line array released. The
step functions read the current arrays and write the next ones, so a
LOADA in the same cycle reads the lines before the step, and neither
the one-pass STORE nor the LOADA kernel writes a line.

Five rules close the table:

- **Undefined field values stop.** A FLAGR or COND field of 4 or 5
  [BETA p. 5], RUG op 4, and WE-CNTL 3 are decode-time stops (section
  9.2). A FLAGW of 4 or 5 is not: BETA leaves the effect of the write
  undefined [BETA p. 5], and the model writes nothing, as for FLAGW 7
  (inference `reserved-flag-write`, section 6.4). A RUG read of
  register 26 stops in the receive of each chip whose WDS is not 19
  (section 5.4).
- **Actions that involve another part.** A bracket names the part and
  how the action uses it: *internal* when the action changes only that
  part's state, *observable* when the chips read the part's state or the
  part drives a bus. The action entries carry the same marks
  (section 5.2), and section 7.2 gives the one rule for an unmodeled part:
  internal actions are skipped and observable ones stop.
- **Flag 7 reads 0 and ignores writes** [BETA p. 5]; a STORE with FLAGW
  7 writes no flag.
- **Ordering within a cycle.** Every load reads the state before the
  cycle. The RUG pipelines depend on it: a RUG-W-C writes the register
  from the C latch that the preceding RUG-W-A loaded while it loads A
  from memory, and a RUG-R-A drives flip(C) while A takes the register
  [BETA pp. 11-12].
- **The STORE reads ALU-SUM and COND as they stand.** RUG-R-A and RUG-R-C
  load ALU-SUM so that the sum reads A, and COND with 0 and with 1
  respectively; a note on the same page says the implementation bypasses
  the ALU and need not disturb either [BETA p. 9]. The model follows the
  cycle definitions and records the inference `rug-read-side-effects`
  when a cycle reads an ALU-SUM or COND that a RUG read set, through the
  driver's source fields (section 6.13).

### 6.4 Flags and written state

The four general flags, the zero flag and `flag6` are planes. Flags 4
and 5 hold nothing: a LOADA or LOADB that reads one stops, and a STORE
that writes one writes no flag, as one that writes the zero flag, while
its other actions (memory, the global latch, cube-select) take place as
in any STORE, and records `reserved-flag-write`. BETA marks the two not
writable and leaves the effect of a write undefined [BETA p. 5]; TMC's 1991
chip test writes all ones and all zeros into flags 4 to 7 under a
COND of 1, requires flags 0 to 3 unchanged after each write, and never
reads flags 4 to 7; and the 6.1.04 microcode writes flags 4 and 5 in a
routine that spreads and the many-collisions get use (research survey
§61). No 1991 routine is known to read either, and no source says what
a read returns, so a read stays a stop.

A STORE with FLAGW 6 writes `flag6`, the router request flag REQUEST,
from R, the bit the last LOADB read, not from the carry, and
in every processor whatever COND (inference `request-write`): BETA's
table of flags says a write of flag 6 strobes what the last LOADB read
into the router's request latch [BETA p. 5], and the 1991 send writes
flag 6 under a COND that is 0 everywhere (`design-router.md` §6.6). Its
write entry declares no
router use. A read of flag 6 returns the router's grant, an observable
router use served by the router's `value` hook, and declares the
`flag6` item among its reads (section 6.3; `design-router.md` §§5.2,
6.6). A flag write in a STORE is masked by COND per processor [BETA
pp. 4, 8], so a flag
plane update is `flag = (cond & carry) | (~cond & flag)`, while the
strobe of `flag6` is `flag6 = r`, which loads every element.

The array records, for each section, which state has been written in it
since power-up, one bit per item: per memory row, per plane, per
section-wide latch, and per kind of per-chip element (each per-chip latch
of section 5.3 and each chip-owned RUG field; the source fields, the
serial number and the I/O line, which hold no power-up content of the
chip, have none). A set bit means that every
element of the item in the section has been loaded since power-up, so
none of them holds a power-up value (invariant I15). Two things set a
bit, and nothing else: a step whose loads reach every element of the item
in the section, and a restore of the bit itself, which sets or clears it
as a snapshot or a test program's `init written` states it.

**Coverage.** Whether a step's loads reach every element is a fact of the
step, not of its cycle alone: a STORE loads its flag only in the
processors whose COND is set, so the same cycle completes the flag in one
state and not in another. Each load therefore reaches a set of elements,
its *extent*, and a step's *coverage* of an item in a section is the
union of the extents of its loads of the item. The step sets the bit when
its coverage holds every element of the section. The extent is the one
section 6.3's table gives the load: every element for most loads; the
processors whose COND is set for a STORE's flag; for a latch under
LATCHR, the processors that each latching chip's WDR and cube-select name
(section 6.9), and none on a chip that does not latch; and for a memory
write, each chip whose write loads both halves of its word at the cycle's
row, which is no chip in a write of one half. In a cycle that takes a
part's per-node rows, the row is the one row every node of the section
used; when the nodes' rows differ, the write completes no row, since no
row is loaded in every chip of the section. Error recording
(section 6.7) happens in whatever cycle follows an error, whatever its
actions, so it is no action's load and sets no bit.

Coverage is computed where the elements are stored. The reference engine's
checked accessors take each load's extent as a mask and mark the elements
it reaches; its coverage of an item is the marked set, and a step that
marks an element twice fails the engine's own tests, which keeps every
item to one load per step. The packed engine's step functions store whole
words over their range, so a load of every element needs nothing more. A
load that keeps some processors' old values goes through the masked store,
which merges the value under the extent, is applied to every word of the
range, and ANDs the extent, padding counted as loaded, into the coverage;
the write funnel folds in each chip's write (section 5.5). On the serial
path the coverage is the step's, per section. On the parallel path and in
fused kernels each shard keeps it per bundle and section in its slots, as
a mask over item kinds whose bit stays set while every load of the kind in
the shard's blocks reached every element, and the driver takes the AND
over the shards (section 6.13).

A flag cleared by a STORE with COND set in every processor of its
section, as a LOADB of flag 7 with INV set or a RUG-R-C leaves it,
therefore counts as written, and so do the flags the software clears at
power-up [BETA p. 26] when it clears them that way. A clear under a
partial COND leaves the flag unwritten, and a later read records
`power-up-zero`, on which the processors the clear skipped do depend.
Coverage is per step: an item that two steps load in parts, as two
STOREs under complementary conditions do, stays unwritten. That can add
a record no value depends on, but never miss one.

Restoring an element leaves the bits alone: one chip's element is not
the whole item, and a bit set by a partial restore would hide the
power-up value of the chips not restored. After such a restore the item
still counts as unwritten, and a read of it records `power-up-zero`, on
which the chips not restored do depend.

Each action carries, from the table of section 6.3, the items it reads
and the items it loads in all or part of their elements: its `reads` and
`writes` (section 5.2). For each bundle, in issue order and on every
path, the step driver records the inference `power-up-zero` when a
section's actions read an item whose bit is clear in that section, and
then sets that section's bits of the items in its actions' `writes` that
the step's coverage completes. The record depends only on the decoded
cycles and the bits, and the update also on the coverage: on the serial
path the check precedes the commit, so that a strict-mode stop leaves
the state unchanged, and after a parallel or fused run the driver
performs both bundle by bundle (sections 6.13, 6.14). The reference
engine reads and stores state only through accessors that check the item
against the cycle's `reads` and `writes`, so a read or a load the table
omits fails the reference engine's own tests. The packed engine uses the
sets, and the differential suite compares the inference records and the
written bits after every bundle, so the two engines' coverage cannot
differ unnoticed.

### 6.5 The flipper

The flipper permutes a chip's 16 sum outputs before a STORE drives them,
and the C or A latch in RUG-R-A and RUG-R-C [BETA pp. 9, 18-20]. It is
four stages of eight exchangers. The 32 control bits are
`control = flip0 | flip1 << 16`; bit 8s + k controls exchanger k of
stage s, for s from 0 to 3. Stage s exchanges positions i and i + 2^s,
and its exchangers take the positions i whose bit s is clear in
increasing order: stage 0 pairs (0,1), (2,3) up to (14,15); stage 1 pairs
(0,2), (1,3), (4,6), (5,7) and so on; stage 2 pairs (0,4) to (3,7) and
(8,12) to (11,15); stage 3 pairs (0,8) to (7,15). The stages apply in
order 0, 1, 2, 3 to the vector of sums, whose position p starts as
processor p's sum, and position p of the result drives memory pin p
[BETA pp. 19-20, Tables I and III].

BETA's tables fix this reading. The 1991 table of control bits equals
Table I, and under this reading every row of Table III gives its listed
permutation from its Flip0 and Flip1 values, as does every named setting
of the 1991 software, while under the inverse reading, with pin p's sum
sent to the processor the entry names, only 7 of the 25 rows and 23 of
the 41 settings do (research survey §19, finding 6). For example,
FORWARD has flip0 = 0x55FF and flip1 = 0x0111, and pin p receives the
sum of processor (p + 15) mod 16.

The model implements the network, not the names: a chip permutes by
whatever control bits its flip registers hold. The names are the
software's, and seven of them, WEST, EAST, NORTH, SOUTH, X, Y and Z,
stand for other settings in the 1991 table than in Table III, each
consistent with its own permutation; the 1991 table also adds IFLIP-0 to
IFLIP-15 (research survey §19, finding 6; section 16.2). Which table the
software loads from changes the permutation a name means, not what the
chip does with the bits. Test programs therefore give flipper settings as
control values, and the pinned tests check the settings of both tables
against their permutations.

The reference engine applies the 32 exchanges to an array of 16 bits.
The packed engine keeps, per 64-bit word of a row, four masks derived from
the flip registers of the word's four chips, and applies each stage as a
delta swap: `t = ((x >> d) ^ x) & m[s]; x ^= t ^ (t << d)` with d = 2^s.
The masks are rederived when a RUG write to a flip register commits
and when a restore changes one, and with them, for each 1,024-processor
block the rederived words touch, a flag that says every word's masks in
the block are zero. The fast path `array-flip-skip` skips the four
swaps of a whole block, without looking at its masks, when its flag is
set (section 6.18).
With random flip registers the flipper takes 20% of a bundle at 8,192
processors, 81 of 400 ns for the scan and the flip (host measurements
§21, measured on a build whose every STORE scans the masks), and
software leaves the flippers at the identity outside permutation code.

### 6.6 The memory port

**Mode.** For each chip and cycle, the memory port runs in parity mode
when the opcode has a PMODE bit and it is set (LOADA, LOADB, STORE, RUG),
when the chip's Parity-p bit is set, or in ROUTE; otherwise in ECC mode
[BETA pp. 7-9, 16, 21]. G(D) denotes the mode's check bits of a data word
D: E(D) in ECC mode, P(D) in parity mode (section 5.5).

**Write enables.** WE-CNTL 0 writes nothing, 1 both halves, 2 one half
chosen by the odd flip-flop (WE LO when it is 1, WE HI when it is 0;
`odd-before-change` when the issuing word changed the flip-flop, section
5.2), and 3 stops [companion §3.11]. WE LO writes data lanes 0-7 and WE HI
lanes 8-15, the halves ROUTE writes and reads [BETA p. 9], and the check
lanes are written whenever either half is (inference `partial-write`).

**What a chip drives.** A chip that drives its data lanes (STORE,
RUG-R-A, RUG-R-C) drives its check lanes too, with G of the word it
drives: BETA describes check pin 0 as written in parity mode and check
pins 1-5 as copies of data pins 1-5 [BETA p. 21], and the pins are
bidirectional [BETA p. 30]. In ROUTE the chip drives one half of the
data lanes with the router output, which it reads through the router's
`value` hook, and the memory drives the other [BETA p. 9]: with `odd` 1
the chip drives pins 0-7 and the router loads RBP from pins 8-15, and
with `odd` 0 the halves swap (`design-router.md` §6.14). The chip drives
its check lanes with P of the resolved data lanes, both halves
(inference `route-check-lanes`): BETA runs ROUTE in parity mode, writes
and reads its memory in halves, and keeps each half to an even number of
ones so that the parity bit is always zero, once the router buffers have
been zeroed in parity mode [BETA p. 21]. The chip can drive the check
lanes from the resolved data lanes because the check lanes resolve after
them (section 6.1). Two other readings fit the same text: a chip that
drives check pin 0 with 0, which equals P's bit 0 while each half keeps
an even weight, and a chip that leaves the check lanes unwritten in
ROUTE, keeping the stored bits. The model takes the reading under which
ROUTE writes like every other parity-mode cycle. A parity-mode read
compares check bit 0 only, so the readings part only where a later
ECC-mode read meets a router buffer's row, and the inference's record
marks every ROUTE that writes. RUG-NEWS and RUG-CUBE drive nothing: they
load from memory by their own definitions [BETA pp. 9-10, 24], although
BETA's general RUG text ties the memory drivers to the R/W bit
[BETA pp. 10, 30] (section 16.2).

**What a part drives and reads.** A part drives data lanes through its
drive hook. A part whose action declares `ecc_check_lanes` drives the
check lanes of every chip whose data lanes it drives with E of the
resolved data lanes, which the resolver computes after the data lanes,
so the part never computes check bits; SPRINT's stores are of this kind
(`design-sprint-fpu.md` §6.7). A part that latches the lanes, as SPRINT's
memory-bus writes do, reads them through `array_step_node_words()`
(section 7.2), which gives each chip's ECC syndrome K XOR E(D) of the
resolved lanes, whoever drove them: memory, a chip in either mode, or a
part. The part applies its own check; nothing in the chips' error
register changes.

**Writing.** After `resolve()`, the commit stores every written chip
through the write funnel of section 5.5: the written halves take the
resolved data lanes, the check bits take the resolved check lanes. A full
write in ECC mode by the chip itself therefore stores a word with zero
deviation, and so does a full write by a part that declares
`ecc_check_lanes`.

**Reading.** A chip that loads from memory receives the resolved lanes,
D and K, and computes the syndrome s = K XOR G(D):

- **ECC mode.** s = 0: the word is clean. s equals the column
  E(1 << i) XOR E(0) of data bit i: the chip receives D with bit i
  inverted and raises CORRECTED-MEMORY-ERROR (code 3). s has one bit set:
  a check bit was wrong, the chip receives D and raises code 3. Any other
  syndrome raises UNCORRECTABLE-MEMORY-ERROR (code 4) and the chip
  receives D as read [BETA pp. 21-22; 1991 syndrome table, ARC61 tape 2,
  cm-optional `defs/beta/f6101/ecc.lisp`]. Of the 64 syndromes, 1 is
  clean, 16 are data columns, 6 are single check bits, 31 have even
  weight, and 10 have odd weight and match no column; BETA guarantees
  detection only for the even ones, and the model treats the odd ones as
  the 1991 table does (inference `uncorrectable-syndrome`).
- **Parity mode.** The chip compares check bit 0 with the even parity of
  D, and a mismatch raises MEMORY-PARITY-ERROR (code 2); check bits 1-5
  are not compared. BETA says the chip "expects to read an even parity
  bit" [BETA p. 21], and the 1991 software's search for a word that fails
  in parity mode tests bit 0 alone [ARC61 tape 2, cm-optional
  `defs/beta/f6101/ecc.lisp`]. In ROUTE, whose check lanes carry the
  chip's own drive, K is the stored check bits (section 6.7).

In the packed engine, a read of a word no part drives finds its ECC-mode
syndrome in the deviation store: s = Δ. A row whose deviation unit is
uncommitted is clean in ECC mode for every chip, and the read kernel
loads the row and nothing else. Parity mode computes s = Δ XOR E(D) XOR
P(D) per chip.

**Worked example.** Word 73 (0x0049) has E = 0x38 and P = 0x09. Written
in parity mode it is stored with K = 0x09 and Δ = 0x31. Read in parity
mode, bit 0 of K matches the parity of 73 (odd number of ones gives 1),
so it is clean. Read in ECC mode, s = 0x31, which is the column of data
bit 0: the chip receives 72 and raises code 3, a silent change of data if
Signal-All is clear. A mode change therefore needs a word valid in both
modes. BETA suggests 16 [BETA p. 21], but E(16) = 0x25 and P(16) = 0x11;
the 1991 software computes the first such word, 205 (0x00CD), instead
[ARC61 tape 2, cm-optional `defs/beta/f6101/ecc.lisp`]. Of the 65,536
words, 1,024 have E = P.

### 6.7 Errors

**Raising.** Each chip collects, per cycle, the one-hot error codes of
section 5.4 (bit n of the code field for code n): code 1 for a forced
instruction-parity error, codes 2 to 4 from its memory check, code 5 for a
RUG access to register 30 (section 5.4), and code 0 from the router
[router]. Each is raised through `array_raise_error()` by the action that
declares it (section 6.1). Several codes can be raised in one cycle, and
then several bits are set [1991 error finder, ARC61 tape 2, cm-optional
`hardware/error/f6101/find-cm-error.lisp`]. The cycle's syndrome is K XOR
G(D) over the resolved lanes, which is zero whenever the chip drove the
lanes itself; a memory check outside parity and ECC modes leaves a
syndrome of zero. ROUTE is the exception, since the chip drives its
check lanes from the resolved data lanes and a check of them would
always pass: its memory check compares the stored check bit 0 of the
word, from memory as it stood before the step, with the even parity of
the resolved data lanes, a mismatch raising code 2, and its syndrome is
the stored check bits XOR P of the resolved data lanes (inference
`route-memory-check`, `design-router.md` §6.14).

**The part code.** Code 7, `ARRAY_ERROR_PART`, is a part's own error
output, raised through the same function by a part action that declares
it, with the raising node's even chip. It joins the error line of that
chip's half in the raising bundle's outputs, under no chip enable, since
the part's own enables already gate it; it enters no chip's error
register and is never recorded there. SPRINT is its user
(`design-sprint-fpu.md` §6.7). A reserved code keeps one error funnel,
one declaration in `errors` and one mark rule for the chips and the
parts.

**Recording.** A chip's errors of bundle k are recorded in its error
register in the step of bundle k+1: the code field and the syndrome field
are replaced by the codes and the syndrome of bundle k. The register
holds its codes and syndrome until the next recorded error replaces
them: a bundle k that raised no error leaves it as it was. They are not
recorded when bundle k or bundle k+1 reads or writes register 19
[BETA pp. 14, 21]. Bundle k+1's opcode does not matter (inference
`pending-error-any-opcode`): BETA's NOP leaves the error pin undriven and
an unselected READ drives no error [BETA pp. 7, 29], but an error followed
by either would then be lost, and microcode follows array cycles with
NOPs constantly. The syndrome is recorded with every error, not only with
memory errors (inference `error-register-contents`).

**Signalling.** A chip's error pin carries bundle k's errors during the
array cycle that executes bundle k+1 [BETA pp. 21, 29]: it is asserted
when Error-Enable is set and a code other than 3 was raised, or code 3
with Signal-All-Errors set [BETA pp. 14, 22]. Error-Enable and
Signal-All-Errors are taken as they stand after bundle k's step
(inference `error-pin-enables`: BETA gives the pin's cycle, not when it
samples the enables). A cycle that can raise an error reads the enables,
and its action declares them among its reads, so a strict run stops at
such a cycle whose enables were never written, and `power-up-zero`
records their use; a register-19 write is the exception: it replaces the
enables, and its cycle declares no reads of them. BETA p. 14 calls the
single-bit code 4, while its own Table IX and the 1991 definitions make
it 3 (section 16.2).

### 6.8 Chip selection, READ and LOADI

**The chip-select register.** Each section record carries its
sequencer's chip-select register as it stands for the bundle's own
nanoinstruction (section 5.1), and each sequencer drives its register to
its own section's processor boards only. The register has 13 bits. The
sequencer board latches bit 12 with bits 7:0, takes bits 11:8 from a
registered PAL whose other inputs are CM DRW, the UC ID and the board
configuration, and drives bit 12 to the processor boards on a line
named REG0, beside bits 4:0 as a chip address and bits 8:5 as a board
address [SEQSCH sheets 33, 36;
manual §5.8]. The 1991 software sets bit 12 to reach a matrix board's
register block, the matrix RUG, with the board number in bits 11:5 and
the register in bits 4:0; that a matrix board is a processor board of 32
chips, and that bit 12 is the REG0 line that makes a board answer with
its registers, are the manual's inferences (manual §5.8; research survey
§19, finding 13).

**Selection** (inferences `chip-select-decode` and
`chip-select-unmatched`). One function, `selected_chip()`, reduces a
section's value to what it addresses in that section, the only place a
chip-select value becomes an index; `array_select()` calls it at issue,
once for each section (section 5.2). A section's value reaches only that
section's chips and boards:

- bit 12 clear and bits 11:0 equal to the physical chip address of a chip
  of the section: that chip is selected (`chip-select-decode`). A chip's
  physical address is the array parameter `first_chip`, 0 in every
  machine a configuration builds, plus the chip's index in the array
  (section 1.3).
- bit 12 set and bits 11:5 naming a board of the section, the board whose
  chips have the physical addresses 32 × bits 11:5 to 32 × bits 11:5 +
  31: no chip is selected, and a READ or LOADI addresses register
  bits 4:0 of that board (section 7.2); other opcodes address nothing
  (`chip-select-decode`).
- any other value selects nothing in the section
  (`chip-select-unmatched`), whether it names a chip or board of another
  section, of another partition, or of no machine at all. The boards of
  a section see only their own section's lines, so the three cases are
  one to them, and the model does not tell them apart.

A board belongs to the section that holds its chips. `first_chip` is a
multiple of 32, and a machine of two or more sections has sections of
whole 1,024-processor blocks, two boards each (section 7.1), so every
board lies in one section; a machine of one section smaller than a board
holds one partial board. A selection indexes chips and boards from
`first_chip`: the board at physical chips 32b to 32b + 31 is
board b − `first_chip`/32 of the array, and its first chip is chip
32b − `first_chip`.

The evidence is the software's, and it uses every kind of outcome.
Routines that read or write one chip compute the value as the chip's
index plus the partition's physical chip offset, the same in every
section, which the 1991 cold boot derives from the Nexus port and the
configured size and keeps in scratch RAM; they rely on the section that
holds the chip answering and on every other reading all ones [ARC61
tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp`,
`boot/beta/f6101/boot.lisp`; manual §5.7, §5.8; research survey §19,
finding 11]. Other routines add each sequencer's own chip offset
instead, the lowest physical chip address in its section, so that every
section addresses its own chip in the same word [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-read-write.lisp`,
`paris/hardware/common/f6101/time-sharing-uc.lisp`,
`paris/hardware/router/f6102/backward.lisp`]. Cold boot finds that
offset on every sequencer separately: after zeroing a scratch word in
every chip, each sequencer reads the chip-select values 4064, 4032 and so
on down to 0, a board apart, and keeps the smallest whose READ returns
zero, so a value naming another section's chip, or no chip, must leave
its section's bus reading other than zero [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`,
find-uc-chip-offset-internal; `defs/beta/f6101/scratch-ram-defs.lisp`].
How the processor boards decode the lines is unknown
(manual §22, question 15): what bits 11:9 select, whether some value
selects every chip or none, and how the decode differs between board
revisions. On the sequencer board the PAL's equations are not on the
drawings, so what the register holds in bits 11:8 for a value the
software writes is not known either [SEQSCH sheet 33]; the flat function
takes the bits as written, which is part of the inference. The PAL's UC
ID and board-configuration inputs are register 2's bits 1:0 and 6:5
[SEQSCH sheet 6], which the 1991 loader writes to each sequencer as its
Nexus port and the configured processors per sequencer; the flat
function is the reading for those values, and the model does not read
register 2 (`design-partitions.md` §6.9). The design
therefore models selection as that flat function, evaluated per section
behind `selected_chip()`, as the 1991 software's per-sequencer chip
offsets need. Modeling the sequencer's side as drawn would put a second
inference, the PAL's equations, in front of the first, and would not
change any value the 1991 software uses (section 15); a finding that
settles the boards' decode changes one function.

The selection decides values the machine can observe in three ways. Each
records the inference of the section's outcome, `chip-select-decode` for
a chip or a board and `chip-select-unmatched` for nothing, and with it
`chip-select-same-word` when the section's chip select was its own
word's load (`design-microword.md` §6.5). Both go through one function,
`array_record_selection(step, kind, same_word, chip)`, the only caller of
`array_record()` for the three inferences, so the outcome and the
same-word reading are recorded together by construction. For a READ
and a status read, the driver's `record_cycle_inferences()` passes the
section's selection, naming the selected chip where the selection names
one, and the `CM2_PROVENANCE_CHIP_SELECT` bit of the section's
provenance, from the queued bundle (sections 5.2, 6.18); for a read of
COND's latch, the driver passes what COND's source field holds, set
from the same bit of the LOADI's section.

- **READ.** In every section the selected chip checks memory, can raise
  an error and drives the bus, and an addressed board drives the bus
  [BETA pp. 8, 21, 29]. The READ records when it executes.
- **LOADI.** COND takes the selection [BETA pp. 6, 8-9]. COND's source
  field marks it as holding a LOADI's selection, with the outcome and
  whether the LOADI's own word loaded the chip select, until a cycle loads
  COND again, and the driver records when a cycle whose actions read COND
  (section 6.4) finds it so (section 6.13). LILS, whose LOADB loads COND
  before its STORE reads it, records nothing.
- **Status reads.** The cs field of a RUG read of register 21 takes the
  pin (section 5.4). The read records when it executes.

The CS latch, which READ, LOADI and every RUG operation load from the
pin, is read by no cycle under the model's reading of the cs field.
BETA calls the latch the chip-select line and names CS as the source of
LOADI's COND [BETA p. 6]; the model takes COND from the selection of the
LOADI's own cycle, which the direct write of the sequence notes needs
[BETA p. 11], whether CS means the pin or a latch loaded in the same
cycle. If the cs field read the latch instead, a status read would show
the selection of the last READ, LOADI or RUG cycle, and
`status-cs-sense` is recorded wherever the two readings differ. Loading
the latch records nothing. The machine creates its array with
`first_chip` 0 (`design-partitions.md` §5.1), so section x of a machine
of S sections and P processors starts at physical chip x·P/(16S), where
the 1991 boot code's guess and cold boot's probe put it
(`design-partitions.md` §6.9); `first_chip` stays a creation parameter
for the test machines of invariant I14.

**READ.** Every chip latches whether it is selected. In each section, the
chip that the section's value selects reads the row in Parity-p's mode,
checks it, and drives the corrected word onto the section's instruction
bus, unpermuted [BETA p. 8], and an addressed board drives the bus with
the register's value (section 7.2). No other chip checks memory or
drives a bus [BETA pp. 21, 29]. A section whose bus nothing drives reads
0xFFFF (inference `undriven-bus-ones`): the 1991 slice-read routines'
comments say that every sequencer but the selected chip's assembles all
ones, which the routines then combine through the shift registers, and
the chip-offset probe above takes a word other than zero to mean that no
chip answered [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-read-write.lisp`; companion §2.11]. BETA's reason for
even parity on the instruction bus, to catch an all-ones word, fits the
same bus [BETA p. 7]. A register read of the I/O system releases its
section's bus in the same way: the I/O board its section's I/O select
names drives it, and where none does the bus reads 0xFFFF under the same
inference, which TMC's framebuffer and CMIOC presence tests and its
gang-wide vertical-sync wait need (decision D33; `design-framebuffer.md`
§6.3).

**LOADI.** Every chip loads A from INSTR, processor p from bit p
(inference `loadi-bit-order`), C from the row, ALU-SUM with 0xF0 so that
the sum passes A, and COND with ones on each section's selected chip and
zeros on every other, from its chip-select pin; every chip latches whether
it is selected [BETA pp. 8-9]. A following STORE thus writes INSTR into
the selected chips, through their flippers, and rewrites C everywhere else
[BETA p. 11]; a following RUG-R-C writes INSTR into every chip
[BETA p. 12]. No source states the bit order; companion §3.11 infers
it. The 1991 routines that select one processor need it: they shift a
one to the processor's position within its chip and pass the result to
a LOADI as data, and the CMIS manual gives their effect, the context
flag of that one processor set and every other cleared, which follows
only under this order, though the manual states no order [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-read-write.lisp`,
processor-to-mask-and-chip, called by CMIS-SELECT-PROCESSOR and
CMIS-SELECT-PROCESSOR-INTERNAL; CMIS p. 20; research survey §30,
findings 1-2]. No file of ARC611's run-time libraries, programs and
microcode directories, or of tape 2's cm-optional tree, names the
routines except where they are defined, so the order rests on TMC's
design and documentation, not on a use seen in normal operation. The
inference is recorded only for a LOADI whose data is neither 0x0000 nor
0xFFFF, the only patterns whose meaning does not depend on the order. An
addressed board takes the LOADI as a register write (section 7.2), while
the chips execute it with no chip selected, as the 1991 cold boot's
bus-parity clear does.

### 6.9 The cube controls, chip side

The chips' cube table decodes CUBE-CNTL into each chip's SENDR and
LATCHR: each of the seven nonzero codes has the group of chips it calls
even, the group it calls odd, or both send, latch or both [companion
§3.11]. The sources name the two groups but not their members.

**The cube groups** (inference `cube-chip-parity`). The group CUBE-CNTL
calls even is the even-parity group, the chips whose physical chip
address has an even number of 1s, and the group it calls odd is the
odd-parity group (section 1.3). The argument is manual §7.1's. BETA's
NEWS cycle pairs sending on the even chips with latching on the odd
ones, and the reverse [BETA p. 24], and the 1991 NEWS microcode sends
from the even group to the odd and then back. It gives each chip its
own NEWS wires, computed from the chip's address along the axis read as
a Gray code: chip k sends on the one wire where the Gray codes of k and
k + 1 differ, and chip k + 1 receives on it [ARC61 tape 2, cm-optional
`paris/hardware/news-scan/f6100/news-uc.lisp`,
`paris/hardware/mechanisms/f6101/vp-mechanism-uc.lisp`; research survey
§30, findings 3-4]. The two codes differ in one bit, so the two phases
deliver every chip's bit to its successor only if neighbours along the
axis lie in different groups; NEWS along every axis of a geometry that
spans the chips then forces the groups to be the address-parity
classes, up to which is called even [research survey §30, finding 5].

Two choices within the inference rest on weaker ground, and the NEWS
code cannot settle either: it always runs both phases, so it is
symmetric in the naming. That the group
called even is the even-parity one, not the odd-parity one, only the
names suggest. The parity is the physical address's, not the
array-relative address's; the two give different groups whenever the
array's first chip has an odd number of 1s, as 32 and 512 do.
Two points favour the physical address: a chip's connection to the even
or the odd signals would be board wiring, fixed by its physical
position, though no drawing shows it; and cold boot gives every
processor an even/odd bit computed as the parity of its chip's physical
number (manual §16.4, step 7), the same notion, though nothing ties that
bit to CUBE-CNTL.

Only the chip side learns a chip's SENDR and LATCHR, and one function,
`cube_group(step, chip)`, gives a chip's group. The chips' drive of the
cube pins and their receive apply the code's entry to a chip; for a code
from 1 to 6, the codes that treat the two groups differently, they take
the chip's group from `cube_group()`, which records nothing: the
decoded cycle decides `cube-chip-parity`, and the driver records it
(see below). The cube-wire part, which
belongs to `design-router.md`, connects and resolves the chips' 12 cube
pins from the drives the sending chips made (section 6.1), and the
latching chips load from the resolved pins under their own LATCHR and
WDR. It reads neither CUBE-CNTL nor a chip's SENDR or LATCHR:
`bundle_fields.c` lists the chips as the field's only reader, so the
part's decode reads it as 0 (section 7.2), and its resolution needs
only the drives, the clocked mask and the partition groups.

Each entry of a code under which chips send declares the chip-side stops
below and the cube pins in `may_drive`. The cube wires resolve only in a
*latching bundle*, one in which some section's code latches. A section's
chips send only when its partition group latches, that is, when the code
of a clocked section of that group latches, which the step driver
derives once per bundle from bundle fields alone (`design-router.md`
§6.1). Then every sending chip of the section drives, so a latch in one
section sees a send in another section of its partition group whose
record differs. The chips of any other section drive nothing and raise
nothing on the pins: no latching chip could read what they would drive,
and a partition group none of whose chips latches behaves as the machine
it would be alone, whatever another partition group latches
(`design-router.md` invariant R6). A code under which some chips latch
is therefore an observable use of the cube-wire part, declares the stop
`cube-wire-conflict` and is not node-local; a code under which chips
only send is an internal use and node-local. This section gives what a
chip does with SENDR and LATCHR [BETA pp. 23-24, Tables 5 and 7]:

| Which-Dims-Send (WDS) with SENDR | The chip drives |
|---|---|
| 0-11 | cube pin n with R of processor cube-select |
| 18 | cube pins 0-11 with R of processors 0-11 |
| 19 | its cube pins with the router's wire output, read through the router's `value` hook [router, observable] |
| 31 | nothing |
| any other | modeled stop `reserved-cube-select` |

| Which-Dims-Receive (WDR) with LATCHR | The chip loads |
|---|---|
| 0-11 | cube-in of processor cube-select from cube pin n |
| 18 | cube-in of processors 0-11 from pins 0-11, and 0 into processors 12-15 |
| 28 | modeled stop `ecc5-latch`: BETA names the source, a latch of check pin 5 kept for Alpha compatibility, but no source read says when that latch loads [BETA p. 24; research survey §19, finding 9] |
| 29 | cube-in of processor cube-select from the I/O latch |
| 30 | cube-in of processor cube-select from the edge latch |
| 31 | nothing |
| any other | modeled stop `reserved-cube-select` |

LATCHR during ROUTE, RUG-NEWS or RUG-CUBE is the modeled stop
`latchr-conflict` [BETA p. 7]: the two RUG operations load cube-in
themselves, and ROUTE reads it [BETA p. 9]. A transfer sees the
values its own cycle loads (inference `cube-transfer-post-load`,
`design-router.md` §6.2): a sending chip drives with the R and
cube-select its cycle loads, and a latching chip loads cube-in from the
cube-select, the I/O latch or the edge latch as its cycle loads them.
LATCHR is unclocked, the latch open while the pin is asserted
[BETA pp. 24-25], and the 1991 NEWS loop's single STORE per processor
loads cube-select and both sends and latches, which delivers every
processor's bit only under this reading [ARC61 tape 2, cm-optional
`paris/hardware/news-scan/f6100/news-uc.lisp`]. The cube wires resolve
after the memory lanes (section 6.1), so a drive can compute the values
its cycle loads from the resolved lanes and the cycle's fields. The
chip records the inference when the latch a transfer uses is among the
items its cycle's entry declares it writes (section 5.2).

While the cube-wire part is unmodeled, the cube table's marks apply the
rule of section 7.2: a code under which some chips latch stops as
`part-unmodeled`, and a code under which chips only send is skipped, as
in a section that does not send: the chips drive no cube pins,
and a reserved WDS raises no stop, since nothing the model keeps reads
what they would send.

**Recording `cube-chip-parity`.** The decoded cycle decides the
inference, not any chip's state, so the driver's
`record_cycle_inferences()` records it once per clocked section, naming
`ARRAY_NO_CHIP` (sections 6.1, 6.18). It records it when the cycle's
sending groups or its latching groups are exactly one of the two, which
holds whenever a code from 1 to 6 drives or latches: codes 2, 3, 5 and
6 always, and the send-only codes 1 and 4 only when their partition
group latches, since the decode clears the sends of a send-only code
that no latch hears. Under codes 0 and 7 every chip acts alike, so a
transfer whose values
depend on a chip's group has its send or its latch under a code from 1
to 6, and the record never misses one. It records more than a result
needed in two cases: a send-only code whose partition group latches but
whose latches read none of its values; and a code under which no
transfer depends on a chip's group, as when every chip's WDS and WDR
are 31. While the part is unmodeled, codes 2, 3, 5 and 6 stop at
decode. A heard send-only code shares its bundle with the latching code
that hears it, which stops at decode, and an unheard one sends nothing,
so no step runs a code from 1 to 6 and nothing records the inference.

### 6.10 Sense outputs and latencies

This section settles design §4.2's two deferred questions: the latency
of each sense output, and the latency of an array-raised error.

For each section s and each bundle k that clocks it, the commit records
bundle k's outputs (section 5.6):

- **Global lines.** For half h of the section, the OR over its chips of
  the chip's global pin. A chip drives its pin only in a STORE, where it
  is asserted when Global-Enable is set and some processor has COND and
  carry both 1, and in a ROUTE, where it carries the router's
  message-present term, the OR of the router's MSG-P latches read
  through the router's `value` hook (inference `router-message-present`,
  `design-router.md` §6.15), gated by Global-Enable the same way
  [BETA pp. 8-9, 16, 29; manual §7.6].
  The condition term follows BETA p. 16 and TMC's 1991 chip test against
  the shorter cycle text of p. 8 (manual §7.6). The chips share the line
  through its pull-up, so the line is an OR (manual §7.6, an inference
  there). In a range whose cycle includes the front-panel lights' action,
  the drive also writes each block's light inputs into the step: each
  chip's term before Global-Enable, and its Global latch and Led-Enable
  bit before the step, which the lights read through
  `array_step_light_inputs()` (`design-panel.md` §6.1); other bundles pay
  nothing for them.
- **Error lines.** For half h, the OR over its chips of the error pin of
  section 6.7, carrying bundle k's errors, and of the part code bundle k
  raised on the half's chips.
- **Late global lines.** For half h, the OR of the late globals that
  part actions of bundle k asserted on the half's chips through
  `array_part_late_global()` (section 6.1): SPRINT's global output in
  SOP and ISOP words (`design-sprint-fpu.md` §6.7).
- **Read data.** Whether bundle k is a bus read, a READ or a register
  read (section 5.6), and the word on the section's instruction bus: the
  selected chip's word, an addressed board's register, the readback
  register of the I/O board the section's I/O select names
  (`design-framebuffer.md` §6.3), or 0xFFFF when nothing drives it
  (section 6.8).

A half is the 8,192 processors whose chip index within the section has
bit 9 clear (half 0) or set (half 1). A section of 8,192 processors or
fewer has only half 0, and no section has more than 16,384 processors
(section 7.1). The division is the inference `section-halves`: each
sequencer has two global lines and two CM error lines [SEQSCH sheets 5,
38, 40-41], which manual §8.5 calls upper and lower; the sequencer delays
chip-select bit 9 into its read-data and quarter PALs [SEQSCH sheet 34],
which suggests that bit divides a section in two; and nothing read says
how the lines divide it.

In the table and the recording rules below, bundle M − j of section s
is the j-th last bundle that clocked s before cycle M; in a machine of
one section, and in a gang whose sections are always clocked together,
that is bundle M − j itself (`design-partitions.md` §6.11). A microword
executing in cycle M samples:

| Output | Value sampled in cycle M | Latency | Evidence |
|---|---|---|---|
| global lines | the global lines of bundle M−2, ORed with the late global lines of bundle M−3 | 2; 3 for the late lines | the 1991 microcode issues SAVE-GLOBAL in the second word after the STORE or ROUTE that drives the line, and gives the word between the long cycle code GLOBAL-TICK, which, acting one cycle late, lengthens the cycle in which SAVE-GLOBAL executes [ARC61 tape 2, cm-optional `paris/hardware/common/f6101/execute-nano-instr.lisp`, `imps/f6102/mi-control.lisp`; companion §3.8; manual §7.6]; the late lines' latency is inference `sprint-outputs` (`design-sprint-fpu.md` §6.7) |
| read data | the word of the latest bus read issued at or before M−2; 0 before any | 2 | inference `read-data-timing` (below) |
| error lines | the lines of bundle M−3 | 3 | inference `error-sense-path` (below) |

**The global path, end to end.** SAVE-GLOBAL latches the bit the Nexus
returns, which the Nexus forms from the global outputs of the gang's
sequencers, each of which may send its array's global (companion §2.11;
manual §7.6). The latency of 2 covers that whole path: the value
`cm2_array_sample()` returns in cycle M is the value the sequencer sends
toward the Nexus in cycle M, and the latch takes the Nexus's result in the
same cycle. `design-sequencer.md` and `design-partitions.md` add no cycle
for the round trip; how a sequencer combines its two lines is
`design-sequencer.md`'s (§6.10, manual §22, question 9), and the Nexus's OR
over a gang is `design-partitions.md`'s (§6.6).

**Read data.** The latency is the inference `read-data-timing`. The 1991
routines that read a 32-bit slice take RDATA at two distances
(companion §2.11; research survey §19, finding 12):
CMIS-READ-PROC-INTERNAL two words after each of its two READs, and
CMIS-READ-CHIP-SLICE and the read macroinstruction routines three words
after; the chip-offset probe of section 6.8 also samples three words
after its READ. Comments of May 1991 in the macroinstruction routines say
the data is latched on the third cycle after the read, and EXECUTE-READ
repeats its READ of the same chip as a "required nop". The model's
reading, under which a READ's word reaches RDATA two cycles after the
READ and stays until the next READ's word replaces it, is the only one
found under which both patterns get the words they expect. A latency of
3 with RDATA reloaded from the bus every cycle fits the comments and the
second pattern, and explains the repeated READ, which a register that
kept its word would not need; but it gives CMIS-READ-PROC-INTERNAL
whatever the bus carried in a cycle that was not one of its READs, which
no chip drove. Cycle length does not reconcile the patterns either. READ
words are 14 ticks long in both, and the words between a READ and its
sample add up to 4 ticks in the two-word pattern, against 8 in the
three-word pattern, or 18 where its second READ lies between (host
measurements §3): the two-word pattern samples sooner in ticks as well as
in cycles. The sources leave two ways for both patterns to be right,
hardware that changed between board revisions and a May 1991 change made
for the CM-200, whose sequencer the same routines serve; the companion
also notes that the comment fits a two-cycle latency if it counts the
READ's own cycle (companion §2.11). The design takes the latency of 2
with RDATA held, the only reading under which every 1991 slice read gets
its words, labelled and recorded at every sample whose value depends on
it (below); the CMIS and Paris slice-read routines, run on the sequencer
model, pin the choice. The latency of 3 with RDATA reloaded every cycle
is section 15's alternative. A register read's word follows the same
rule: the CMIOC microcode takes RDATA two words after its READ-REG, and
the framebuffer routines two words after their second READ-REG
(`design-framebuffer.md` §5.8, `io-register-bus`).

**Errors.** The latency of 3 is the inference `error-sense-path`. The chip
records an error in the cycle after it and drives its pin then [BETA
pp. 21, 29], the array executes bundle k in cycle k+1 (companion §2.5),
and the sequencer latches the CM error inputs once more before its trap
and status logic [SEQSCH sheet 34]. BETA's pin table instead describes
the error pin as reporting an error during the current cycle [BETA p. 28].

**The halt sample** is not a line of the board. It is what a section holds
pending when its sequencer stops running: bit h is set when any of the
section's last three bundles asserted CM ERR of half h, the lines its
sequencer's error latch takes in the section's next three clocked cycles.
The sequencer's stop transition takes it whenever a core stops running,
and for each core a restore leaves not running (`design-sequencer.md`
§5.9, §6.5, §6.14); a microword never takes it. It is read from
`recent[]`, as the error lines are.

**Samples that rest on an inference.** A sample whose value the latencies
decide whichever way the inference falls records nothing.
`cm2_array_sample()` records, judging each bundle by the sampled
section's cycle (`global_cycle` and `read` of section 5.6):

- `global-line-timing`, when bundle M−2 is neither a STORE nor a ROUTE
  (the model's line is then released and reads 0), when bundle M−1 is
  one (the model shows its line only from cycle M+1), or when bundle M−3
  is one that asserted a line (the model shows no residue of it; the
  router microcode's change log records that the pull-up needed two extra
  words to raise the line after a STORE, manual §7.6);
- `sprint-outputs`, when bundle M−3's late global lines are nonzero, so
  that the sampled value depends on the late lines' latency
  (`design-sprint-fpu.md` §6.7);
- `read-data-timing`, for every read-data sample except one where bundle
  M−3 is a bus read and bundle M−2 is not: in exactly those samples a
  latency of 3 with RDATA reloaded every cycle gives the same word;
- `undriven-bus-ones`, for a read-data sample whose word comes from a
  READ or a register read during which nothing drove the section's bus;
- `error-sense-path`, when any of bundles M−3, M−2 and M−1 asserted an
  error line, so that the sampled value depends on the latency;
- `halted-section-unclocked`, for a halt sample whose value is nonzero:
  a section clocked while its sequencer runs no slot would latch those
  lines during the halt, and one that is not keeps them pending until
  the sequencer runs again (`design-partitions.md` §6.2).

The read macroinstruction routines therefore record nothing, and
CMIS-READ-PROC-INTERNAL records `read-data-timing`. Each latency is at
least 2, so the sequencer may issue the sampling word's own bundle and the
bundle before it without waiting, and design §3's rule that no value
crosses components within a cycle holds with margin.

Samples are taken through `cm2_array_sample()` (section 7.1); inspection
through `cm2_array_read()` records nothing. With bundles up to M−1
executed, `recent[]` holds the section's bundles M−3 to M−1 and `rdata` the
word of the latest bus read before M−3, so every sample is computed from
the pipeline without looking further back.

### 6.11 The reference engine

The reference engine is the definition. It keeps each latch, flag and
per-chip register of a chip as a 16-bit value, bit p for processor p,
and memory as the two flat arrays of section 5.5. Each opcode is one
function that loops over the chip's 16 processors and transcribes its
row of section 6.3, citing it. The engine computes every chip's next
state into a separate copy and commits after the checks, so it never
depends on evaluation order; it computes G(D) on every write and every
read, and it reads and stores state only through the checked accessors
of section 6.4, which also mark the elements each step loads. It runs
single-threaded and has no fast paths. On the scratch model
of section 12.2 such a loop costs about 1 ns per processor and bundle,
which is enough for differential testing up to 8,192 processors.

### 6.12 The packed engine

The packed engine holds the planes of section 5.3 as rows of 64-bit
words, processor p at bit p, and per-chip registers as arrays indexed by
chip, a chip's 16-bit value in its own lane of the same words: chip
4w + k in bits 16k to 16k + 15 of word w, beside its processors, so a
register combines with a plane word by word. Each opcode is one *step
function* over a range of 1,024-processor
blocks: it reads the state before the cycle, computes each word's next
state, writes it to a destination, and raises, records and reports
through the step's functions (section 6.1). A cycle runs on one of two
paths, which differ only in the range, the destination and what a raise
does:

- **Serial path.** Every cycle that may stop or is not node-local, and
  every cycle section 6.13 does not admit, runs single-threaded over all
  blocks. The step functions write next state into scratch planes and
  registers, a raise records the stop, and the scratch is committed only
  after `resolve()` and every receive are done. The serial path also
  commits host pages (section 5.5) and runs parts that act across chips.
- **Parallel path.** A cycle that section 6.13 admits runs the same step
  functions over each shard's blocks, a section at a time, writing next
  state in place once every part's receive of the range has run
  (invariant I2), and its outputs into the shard's per-bundle slots. A
  raise or a failed check sets the shard's fail bit, and a set bit fails
  the array with `CM2_ERR_INTERNAL` after the barrier, since an admitted
  cycle declares no stop (section 6.1; invariant I13).

The common step functions on a word w are short. LOADA:
`a[w] = c[w] = row[w]; f[w] = flag[flagr][w]`. LOADB:
`b[w] = r[w] = row[w]; cond[w] = flag[condf][w] ^ inv_mask`. STORE: the
sum and carry by the seven selects of design §5.4, the sum through the
flipper (section 6.5), `out = (cond & flipped) | (~cond & c)`, the flag
update of section 6.4 through the masked store, and the global term
`cond & carry` folded per chip, all in one pass over the words that
computes the carry once (section 6.18). A row whose deviation unit is
uncommitted is read without any check (section 6.6); otherwise the step
function walks the row's deviation bytes and runs the chip check of
section 6.6 for each nonzero one.

**Bundles the chips take alone.** The one-pass step computes the
chips' drives, the resolution of the buses and the chips' receive in
one pass, and calls the other owners' receives as the step bus by bus
does. It calls no other hook of theirs, so it may take only a bundle in
which the step bus by bus would call none. Besides receives, value
hooks and commits, the step bus by bus calls another owner's hook in
three places, each behind one predicate (section 6.1):

- a part's rows hook, in a section whose cycle's `node_rows_parts` is
  not zero (`call_part_rows()`);
- a part's drive hook, and the part's slot in the bus's resolution, for
  a bus the part declares in the section (`declares_bus()`, which
  `call_part_drives()` and `check_drivers()` call);
- the cube-wire part's resolve hook, in a bundle that latches
  (`bundle->latching`, which `resolve_cube()` tests).

The admission negates the first two predicates. The third it does not
negate: in a bundle that latches the one pass runs the cube pins' drive
and resolution itself, through the function the step bus by bus runs
them with (*Bundles that latch*, below). It adds three conditions of
the chips' pass, which computes the chips' drives of the memory lanes,
the instruction bus and the global lines, the buses it folds, from the
chips' state and the stored row:

- the pass calls no value hook while it drives, so no action of the
  chips declares both a folded bus, in `drives` or `may_drive`, and a
  part's values, in `value_parts`;
- the chips' declarations close the lane rule, so each lane carries the
  chips' drive where they drive it and the stored bit elsewhere;
- the pass computes the lanes inside the chips' work, after the cube
  pins and the parts' receives, and never resolves them for a part or a
  cube send. A part may therefore read the lanes, by the lane
  accessors' own gate, `array_part_reads_lanes()` (section 5.2), and a
  chip's cube send may read them (`array_cube_send_reads_lanes()`,
  *Bundles that latch*, below), only in a bundle in which no clocked
  section drives or writes a memory lane. There every lane carries the
  stored word, and the step driver resolves the lanes before the cube
  pins and the receives, without the chips, through the function the
  step bus by bus resolves them with (*Lanes that carry the stored
  word*, below).

The admission of a section is two predicates in `array.c`, directly
after `step_bus_by_bus()`, whose static predicates they call:
`step_calls_part_hook()` is the first two of the step's predicates and
`chips_pass_computes()` the first two conditions of the chips' pass.
Decode calls their conjunction, `array_chips_alone()`, through
`array_impl.h`. It adds the bundle's facts: whether the cube bus runs,
and the third condition, which `array_parts_read_lanes()` and
`array_lanes_undriven()` beside them and `array_cube_send_reads_lanes()`
in `cube_chip.c` give.

The chips' declarations are read by one function in `decode.c`,
`array_chips_declared()`, which gives the union of the buses the chips'
actions declare, in `drives` or `may_drive`, and whether one of those
actions both declares a folded bus, any bus but the cube pins, and
reads a part's values (`folded_drive_reads_values`). One predicate,
`array_chips_declare_bus()`, tests that union for a bus; `declares_bus()`
asks it for the chips, and so does the decode's cube-bus fact, so the
fact and the step's drive calls read the chips' declarations through
one definition.

```c
/*
 * Whether the step bus by bus calls a part's rows or drive hook in
 * section s. Only the parts whose hooks the step calls in s
 * (selection.hook_parts) are asked; see below why that leaves none out.
 */
static bool
step_calls_part_hook(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	if (cycle->node_rows_parts != 0)
		return (true);
	ARRAY_FOREACH_PART(p, cycle->selection[s].hook_parts) {
		if (declares_bus(params, cycle, s, ARRAY_DRIVER_OF_PART(p),
		    ARRAY_BUS_ALL))
			return (true);
	}
	return (false);
}

/*
 * Whether the chips' pass computes section s's step, as far as the
 * section decides it: the chips declare no drive of a bus the pass
 * folds that reads a part's values, and the lane rule is closed. The
 * cube pins are not the pass's; the one pass runs them through
 * step_bus().
 */
static bool
chips_pass_computes(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	array_chips_declared_t chips = array_chips_declared(cycle, s);

	if (chips.folded_drive_reads_values)
		return (false);
	return (array_lane_rules_open(params, cycle, s) == 0);
}

/*
 * Whether the chips take section s's step alone, as far as the section
 * decides it. Whether the cube bus runs, and whether a part or a cube
 * send that reads the lanes finds them carrying the stored word, are the
 * bundle's facts, not the section's, so the caller adds them. The
 * result depends only on the decoded cycle, the select entry and the
 * parameters.
 */
bool
array_chips_alone(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	return (!step_calls_part_hook(params, cycle, s) &&
	    chips_pass_computes(params, cycle, s));
}

/*
 * Whether some part whose hooks the step calls in section s may read the
 * resolved lanes there, by the lanes' own gate.
 */
bool
array_parts_read_lanes(const array_cycle_t *cycle, uint32_t s)
{
	ARRAY_FOREACH_PART(p, cycle->selection[s].hook_parts) {
		if (array_part_reads_lanes(cycle, p))
			return (true);
	}
	return (false);
}

/*
 * Whether section s leaves every memory lane carrying the stored word on
 * the step bus by bus. No write enable is set, so resolve_memory() raises
 * no floating-write stop; no driver declares a memory lane, so
 * check_drivers() names none and resolve_memory() overlays nothing on
 * the words fill_stored_lanes() gave. Both are the tests those functions
 * make.
 */
bool
array_lanes_undriven(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	if (cycle->write.lo || cycle->write.hi)
		return (false);
	for (int driver = 0; driver < ARRAY_DRIVER_COUNT; driver++) {
		if (declares_bus(params, cycle, s, driver, ARRAY_BUS_MEMORY))
			return (false);
	}
	return (true);
}
```

`step_calls_part_hook()` and `array_parts_read_lanes()` ask only the
parts in the section's `hook_parts`, the modeled parts whose slot acts
in the cycle or which one of the section's actions names (section 6.1),
and that leaves none out:

- `declares_bus()` counts a part only when it is modeled, and then only
  through its acting slot or through the select entry naming it, each
  of which puts the part in `hook_parts`;
- `array_part_reads_lanes()` holds only for an acting slot. A modeled
  part's acting slot puts it in `hook_parts`; an unmodeled part's slot
  acts only with its stand-in declaration, which stops at decode and
  reads nothing; an absent part's slot never acts.

So a section of the chips alone asks no part, and the result is the
one a loop over every driver and every part would give.
`array_lanes_undriven()` asks every driver, as `check_drivers()` does.

The resolve hook's condition is the bundle's. `array_decode_bundle()`
computes the latching groups from the records first, into a local.
Once every clocked section has its selection, its helper
`admit_one_pass()` ANDs `array_chips_alone()` for each clocked section
until one refuses the bundle and gathers the cube bus's facts in the
same loop (*Bundles that latch*, below); only then does the decode
store `bundle->latching` from the local. It never reads `bundle->latching` while it decodes, since a
reused bundle still holds its previous record's value there. Latching
refuses nothing: the one pass runs the cube bus of a bundle that
latches.

The lane condition is the bundle's too. In the one pass two things read
the lanes before the chips' pass computes them: the parts' receives,
through the lanes' gate, and the chips' cube sends, in a section whose
send loads R. The same loop ORs both predicates,
`array_parts_read_lanes()` and `array_cube_send_reads_lanes()`, over
the clocked sections into a local `reads`. Only when `reads` holds and
every section has admitted the bundle does the decode ask
`array_lanes_undriven()` of each clocked section, so a bundle in which
nothing reads the lanes early pays nothing for the test. It clears
`bundle->chips_alone` when a section refuses, and stores
`bundle->lanes_read` from `reads`:

```text
decode_bundle(b):                       # the admission's part
    alone = true; cube = (latching != 0); reads = false
    for each clocked section s, with cycle c and class k:
        f = facts(c, k)                 # once per pair (6.18)
        alone &= f.chips_alone
        cube |= f.cube_pins             # the chips declare the cube pins
        reads |= f.parts_read_lanes or f.send_reads_lanes
    if alone and reads:                 # only where the lanes are read
        for each clocked section s, with cycle c:
            alone &= array_lanes_undriven(params, c, s)
    b.chips_alone = alone
    b.cube_bus = cube
    b.lanes_read = reads
    b.latching = (latching != 0)
```

The two readers are all there are. Before its chips' pass the one pass
runs only the fill, which reads memory, the cube bus, whose resolve
hook reads only the drive slots, the groups and the far-chip table, and
the parts' receives. A reader either predicate misses fails the array
at its first lane read, since the lanes are not marked resolved
(invariant I20).

`lanes_read` sits in `array_bundle_t` beside `chips_alone` and
`latching`, and like them is written by every decode of the bundle, so
a reused queue entry keeps no stale value. Only the one pass reads it,
so where `chips_alone` ends clear its value matters to nothing, and a
decode that stops walking the sections once one refuses the bundle may
leave it partial:

```c
	/*
	 * The one-pass step may take the bundle: in every clocked section
	 * the step bus by bus would call no part's rows or drive hook and
	 * the chips' pass computes what the chips do (array_chips_alone()),
	 * and if a part or a cube send may read the lanes, no clocked
	 * section drives or writes one (array_lanes_undriven()).
	 */
	bool		chips_alone;
	/*
	 * Some clocked section's part may read the lanes
	 * (array_parts_read_lanes()), or its chips' cube send may
	 * (array_cube_send_reads_lanes()). With chips_alone set, the one
	 * pass fills every clocked section's lanes before the cube pins and
	 * the first receive (fill_stored_lanes()).
	 */
	bool		lanes_read;
```

The condition is taken over the whole bundle, not section by section,
because a part's reach can cross sections: a part whose action reaches
any clocked chip could read the lanes of a section in which no part of
its own reads them. Requiring every clocked section's lanes to carry
the stored word lets the one pass resolve them all before any receive,
as the step bus by bus does, so no reach rule enters the argument; a
cube send reads only its own chip's lanes, which the same fill covers.
Issue evaluates `parts_read_lanes`, `send_reads_lanes` and `cube_pins`
with the other class facts, once per pair of decoded cycle and select
class, and decode evaluates `array_lanes_undriven()` per clocked
section only in a bundle whose `lanes_read` is set (section 6.18).

`ARRAY_BUS_ALL` is `(1U << ARRAY_BUS_COUNT) - 1`, every bus bit, and
`declares_bus()` takes the parameters in place of the array. The test
names no owner, part or action, so a part or a driver added to their
enumerations is judged by the declarations `declares_bus()` already
reads. A CUBE-CNTL code's entry is the chips' action, whatever part its
`use` names. A sending code is the chips' drive of the cube pins. A
latching code, CUBE-CNTL 7 among them though no chip sends under it,
makes the bundle latch, so the cube-wire part resolves the pins. Either
makes the one pass run the cube bus.

The value condition reads the `drives`, `may_drive` and `value_parts`
of the chips' actions, the ones `array_chips_action()` gives, through
`array_chips_declared()`. Over decode's tables it refuses ROUTE's
opcode entries, whose drives read the router: the output half, the
check lanes, computed from the data lanes as they resolve
(`array_step_data_lanes()`), and the message-present term on the
global pins, whose drive records `router-message-present`. A CUBE-CNTL
entry that sends declares the cube pins and the router's values, which
a chip under WDS 19 drives; it declares no folded bus, so the
condition passes it, and its drive runs in the cube bus on both steps.

It admits a LOADA with BSEL, a read of flag 6 and the RUG reads of
router registers and of cube-out: entries that drive nothing declare
those values, and a RUG read's memory drive, which its opcode entry
declares, carries the other latch. The condition rests on each entry
declaring the values its own work reads, the rule the derived
`part-unmodeled` stops already rest on (`array_action_stops()`).
Without it, only the router's declaration of a memory read would keep a
ROUTE off the one pass.

In an admitted bundle the lane rule lets a write enable select only
lanes the chips drive, and no part drives a section's instruction bus
or global lines. The packed engine then takes each section's step in
one pass: its loads read the stored row, its write takes the words it
drives, and no drive slot of a folded bus is filled or resolved chip by
chip. The driver settles
the section's instruction bus and global lines from what the chips
drove, through the functions that settle them from the slots on the
step bus by bus. The one pass fills the memory lanes only in a bundle
whose parts or cube sends may read them, as the next paragraphs give.

**Lanes that carry the stored word.** SPRINT moves data from memory
into its transposers, bypass, status transposer and condition register
by memory-bus writes: an SOP whose MB transfer latches the lanes, an
MB write of the sink, and a SPRINT-RUG write with MB-ENABLE
(`design-sprint-fpu.md` §§6.3, 6.4). Each declares a memory read, so
its part reads the lanes, and SPRINT's receive takes each node's word
and each chip's syndrome through `array_step_node_words()`. The 6.1.04
image issues 9,746 SOP words beside CM opcode 0, a NOP, whose
instruction bits carry SPRINT's controls, and its macros also put an
SOP beside a LOADA, a LOADB or a STORE (research survey §19, finding
2). In recorded sessions the bundles that SPRINT's lane reads alone
keep off the one pass are mostly NOPs (host measurements §27): no chip
drives a lane, the cycle writes nothing, and the memory drives every
lane with the stored word at the cycle's row. Those bundles take 19.5%
of the slow path's host time over ten recorded sessions at 8,192
processors, 69.2% of session D's whole replay and 56.4% of F's (same
section). A send of R loaded in the same cycle, as in the llsr's LOADB
under a sending code, reads the lanes too: each sending chip drives R as
its cycle loads it (*Bundles that latch*, below).

Both steps take the lanes' stored words from one driver function,
`fill_stored_lanes()`. For every chip of a range inside one clocked
section it writes the stored word at the row the chip's node reaches
into `step->data` and `step->check`, through one engine call,
`stored_words()`. The two steps use it as follows:

- The step bus by bus calls it for every clocked section after the
  rows hooks and before any bus resolves. `resolve_memory()` then
  overlays on the filled words, lane group by lane group, the levels of
  the drivers `check_drivers()` names, and raises the conflicts and
  floating writes.
- The one pass calls it for every clocked section before the cube
  pins and the first receive, in a bundle whose `lanes_read` is set,
  and marks the memory lanes resolved.

In such a bundle the lanes the one pass serves are the ones the step
bus by bus resolves, for four reasons:

1. Both steps fill the same chips at the same rows. The admission keeps
   per-node rows off the one pass, so every chip's row is its cycle's,
   and neither step changes memory before the commit.
2. `array_lanes_undriven()` holds in every clocked section. No driver
   declares a memory lane there, so `check_drivers()` names none and
   `resolve_memory()` overlays nothing and raises no conflict. No write
   enable is set, so it raises no floating-write stop either.
3. Only `fill_stored_lanes()` and `resolve_memory()` write `step->data`
   and `step->check`, and the one pass calls only the first. Nothing
   therefore writes them between the fill and the last receive.
4. The parts read the lanes through the accessors they use on the step
   bus by bus, behind the same gate, and a cube send through
   `array_step_lanes()` on both steps.

`stored_words()` is the engine's one operation for the stored words of
the lanes:

```c
	/*
	 * The stored word of each chip first to end - 1, at the row its node
	 * reaches in cycle (array_cycle_memory_row()): data[chip] its 16
	 * data bits, check[chip] its 6 check bits, ECC_CHECK_MASK applied.
	 * first <= end <= the machine's chips, as array_range_chips() gives
	 * them; data and check have an entry for every chip of the machine,
	 * and no other entry is written. Raises, records and changes
	 * nothing.
	 */
	void		(*stored_words)(const void *engine,
			    const array_step_t *step,
			    const array_cycle_t *cycle, uint32_t first,
			    uint32_t end, uint16_t *data, uint8_t *check);
```

The bounds are chips, not blocks. A range counts whole 1,024-processor
blocks of 64 chips, and a machine of 32 or 96 processors has 2 or 6
chips, part of one block; `step->data` and `step->check` hold one entry
per chip of the machine. The fill takes `first` and `end` from
`array_range_chips()`, which clamps the range to the machine's chips,
as `resolve_memory()` and `check_drivers()` do. Each engine refuses
`first > end` or `end` beyond its chips with `cm2_fatal()`, since only
a fault of the driver can pass them.

In the packed engine the operation and the engine's per-chip
`packed_stored_word()` call one inline function, `row_stored_word()`,
on a view of the row: the data words `packed_row()` gives and the
deviations `packed_row_deviation()` gives, none where the row's
deviation unit is uncommitted or its may-deviate bit is clear. The
chip's data bits are its 16 bits of the row, and its check bits are
Δ XOR E(D), masked. The operation looks the view up again only when a
chip's row differs from the previous chip's, so a section without
per-node rows looks it up once:

```c
/* A row as the stored-word reads see it. */
typedef struct packed_row_view {
	uint32_t	 row;
	const uint64_t	*data;		/* packed_row() */
	const uint8_t	*deviation;	/* packed_row_deviation(); NULL: 0 */
} packed_row_view_t;

static inline void
row_stored_word(const packed_engine_t *engine,
    const packed_row_view_t *view, uint32_t chip, uint16_t *data,
    uint8_t *check)
{
	*data = chip_value(view->data, chip);
	*check = (uint8_t)(((view->deviation != NULL ?
	    view->deviation[chip] : 0) ^ packed_ecc(engine, *data)) &
	    ECC_CHECK_MASK);
}
```

The reference engine's operation calls `ref_stored_word()` for each
chip, which XORs the raw check bits it stores with E(0) and masks the
result with `ECC_CHECK_MASK`, as the packed engine's function does.
Neither engine's table keeps a per-chip stored-word operation:
`resolve_memory()` reads the fill, and each engine keeps its per-chip
function for its own receive, read and restore.

For example, a chip whose word at the row is 73 (0x0049), written in
parity mode, holds K = 0x09 and Δ = 0x31 (section 6.6's worked
example). `row_stored_word()` gives the check bits 0x31 XOR E(73) =
0x31 XOR 0x38 = 0x09, the stored K. Beside a NOP no driver overlays
them, and SPRINT's syndrome is 0x09 XOR E(73) = 0x31 on both steps,
the column of data bit 0, which its load check corrects.

```c
/*
 * Write the stored word of every chip of range, which lies inside the
 * clocked section s, at the row its node reaches, into step->data and
 * step->check: the lanes as the memory drives them. resolve_memory()
 * overlays the drivers on them; where none drives, they are the
 * resolved lanes. The chips are array_range_chips()'s, so a machine
 * with a partial block writes no entry past its last chip.
 */
static void
fill_stored_lanes(cm2_array_t *array, array_step_t *step, uint32_t s,
    array_range_t range)
{
	uint32_t first, end;

	array_range_chips(array, range, &first, &end);
	array->engine_ops->stored_words(array->engine, step,
	    array_bundle_cycle(step->bundle, s), first, end, step->data,
	    step->check);
}

/*
 * The memory lanes of one group, chip by chip, over the stored words
 * the fill wrote: a lane with two or more drivers is bus-conflict; a
 * lane a write enable selects that nothing drives is floating-write;
 * a driven lane takes its driver's level, and an undriven one keeps the
 * stored bit. Only the drivers declared[s] names are read:
 * check_drivers() has failed the step if any other drove a line.
 */
static void
resolve_memory(cm2_array_t *array, array_step_t *step, array_bus_t bus,
    const uint8_t declared[CM2_ARRAY_MAX_SECTIONS])
{
	uint16_t pins = bus_pins(bus);

	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(step->bundle,
		    s);
		uint8_t drivers = declared[s];
		bool written = bus == ARRAY_BUS_LO ? cycle->write.lo :
		    bus == ARRAY_BUS_HI ? cycle->write.hi :
		    cycle->write.lo || cycle->write.hi;
		uint32_t first, end;

		/* With no driver and no write every lane keeps its fill. */
		if (drivers == 0 && !written)
			continue;
		step->section = s;
		step->cycle = cycle;
		array_range_chips(array, array_section_range(array, s),
		    &first, &end);
		for (uint32_t chip = first; chip < end; chip++) {
			uint16_t driven = 0, levels = 0;

			for (int d = 0; d < ARRAY_DRIVER_COUNT; d++) {
				uint16_t mine;

				if ((drivers >> d & 1) == 0)
					continue;
				mine = step->slots[d].driven[chip] & pins;
				if ((driven & mine) != 0)
					raise_lane_stop(step,
					    ARRAY_STOP_BUS_CONFLICT, chip, bus);
				driven |= mine;
				levels |= step->slots[d].value[chip] & mine;
			}
			if (written && driven != pins)
				raise_lane_stop(step, ARRAY_STOP_FLOATING_WRITE,
				    chip, bus);
			if (bus == ARRAY_BUS_CHECK)
				step->check[chip] = (uint8_t)(
				    (step->check[chip] & ~driven) | levels);
			else
				step->data[chip] = (uint16_t)(
				    (step->data[chip] & ~driven) | levels);
		}
	}
}
```

The early `continue` only saves time: with no driver the overlay
changes no bit, and without a write no stop can arise. The fill reads
the row of every clocked chip, also of a chip whose lanes are all
driven, whose stored word the overlay then replaces whole. Those rows
are the ones the cycle names, which decode and the rows hooks keep
within the memory and the commit writes; reading one changes nothing.
On the step bus by bus one engine call per section takes the place of
up to three per chip, one per lane group; section 12.1 prices both
steps.

The rule admits, from the declarations alone, SPRINT's memory-bus
writes beside a NOP, a LOADA, a LOADB, a RUG write, RUG-NEWS,
RUG-CUBE, a READ of a chip and a LOADI, whose chips drive no memory
lane and write none. Beside a STORE or a RUG read the chips drive the
lanes, and in an ISOP SPRINT gives per-node rows, so those keep the
step bus by bus, and so do SPRINT's stores, its MB reads and
SPRINT-RUG reads with MB-ENABLE, whose drive hook the one pass does not
call. Taking them would mean resolving a part's drive or the chips'
drive before the parts' receives, which section 15 weighs and rejects.
What the rule saves is section 12.1's.

In such a bundle the one-pass step calls every hook of another owner
that the step bus by bus calls, in the same order within each section,
and folds only the chips' drives and the resolution of the folded buses
into the chips' pass:

```text
step_chips_alone(b):                            # every clocked section
                                                # is taken alone
    clear the light inputs of every range whose cycle includes the
        lights' action                          # before either step
    if b.lanes_read:                            # no clocked section
        for each clocked section s:             # drives or writes a lane
            fill_stored_lanes(b, s, range of s) # before the cube pins and
                                                # any receive
        mark the memory lanes resolved
    if b.cube_bus:
        step_bus(CUBE)                          # the chips' cube drive and
                                                # the cube-wire resolution,
                                                # as on the step bus by bus
    for each range r inside one clocked section s, with its cycle c:
        each part p acting in c or c.selection[s]:
            p.receive(step, r)                  # before the chips, as on
                                                # the step bus by bus
        chips.pass(step, r)                     # drives, lanes and the
                                                # chips' receive in one
                                                # pass, the latch from
                                                # the resolved pins
                                                # among it; fills the
                                                # light inputs (6.18)
        settle s's instruction bus and global lines from the chips' drive
    mark the instruction bus and the global lines resolved
    for each range r inside one clocked section whose cycle includes
            the lights' action:
        lights.receive(step, r)                 # as on the step bus by bus
    stop, discard or commit as section 6.1 does
```

The fill raises, records and fails nothing, so the hook-observation
test's expectation at the first receive holds. The chips' pass reads
the stored row itself and never `step->data` or `step->check`, and an
admitted bundle whose `lanes_read` is set writes no lane, so the
commit is the same with or without the fill.

*Why the two steps agree* (invariant I20). The admission negates the
conditions under which the step bus by bus calls a rows or drive hook,
so in an admitted bundle neither step calls one, and both run the cube
bus through `step_bus()` before any receive (*Bundles that latch*,
below). What remains are the receives, the value hooks and the commit,
which both steps call through the same functions. A receive reads three
things (section 6.1):

- The state before the step. Both steps keep it until the commit, since
  the serial path writes the chips' next state into scratch.
- The cycle, the selection and the step's facts (the bundle's cycle,
  the section's clock, the router-pending field). These are the
  bundle's on both steps.
- Resolved buses. While a part receives in the one pass, the only buses
  resolved are the cube pins, which serve the chips alone, and the
  memory lanes, only in a bundle whose `lanes_read` is set. Every
  accessor that serves a bus refuses one that has not resolved. A part
  reads the lanes only through the gate, which every lane accessor
  applies. Where the gate passes a part in an admitted bundle,
  `lanes_read` is set, and both steps put the same words on the lanes
  before the part receives (*Lanes that carry the stored word*, above).
  Where the gate refuses a part, its lane read fails on both steps,
  with the same failure text when it is the step's only failure. No
  accessor serves a part the instruction bus or the global lines
  (section 7.2).

Raises, errors and records go through the functions of section 6.1,
whose results depend on no order. What a receive can read of them is a
matter of order, though: a part reads the error codes raised so far on
the chips it may act on, its section's or, node-local, its range's,
through `array_step_error_codes()`. Those codes are the same at each
receive on both steps, for three reasons:

- in an admitted bundle the drive and resolve phase of the step bus by
  bus raises and records nothing outside the cube bus, and both steps
  run the cube bus before any receive, so each receive sees what the
  cube bus raised on both steps. Outside the cube bus, the chips'
  drives that raise or record are a ROUTE's global drive, which records
  `router-message-present` and calls the router's value hook, and the
  admission refuses it. A cube send raises its WDS stops and records
  the post-load and the router's readings, inside the cube bus. A
  READ's instruction-bus drive computes only the corrected word; its
  word check raises in the chips' receive (`check_chip_load()` in the
  packed engine, `chip_memory_load()` in the reference engine). Lane
  stops arise only where the lane rule is open, no part's drive hook
  runs, and the cube-wire resolve hook runs inside the cube bus.
  The one pass's fill of stored lanes raises nothing either: it reads
  memory and calls no hook;
- a hook raises only on chips of its own section, and a node-local
  part's only in its range, so no other range's work reaches the codes
  a receive reads;
- both steps run a range's parts' receives in the same order before
  the chips' work on that range: their receive on the step bus by bus,
  their pass on the one pass.

The parts receive before the chips on both steps, so the chips'
settling of the step's errors (section 6.7) also sees every part code.

A part writes two of the step's outputs: the part code on a half's
error line, and its late global lines. Settling the instruction bus and
the global lines writes two others: the read word and the global lines.
No output is written by both. The step bus by bus settles before the
parts receive and the one pass settles after, and the outputs are the
same.

Everything a bundle leaves outside the state comes from code both steps
share:

- the commit gives the sense pipelines' entries, the inference record,
  the trace records, the audit's comparisons and the written bits;
- issue gives the marks, which run-ahead and the parallel path read;
- the cost model gives modeled time, from the bundles alone
  (design §11.3).

Only the `chips-alone-bundles` counter depends on which step ran, and
no step caller can read it (section 7.2).

The lights' receive reads only the light inputs, its own state and the
bundle's cycle, and it raises and records nothing (`design-panel.md`
§6.1, P1). The driver clears the inputs of every strobing range before
either step. Only a STORE or a ROUTE drives the global pins, and a
ROUTE never takes the one pass, because its opcode entry drives buses
and reads the router's values. In a strobing STORE the chips' pass
fills the inputs from
the words the chips' global drive takes them from on the step bus by
bus. It masks them to the machine's chips with `array_block_chip_mask()`
and writes them per block through `array_step_chips_light_inputs()`, as
`pass_light_inputs()` does (section 6.18). In every other strobing
cycle the inputs stay zero on both steps. The lights' receive runs last
on both steps, so it sees the same inputs.

On the parallel path (section 6.13) a shard keeps the same order over
each of its ranges: the parts' receives, which a node-local action keeps
inside the range (section 7.2), then the chips' pass, which writes in
place, then the lights' receive. The pass reads each word's Global-latch
and Led-Enable into the light inputs before it writes the word's next
latch (section 6.18), so the lights see the state before the step there
too, and each shard writes only its own blocks' inputs and lights. In a
bundle whose `lanes_read` is set, each shard first calls
`fill_stored_lanes()` for each of its ranges, in every clocked section,
before its first receive of the bundle. A bundle that latches never
runs on that path, since a code under which chips latch is not
node-local (section 6.9), so there only a part's read sets
`lanes_read`. The fill on that path works as follows:

- Each shard runs the bundle through a step of its own, as it must
  anyway, since a step carries the section and range its caller works
  on. The shard sets the memory lanes' bit in its own step's `resolved`
  after its own fill, so no shard writes a byte another reads.
- The shards share the array's `step->data` and `step->check` and
  write only their own blocks' entries, which no other shard's entries
  overlap.
- A parallel bundle's actions are node-local, so a part reads only its
  own range's lanes, which its shard has filled.
- The rows the fill reads are the state before the bundle. The shard
  has applied the run's earlier bundles to its own blocks in place, and
  their deviations reach the fill because the driver sets, before the
  run, the may-deviate bit of every row a write of the run may deviate
  (section 6.13). A bundle whose parts read the lanes writes no lane.

A value read (`value_parts`) calls the part's value hook, which reads
only the part's state before the step and changes nothing. In an
admitted bundle every value read belongs to an action that drives
nothing, so it runs in the chips' receive, which both steps share
(`receive_section()`), or to a cube send, whose drive runs in the cube
bus, which both steps share (`step_bus()`); a drive of a folded bus
that reads a value keeps its bundle bus by bus by the value condition.
The bundles the rule takes beyond those
whose cycles pass the owner test of section 6.14 follow from the
declarations, not from a list the rule keeps:

- a STORE that strobes the front-panel lights;
- with the router modeled, a LOADA with BSEL, a read of flag 6, and RUG
  reads and writes of router registers;
- a LOADI that addresses a matrix board;
- SPRINT's words that move no lanes and take no per-node rows: LBL,
  LBH, an SOP or a SPRINT-RUG without memory-bus traffic, and the eager
  reference path's settle-only action. This follows from SPRINT's
  declarations (`design-sprint-fpu.md`), and host measurements §25
  finds `sprint-constant`'s LBL and LBH on the one-pass step;
- SPRINT's memory-bus writes, an SOP's, an MB write of the sink or a
  SPRINT-RUG write with MB-ENABLE, in a bundle in which no clocked
  section drives or writes a memory lane: beside a NOP, a LOADA, a
  LOADB, a RUG write, RUG-NEWS, RUG-CUBE, a READ of a chip or a LOADI.
  This follows from the same declarations, which declare a memory read
  and no drive for these words;
- with the I/O slot accepting its model, as it does on every machine a
  configuration builds (decision D33), the I/O system's actions that
  drive no bus and read no lanes: WRITE-REG and the block commands on
  every machine, and READ-REG on a machine without a board, since its
  actions give no rows, declare no memory read and declare the
  instruction bus only on a machine with a board
  (`design-framebuffer.md` §§6.1, 6.14);
- with the cube wires modeled, a bundle that latches whose sections the
  rule takes otherwise: NEWS steps, cube swaps and the router's wire
  sends under WDS 19, in a LOADB, a STORE, a NOP or a RUG cycle
  (*Bundles that latch*, below).

These keep the step bus by bus:

- a ROUTE, whose opcode entry drives the lanes and reads the router's
  values, and whose router action reads the lanes;
- a bundle that latches in which a section's send loads R and some
  clocked section's declarations drive or write a memory lane
  (`array_lanes_undriven()`), such as the llsr's LOADB beside a STORE
  in another section;
- a SPRINT word that drives the lanes or takes per-node rows: an SOP's
  MB read, a SPRINT-RUG read with MB-ENABLE, an ISOP;
- a SPRINT memory-bus write in a bundle in which the chips of some
  clocked section drive a memory lane, beside a STORE or a RUG read;
- a READ of a board's register, which the board drives onto the
  instruction bus, and a register read of the I/O system on a machine
  with a board, whose action may drive it.

**Bundles that latch.** A bundle that latches on the cube wires, a NEWS
step, a cube swap or one of the router's wire sends under WDS 19,
differs from the bundles above in its cube pins, which the chips drive
and the cube-wire part resolves across every chip of the machine
(section 6.9; `design-router.md` §6.1). The chips' pass works range by
range, so it cannot resolve them, and it calls no value hook while it
drives, which a send under WDS 19 needs (`value(WIRE_OUT)`). The one
pass therefore does not fold that bus. It runs it as the step bus by
bus does, through the same function, before any receive.

On the step bus by bus each bus's drive and resolution is one function,
`step_bus()`: it clears the drive slots, has every driver that declares
the bus in a clocked section drive it, has `resolve_bus()` check the
drivers and resolve it, and marks it resolved. `step_bus_by_bus()`
calls it for each bus in the fixed order of section 6.1, and the one
pass calls it for the cube pins alone:

```c
/*
 * One bus's drive and resolution: every driver that declares the bus in
 * a clocked section drives it into its cleared slot, and resolve_bus()
 * checks the drivers and resolves it. The step bus by bus runs every bus
 * through it, in the order memory data lanes, check lanes, instruction
 * bus, cube pins, global lines, so that a drive may read the buses
 * resolved before its own; the one-pass step runs the cube pins through
 * it, before any receive, in a bundle whose cube_bus is set.
 */
static void	step_bus(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus);
```

The decode records when the one pass runs it, in a field of
`array_bundle_t` beside `latching`. The field is set where the step bus
by bus's cube bus would drive or resolve anything, which takes one of
two conditions:

- some clocked section's chips declare the cube pins, the condition
  under which `step_bus()` calls their drive (`declares_bus()`);
- the bundle latches, the condition under which `resolve_cube()` calls
  the resolve hook.

Where a chip sends, the bundle latches, since a sending code is heard
only in a latching group and an unheard one declares nothing (section
6.9). The converse fails: CUBE-CNTL 7 latches while no chip declares
the pins. The field takes both conditions and rests on neither implying
the other:

```c
	/*
	 * The step bus by bus's cube bus drives or resolves something:
	 * some clocked section's chips declare the cube pins, or the bundle
	 * latches. With chips_alone set, the one pass runs the cube pins
	 * through step_bus() before its first receive.
	 */
	bool		cube_bus;
```

A sending chip's drive reads the resolved memory lanes in one case: its
cycle loads R, as a LOADB does, and it drives R as its cycle loads it,
the checked word of its lanes (inference `cube-transfer-post-load`;
`array_cube_send_latches()`, which reads them through
`array_step_lanes()`). It reads them whatever its WDS, since the decode
cannot see a chip's WDS. One predicate beside
`array_cube_send_latches()` in `cube_chip.c` decides the case from the
decoded cycle, through the test of the section's writes that function
makes:

```c
/*
 * Whether a sending chip's drive in section s may read the resolved
 * memory lanes: the section's chips send (cycle->cube_sends) and its
 * actions load R, which a sending chip drives as its cycle loads it.
 * array_cube_send_latches() reads the lanes under the same test of the
 * section's writes, cube_send_loads_r().
 */
bool	array_cube_send_reads_lanes(const array_cycle_t *cycle, uint32_t s);
```

The decode ORs it into `lanes_read` beside the parts' lane reads, so
such a bundle takes the lanes as a bundle in which SPRINT loads from
memory does (*Lanes that carry the stored word*, above): the admission
requires `array_lanes_undriven()` of every clocked section, and the one
pass calls `fill_stored_lanes()` for every clocked section before its
cube bus. A LOADB declares no lane drive and writes nothing, so a LOADB
that latches takes the fill, unless another clocked section drives or
writes the lanes. A RUG-NEWS loads R too, and is judged the same way.
No opcode both loads R and drives or writes a lane: LOADB and RUG-NEWS
are the two that load R, and neither drives nor writes one (section
6.3). A bundle keeps the step bus by bus for a send's lane read only
where its sections' records differ, as with a LOADB in one section and
a STORE in another.

The chips' pass then latches as the chips' receive does on the step
bus by bus: both run `receive_section()`, whose `latch_cube()` reads the
resolved pins through `array_step_cube_pins()`, from the cube-select,
I/O latch and edge latch the cycle leaves.

*Why the cube bus is the same on both steps.* `step_bus()` is one
function, so the two steps can differ only in what it reads:

- the state before the step, the bundle and its cycles, which both steps
  keep until the commit;
- the router's state before the step and its section's pending field,
  which a send under WDS 19 reads through the router's value hook
  (`design-router.md` §6.5): no receive has run on either step, and a
  receive writes only next state;
- the resolved lanes, in a section whose send loads R: the stored word
  on both steps, by the fill's argument above;
- for the resolve hook, the drive slots, the clocked mask, the groups
  and the far-chip table (`design-router.md` §6.1).

Nothing in it reads the instruction bus or the global lines, which the
step bus by bus resolves around it and the one pass after it. Whatever
it raises, records or fails, it does so before any receive on both
steps, and nothing else in the drive and resolve phase of an admitted
bundle raises or records, so each receive sees the same stops, codes
and records on both steps. A part cannot read the cube pins, which
`array_step_cube_pins()` serves only to the chips. A chips' cube drive
that reads lanes the one pass left unresolved fails the array through
the lanes' own check (`step->resolved`), so a case the predicate missed
is a failure, not a different machine.

*Example.* In the 1991 llsr every chip holds WDS 19 and WDR 18
(`design-router.md` §3.3). Its LOADB under CUBE-CNTL 2 on an
8,192-processor machine of one section: no part acts, the router
included; the chips' actions declare no folded bus with a value, the
cube entry declaring only the cube pins and the router's values; the
lane rule is closed, since a LOADB writes nothing. So `chips_alone`
holds before the lane condition, `cube_bus` holds, and `lanes_read`
holds, since the even chips send and a LOADB loads R;
`array_lanes_undriven()` holds, since no driver declares a memory lane
and no write enable is set. The one pass fills every chip's lanes with
its stored word; `step_bus()` clears the slots, has the 256
even-parity chips drive their twelve pins with the router's wire
output, computing from the filled lanes an R they do not drive, checks
the chips' slot and resolves: each odd chip's pins 0 to 8 carry its far
chips' wire bits and pins 9 to 11, with no far chip on 512 chips, carry
nothing. The chips' pass loads B, R and COND from the stored row and
latches Cube-In 0 to 11 of every odd chip from its pins, 12 to 15 with
0, recording `cube-pin-undriven`. The step bus by bus fills the same
lanes, overlays nothing on them, runs the same `step_bus()` between the
instruction bus and the global lines, and its chips' receive latches
the same pins. The llsr's STORE under code 3 drives its lanes and loads
no R, so `lanes_read` is clear, no fill runs on the one pass, and the
odd chips send.

The one-pass step is the fast path `array-chips-alone`, whose reference
and off switch is the step bus by bus (section 6.1). The admission is
part of that fast path, not a fast path of its own: with
`array-chips-alone` off every bundle takes the step bus by bus, strobes
and other owners' actions included, so the engine pairs compare the two
steps on every bundle the rule admits (section 11.4).

The 128-bit step functions use NEON through `src/platform/simd.h` and are
the fast path `array-simd128`, whose reference is the 64-bit ones. Planes
and rows are padded to 16 bytes, so both widths see whole vectors
(invariant I12). Their gain is mostly the flipper (an inference from
the listing): clang already turns the 64-bit loops of LOADA, LOADB and
STORE into 128-bit ones, of their hot loops only the global-lines test
and the flip itself stay scalar, and the flipper, its scan and the
flip, takes 20 to 26% of a bundle with random flip registers (host
measurements §21).

### 6.13 Sharding

The packed engine divides the processors into shards of whole
1,024-processor blocks, one per thread, the step driver's own thread
taking shard 0; a block is 128 bytes of a plane or row, one cache line of
the primary host, and one 64-bit word of every per-chip bitmap. Every
array a thread writes is therefore partitioned at word boundaries, and no
two threads write the same word. Machines below 2,048 processors run one
shard. The default shard count is the host's performance-core count,
capped so that each shard has at least 8,192 processors: a shard of that
size spends about 130 ns a bundle on its share of the traffic, already
less than the serial work of each bundle that no shard divides, so a
smaller shard gains little (section 12.1); `shards` in the parameters
overrides it, up to one shard per block (section 7.1). Sharding is the
fast path `array-shard`, whose reference is one thread.

**Eligibility.** A queued bundle may run on the parallel path when all of
these hold:

1. each clocked section's record decodes to a cycle; the sections need
   not agree, and each runs on its own cycle, selection and section-wide
   values (`design-partitions.md` §6.11);
2. its marks say node-local and unable to stop (section 7.3);
3. it writes at most its own row, the one MADDR names, and that row has
   its data unit committed, and its deviation unit too unless
   `array_write_may_deviate()` rules a deviation out (sections 5.5, 7.3);
   a part's per-node rows are known only from its rows hook in the step,
   so a bundle whose part action declares `node_rows` runs serially,
   whether it reads or writes them (section 6.1);
4. no trace sink wants per-bundle records, and no audit window holds
   it (section 6.17).

The first two are facts of the bundle and the machine's parameters. Strict
mode is among the parameters, since it marks every bundle as possibly
stopping. The driver keeps the section-wide values per section, each a
function of that section's records alone, so no condition on their
agreement is needed. The third reads the commit bitmaps, which only the
serial path changes, and a write's case depends on Parity-p, which only a
RUG write to register 21 changes; such a write can stop (pin test, section
5.4), so it is never eligible. A condition that holds for the first bundle
of a run therefore still holds for its last. A bundle whose sections differ
runs on the parallel path as well, each shard running each clocked
section's blocks on that section's cycle; on both paths a section outside
the mask changes nothing (`design-partitions.md` §6.11). Among the 1991
routines that section 5.1 cites, the records differ only in the
time-sharing copy's LOADIs that carry a scratch-RAM word that differs
between sequencers, and wherever the sequencers follow different paths
(`design-partitions.md` §6.7), so a gang in lockstep decodes once and
independent partitions once per distinct record (section 12.1). Chip select
differs far more widely, since the routines that load it with each
sequencer's own offset leave it there for the words that follow (section
5.1), and it costs only each section's selection at issue.

**Runs.** The step driver takes the longest run of eligible bundles at the
head of the queue, up to 256, and executes it in three parts.

- *Before the barrier.* The driver computes what the run's bundles need
  from section-wide state: the values of ALU-SUM, ALU-CARRY, the edge
  latch and the router-pending field before each bundle, per section,
  which follow from that section's bundle fields and constants, so the
  run's sequence of them is known from the bundles alone. The driver
  keeps them, with the source fields, in one function, `next_latches()`,
  on every path; the router reads the pending field through
  `array_step_router_pending()`, which serves the bundle's value
  (section 7.2). The driver also calls the engine's
  `mark_row_may_deviate()` (section 7.3) for every row a write of the
  run may deviate, the row of each clocked section whose write issue
  counted in `queued_deviating_writes`, so the row's bit and the
  engine's flag that some row may deviate are set before any shard
  reads them, and no shard writes either. A
  run of fewer than 16 bundles then executes on the
  driver's thread over every block, with the same step functions; a longer
  one goes to the workers with one release, and the driver's thread works
  as shard 0.
- *During the run.* Each worker applies the whole run to its blocks, in
  order, a section at a time where its blocks lie in two or more sections,
  reading the section-wide values the driver computed and each section's
  cycle and selection, and skips the blocks of sections the bundle does not
  clock. It writes only its own blocks' planes, rows and per-chip state,
  and keeps per bundle its partial outputs: the OR of its chips' global and
  error pins, and of the part codes and late globals its parts raised,
  per section half, the read word per section if its chips drove
  one, the coverage of its loads per section (section
  6.4), its dirty masks per section, bit e for each element its step
  functions wrote (section 6.18), the inferences its step functions
  recorded, and its fail bit with the failure it keeps (section 6.1).
  No shard writes section-wide or machine-wide state.
- *After the barrier.* The driver fails the array if any fail bit is set,
  naming the failure that the order of section 6.1 picks. Otherwise it
  reduces the partial outputs by OR, the dirty masks among them, by AND
  for the coverage, by unique driver per section and by union, which
  are independent of order, and then, bundle by bundle: advances the clocked sections' sense pipelines;
  updates the source fields and records the inferences they carry, those
  each section's `inferred` and `seq_marks` masks name and those its
  provenance marks where its cycle uses the value (section 5.2), those
  each section's cycle decides (section 6.18), then those the step
  functions recorded and `power-up-zero` from the written bits;
  updates the written bits from the coverage (section 6.4), the
  section-wide latches and the mark summary; and advances the cycle
  count.

The work after the barrier is serial, bundle by bundle on the driver's
thread, as issue is, and no shard count divides the two, so they bound
what sharding gains. Section 12.1 projects them, assuming the profile's
bookkeeping and tracking stay serial, at about 210 ns a bundle on one
section and about 600 ns on four as measured, and eight shards taking a
bundle at 65,536 processors from about 2 µs to about 0.8 µs; with the
cuts of section 6.18, at about 125 to 155 ns and 325 to 405 ns, and
eight shards at about 0.4 to 0.5 µs (estimates).

The source fields are section-wide facts about the latches the
bundles load, kept per section: whether ALU-SUM was last loaded by a RUG
read, and what last loaded COND, a RUG read (inference
`rug-read-side-effects`, section 6.3), a LOADI with its selection's
outcome and whether its own word loaded the chip select (section 6.8),
or another cycle. The bundle that loads the latch sets its field, so
each is a function of the bundle sequence alone; the driver keeps them
bundle by bundle on every path, and records a field's inference when a
bundle whose actions read the latch finds it naming a RUG read or a
LOADI, a LOADI's through `array_record_selection()` with the outcome and
the same-word flag the field holds (section 6.8).

**Threads.** The run counter and the completion count are C11 atomics.
The driver publishes a run with a release store of the run counter, which
each worker reads with an acquire load before it reads the run; each
worker publishes its slots with a release increment of the completion
count, which the driver reads with acquire loads before the reductions.
A worker spins on the run counter for up to 100 µs after its last run
and then sleeps on a condition variable of the platform layer
(section 13): a sleeping worker takes tens of microseconds to wake,
about 150 ns a bundle over a run of 256. The gap between two runs of a
drain, the driver's serial work after a barrier, is about 21 µs on one
section and about 84 µs on four, which the spin bridges, near its bound
on four sections; the gap between drains, while the driver issues the
next 4,096 bundles, is 0.5 to 1.2 ms, so the first run of each drain
wakes the workers (sections 12.1, 12.2, estimates). How many threads a run uses and how
long they spin affect only speed, never a result, because every shard
count computes the same function (invariant I6).

The argument that sharding changes nothing (invariant I6) is then
structural. An eligible cycle's effect on each chip depends only on that
chip's node, the bundle, the node's memory lanes and the section-wide
values the driver supplies; its effects on the outside world are the
reductions above; it declares no stop, and a raise or a failed check fails
loudly; and the
facts that made it eligible cannot change inside its run. Any cycle the
argument does not cover takes the serial path.

### 6.14 Fused kernels

A fused kernel applies a run of eligible bundles in one pass over each
word: for every word of its blocks, a section at a time as on the parallel
path, it runs the step functions of the run's bundles in order, keeping
latches and flags in registers between bundles instead of writing them
back to the planes, and stores what the last bundle leaves. It is a loop
interchange of the parallel path, words outside and bundles inside, and
the fast path `array-fuse`, whose reference is bundle-by-bundle execution
(invariant I7).

The interchange is exact for node-local cycles: a step function's result
for word w depends only on word w's state after the earlier bundles and on
the section-wide values the driver supplies per bundle, never on another
word (invariant I2). Before the run the driver sets the may-deviate bit
of every row a write of the run may deviate, as before a parallel run,
so a word that reloads a row an earlier bundle of the run wrote with a
deviation reads that deviation. Everything a run produces besides state
goes where the parallel path puts it: each bundle's global and error
pins and coverage into its own output slot, its raises and
failed checks into the fail bit, its recorded inferences into its own
inference slot. After the run the driver does exactly what it does after a
parallel run, bundle by bundle (section 6.13): it advances the sense
pipelines, moving each READ word that leaves `recent[]` into `rdata`
through the same function as the serial path; keeps the source fields
and records each bundle's inferences in issue order; updates the written
bits and the mark summary; and advances the cycle count by the run's
length.

The interchange needs each step function in a per-word form, a function
of one word's state and the bundle's section-wide values, which the
fused loop calls word by word and the range loop calls over its range,
so a step function makes one pass over its words. Fusion removes
traffic only. Decode at issue and the bookkeeping after the run stay
per bundle on the driver's thread, projected at about 210 ns a bundle on
one section and about 600 ns on four, or about 125 to 155 ns and 300 to
395 ns with the cuts of section 6.18 (section 12.1, estimates), so they
bound what a fused run gains (section 12.3).

**Admission.** A run is fused when every bundle in it is eligible for the
parallel path, every decoded cycle of every bundle in it passes the
owner test below in each section, and the run matches one of two
patterns, each repeated
with every address advancing by the same stride and every other field
equal from one repetition to the next:

- **LLS:** LOADB, LOADA, STORE: the bit-serial loop of two- and
  three-address arithmetic [BETA p. 11; CMIS p. 16];
- **LILS:** LOADA, LOADI, LOADB, STORE: arithmetic with a constant,
  whose LOADI data may change between repetitions [BETA p. 12;
  CMIS p. 19].

*The owner test.* One function, `array_cycle_chips_only()`, decides
whether a section's decoded cycle acts on the chips and the memory port
alone, the two owners whose work the step functions do, and admission
asks nothing else about owners. The test is "no owner whose hooks the
step calls": it passes the cycle when no other owner counts, where

- a part counts when it is modeled and the section uses it: its slot
  acts, the section's select entry uses it, or an action the cycle
  selects in the decode tables uses it (`use` other than
  `ARRAY_PART_USE_NONE`) or reads its values (`value_parts`). Decode
  derives two masks per section once (`array_selection_t`): the parts
  whose drive, receive, commit and discard hooks the step calls, those
  a slot, a table entry or the select entry uses, and the parts the
  section uses, those and the parts whose values an action reads. The
  step calls hooks by the first, and the owner test, fusion and the
  marks judge by the second, which contains it, so the test and the
  step cannot disagree about a part whose hooks run. A third mask, the
  used parts but a part whose slot only settles, names the parts whose
  bundle fields the cycle consumes; the provenance recorders and the
  activity histogram read it (section 9.3), and no scheduling decision
  does. A value read
  changes no part's state, so it calls no hook. An unmodeled part never
  counts: its observable use stops at decode (section 5.2), its internal
  use is skipped, and a read of its values stops on the reading chip,
  the action's `part-unmodeled` derived from its `value_parts`. An
  absent part never counts: its fields act on nothing. A
  modeled part's own fields reach the test through its slot, which the
  part's decode sets from them;
- a built-in owner other than the chips and the memory port, the
  front-panel lights and the sequencer's codes, counts whenever the
  record holds a field value or a code it owns (`bundle_fields.c`, as
  `bundle_fields_owners()` collects them: any value but 0 of a field
  whose 0 is idle, each code an encoded field holds), whatever the
  parts' states, since the step runs its receive on every such bundle.

The test names the owners it admits rather than the ones it refuses, so
a part or a built-in added later is refused without an edit to it.
The one-pass step of section 6.12 does not use the test. It runs one
bundle, so it can call another owner's receive before the chips' pass,
and it admits a bundle whenever the step bus by bus would call no rows
or drive hook in it, running the cube bus itself where the bundle
latches. It loses no bundle the test admitted. A section that passes
the test uses no modeled part, so no part gives rows, declares a bus or
reads the lanes in it. A latching section's cube entry names the cube
wires, so a bundle whose every section passes the test does not latch,
and no send in it reads the lanes. The lane rule is the same in both
rules. The value condition refuses only entries that drive a folded bus
and read the router, ROUTE's, which the test refuses with the router
modeled and which stop at decode without it.
Fusion and the audit of section 6.17 keep the test: a
loop over words cannot run another owner's receive between two bundles,
and a quiet repeat runs no receive at all.
LATCH-LED is a code the lights own in `enc_a`, a field the chips
own, so a STORE that holds it fails the test by its code. A modeled
part that acts through a field it reads but does not own fails it by
what decode reports for the part: a model in SPRINT's slot acting on
INSTR by its slot, the cube wires, under a CUBE-CNTL code whose
cube-table action names their part, by that action, and the matrix
board, under a chip select that addresses a board, by the select entry.
Invariant I7, section 6.17 and `design-panel.md` (P6, §6.1) cite this
test rather than restate it.

*The router in LLS and LILS.* LOADA and STORE declare no router use:
what they do to the router's latches the driver notes in each section's
router-pending field, from bundle fields alone, as it keeps ALU-SUM,
and the router applies it at its next action (section 6.13;
`design-router.md` §6.5). The owner test therefore passes them, with
the router modeled or not, and LLS and LILS runs fuse. Two reads in
these opcodes do use the router: a read of flag 6, and a LOADA with
BSEL, which loads B from the route bus on the chips whose WDS is 19
(section 7.2). Each declares the router's values, so its cycle fails the
owner test with the router modeled, though the step calls none of the
router's hooks for it (`design-router.md` §7.4). Such a cycle takes the
one-pass step all the same, whose admission a value read does not
affect (section 6.12).

A fused kernel inlines step functions only. Any other owner's receive, a
part's (section 7.2), the front-panel lights' (`design-panel.md` §6.1)
or any other built-in's, would have to run on each block between the
step functions of two bundles, before the chips' receive of its own
bundle (section 6.1), which a loop over words cannot do. Because the
owner test admits only the chips and the memory port, every other
owner, present or future, keeps its bundles on the parallel path
unfused, where its receive runs; a transfer loop whose STOREs hold
LATCH-LED is such a run.
The patterns choose which specialized loop
runs, so that the step functions inline into it; they are not
correctness conditions. A run that reads deviating rows, runs in parity
mode, uses a nonidentity flipper, reads unwritten state or sets
must-be-zero bits is fused like any other and takes the same branches of
the step functions as when unfused. The fusion tests therefore perturb
runs with the general generators rather than from a list of conditions
(section 11.4).

### 6.15 Quiescence

The array side changes state only through bundles. Its quiescence horizon
(design §3) is infinite when an idle bundle would change nothing: no error
is pending, the last three bundles that clocked each section drove no sense
output in it, and every part reports itself idle. A section outside a
bundle's mask contributes nothing to it, so it never makes a bundle active
(`design-partitions.md` §6.10). A section record is idle when each cycle
it decodes to is: its opcode is NOP and none of the actions it selects,
the chips' or a part's, declares a stop, an error, a bus it drives or
reads, a part use or an item it loads (section 5.2). A bus read, which
writes its section's read-data pipeline, keeps its record active through
members the test already reads, by construction: the chips read the bus
only under READ, which is not NOP, and every action a part's decode
fills declares a use, which decode requires of each acting part slot
(section 7.2). The test therefore has no term for `reads_bus` or
`reads_instr`, nor for any member a part action adds. One pure
function, `cm2_array_record_idle()`, is that test: it decodes the record as issue does and reads the
declarations, so a write enable or any part's operation makes a record
active without a list of fields or parts. A bundle is idle when the record
of every section it clocks is. Issue reports that as
`cm2_array_issued_t`'s `idle`, through the same function (section 7.1);
the sequencer's idle skipping uses it (`design-sequencer.md` §6.9), and
its diagnostic mode asks the function of a word's own record
(`design-sequencer.md` §6.5). Otherwise the horizon is zero, and at most
three idle bundles make it infinite.

`cm2_array_repeat()` applies n copies of a period of p idle bundles, p
from 1 to `CM2_ARRAY_PERIOD_MAX` (32), to a quiescent array by executing
the first copy of the period through the ordinary step and then advancing
the cycle count by (n − 1)·p, and each clocked section's count of clocked
bundles with it, in constant time (section 7.1); p = 1 is the one-bundle
repeat. The counts advance through `section_clocked()`, once for each
bundle of the period and each section it clocks, with n − 1 copies and the
bundle's activity cell, which `period_idle()` keeps as it decodes the
period to test it, so each section's activity histogram counts the skipped
copies as stepping them would (section 9.3). The cycle count advances
through `array_skip_cycles()`, which also adds the cycles skipped to the path
counter `skipped-cycles`. The mask is the same in every bundle of a period
(`design-partitions.md` §6.10). The shortcut equals stepping by
construction rather than by a list of the effects a copy may have, and the
argument holds bundle by bundle. The declarations keep an idle copy from
changing any state of a quiescent array but the cycle count, which a step
reads only through `array_step_bundle_cycle()`, and an idle step only to
label records: its one other reader, the front-panel lights' receive, acts
only in a strobe, which is never idle (`design-panel.md` §6.7). So every
later copy of each bundle executes the same step from the same state as
its first. It raises no stop the first did not raise, and records only the
inferences the first recorded, which the record already holds with an
earlier cycle (section 7.4). Whatever an idle bundle records, and the stop
strict mode makes of it, therefore happens in the first copy of the
period, exactly as when stepping.

The shortcut is the fast path `array-idle-skip` (section 7.5). With it
off, the copies are issued one by one, and the suite compares the two.
Since at most three idle bundles make the array quiescent, the repeat
tests quiescence after draining before each of the first four copies.

Whether an error is pending is asked of the engine, not derived from the
sense pipelines: with Error-Enable clear a pending code drives no error
line, so every `recent[]` entry is zero while the next bundle still
records the code. Quiescence, and the horizon built on it, need that
fact on its own.

### 6.16 Worked examples

**Bit-serial add** [CMIS p. 16; TS90 p. 91; BETA pp. 4-5, 11]. One
processor adds b = 3 (bits 1, 1) into a = 1 (bits 1, 0), least
significant bit first, with the carry in flag 0, initially 0. Each bit
is LOADB at b's bit with COND from flag 7 inverted (so COND = 1) and
ALU-SUM 0x96; LOADA at a's bit with FLAGR 0 and ALU-CARRY 0xE8; STORE at
a's bit with FLAGW 0.

| Bit | A | B | F | n = 4A+2B+F | sum (0x96 bit n) | carry (0xE8 bit n) | after STORE |
|---|---|---|---|---|---|---|---|
| 0 | 1 | 1 | 0 | 6 | 0 | 1 | a0 = 0, flag 0 = 1 |
| 1 | 0 | 1 | 1 | 3 | 0 | 1 | a1 = 0, flag 0 = 1 |

The result bits 0, 0 with carry out 1 are 4 = 1 + 3.

**Context** [CMIS pp. 17-18; BETA p. 11]. The same STORE on a processor
whose context flag (flag 1) is 0, with LOADB taking COND from flag 1
uninverted: COND = 0, so the processor drives its C latch, the bit LOADA
read, back to a's address, and flag 0 is not written. Storing to a third
address instead would copy a's bit there; the conditional three-address
form loads C from the destination with a RUG-W-A to register 31 before
the STORE [BETA p. 11].

**Direct write to one chip** [BETA p. 11]. In a machine of one section
with `first_chip` 0 and with chip-select 3, a LOADI with data 0x8001 at
row r loads A = 0x8001 in every chip, C with each chip's own word at r,
and COND = all ones in chip 3 only; a STORE at r with WE-CNTL 1 and FLAGW
7, so that no flag is written, writes 0x8001, through chip 3's flipper,
into chip 3 and writes every other chip's word back unchanged from C.

**Two RUG registers in three cycles** [BETA p. 11]. RUG-W-A to register
31 at row r1 loads C with r1's word (the register written is the sink);
RUG-W-C to register 17 at row r2 writes flip0 from C and loads A with
r2's word; RUG-W-A to register 18 writes flip1 from A.

**Error timing** (sections 6.7, 6.10). A LOADA in cycle k reads a word
with an uncorrectable syndrome on chip c, whose Error-Enable is set. The
step of bundle k raises code 4 on chip c; the step of bundle k+1 records
code bit 14 and the syndrome in chip c's error register (unless one of
the two bundles references register 19); the error line of chip c's half
carries bundle k's error, and a microword in cycle k+3 samples it.

### 6.17 Audits and quiet repeats

The sequencer's active skipping (`design-sequencer.md` §6.17) applies
further periods of a loop whose bundles are active but leave the array
as they find it: they reload latches, flags and rows with the values
those already hold, and only the row they address may move. The array's
half has three pieces. The **audit** observes one window of bundles and
says whether it was **quiet**. The **row match** says whether a copy of
a window's bundle that addresses another row would execute as the
window's bundle did. The **quiet repeat** applies copies of a quiet
window without executing them; it is the fast path `array-quiet-repeat`,
whose reference is issuing every copy (section 7.5).

**Quiet.** A window of bundles is quiet when all of these hold:

1. **Owners.** In every section each bundle clocks, every cycle passes
   the owner test of section 6.14 (`array_cycle_chips_only()`): the
   chips and the memory port, the owners whose state the commit
   installs, are the only owners that act. A part keeps state outside
   the array's canonical state, and a strobe changes the lights, so
   either makes the window active.
2. **State.** No commit of the window changed an element of the
   canonical state, the item table of section 7.1, but the counters and
   the pipelines, which every bundle pushes into; and at the window's
   end each section's pipeline has the form it had at the window's
   start (section 5.6): the same three outputs oldest first, each end
   read under its own count of clocked bundles, and the same read-data
   register. The counters are the cycle count, which every bundle
   advances, and each section's count of clocked bundles, which every
   bundle that clocks the section advances.
3. **Nothing else.** No bundle stopped, and no trace sink is attached,
   since a sink receives every bundle the array executes (section 7.1).

The pipelines are compared at the window's end, not at each commit,
since every bundle pushes its outputs, and they are compared by form,
not entry by entry. The raw entries would not do: a window whose count
of clocked bundles is not a multiple of 3 moves every output to another
entry, and a NOP from a count of 0 mod 3 over entries holding an idle
output, an idle output and a global one rewrites entry 0 with the idle
output it held, so every entry ends as it began while the global one has
moved from newest to middle and the next samples differ. What item 2
asks of the pipelines is what gives a copy the window's samples: the
first samples of a copy read the outputs of the window's last bundles,
where the window's first samples read those of the bundles before it.
Inferences the window records do
not count against it: a copy records only what its original recorded,
and the record keeps the earlier cycle (section 7.4), as for an idle
repeat (section 6.15). In strict mode an exercised inference stops the
bundle, so a quiet window there records none.

**What the audit compares.** The item table is the one definition of
the canonical state: restore, snapshots, the state digest and the
engine pairs all walk it. The audit compares each kind of the table
where that kind is installed, inside its installer, and decides each
kind's part of item 2 by one rule per kind:

| Kind | Rule | Where the comparison is made |
|---|---|---|
| `COUNTER` | not compared | nowhere: the cycle count advances with every bundle, and the path counters are not canonical state (section 9.3) |
| `MEMORY` | at each commit | the engine's write funnel (invariant I4), which compares each word it stores, data and check bits, with the word it replaces |
| `PLANE` | at each commit | the engine's commit, which compares each plane word it installs with the word it replaces |
| `CHIP` | at each commit | the engine's commit, word by word as for the planes; the light's latch and lit count change only in the lights' commit, which runs only for a strobe and marks the window changed |
| `SECTION` | at each commit | `commit_step()`, which compares the latches `next_latches()` computes with those they replace, field by field over the section fields the table declares; the last strobe's cycle changes only in the lights' commit |
| `WRITTEN` | at each commit | `written_set()`, the one writer of written bits, which compares the bit it writes with the bit it replaces |
| `PIPELINE` | at the window's end | each section's form, `cm2_array_pipeline_form()` of its five PIPELINE values (section 5.6), at the window's end against the form taken at its start, each end's outputs ordered under that end's count of clocked bundles, so an output that keeps its entry but changes its place in time counts as changed, and the read-data register's undriven flag is compared with its word; entry 4, the count itself, is a counter |

`array_audit_rule()` gives each kind its rule from a `switch` with no
default, the count `CM2_ARRAY_ITEM_KIND_COUNT` stopping through
`cm2_fatal()`, and the audit's end forms the verdict by walking the
kinds through it, so a kind added to `cm2_array_item_kind_t` fails to
build, under the project's `-Wswitch-enum` and `-Werror`, until it has
a rule. Each installer reports a difference with its kind, and the
refusal names the kind (`changed: section`). A field added to a kind
needs no comparison of its own: the engines compare the words they
install, which hold every field they keep, and `commit_step()` walks
the section fields the table declares. The build cannot check that a
kind's installer compares what it installs: that is a test obligation,
which the engine pairs meet from outside. In the differential suite
they take the canonical walk before an audited window and after each of
its bundles, and a quiet verdict fails when a walk differs from the
first in an element of a kind compared at each commit, or when the
pipeline forms of the last walk, `cm2_array_pipeline_form()` of each
section's PIPELINE values, differ from the first walk's (section 11.4):
the audit's own comparison, made by the same function. So an installer
that misses a change fails there, and a kind joins that walk by joining
the table.

Item 2 asks more than the induction below needs, which is only that the
window end in the state it started from. A window that changes an
element and changes it back is not quiet: the scan's passes over a row
of ones are such windows (`design-sequencer.md` §6.17). Comparing at
each commit sees a change where it is made, without a copy of the state
at the window's start, which memory makes too large to take.

**The audit.** `cm2_array_audit_begin()` drains the queue, discards any
kept window, opens a window at the next cycle to issue and takes each
section's pipeline form. Every bundle issued while the window
is open takes the serial, unfused path (section 6.13, item 4), so that
each executes alone through `commit_step()`: the installers compare as
they install, the first difference marks the window changed, and a
cycle the owner test refuses marks it active. Bundles still execute when
the queue drains, as at any other time; `cm2_array_audit_refusal()`
gives the first condition the window has failed among the bundles it
has executed. The sequencer drains each logged slot's bundle at the
end of its slot, as lockstep does, so that it can end a window as soon
as the window cannot be quiet (`design-sequencer.md` §6.17).
`cm2_array_audit_end()` drains the queue, compares each section's
pipeline form with the one taken at the start, closes the window and
reports the verdict, the window's
first cycle, its count of bundles and, for a quiet window, its token. A
window that reaches `CM2_ARRAY_PERIOD_MAX` + 1 bundles closes by itself,
not quiet, and later bundles take their usual paths, so an audit its
caller never ends costs at most 33 serial bundles. A restore closes an
open window, since it changes values outside any commit, and the
audit's end then reports that no window is open.

**The kept window and its token.** A quiet window is kept: the array
holds its records, masks and activity cells, at most
`CM2_ARRAY_PERIOD_MAX` bundles,
until the next audit begins or a quiet repeat consumes it. The token
that `cm2_array_audit_end()` returns names it by three numbers: the
audit's serial, which every `cm2_array_audit_begin()` advances, so that
no later window takes the name, not even one of no bundles that ends at
the same cycle; its end cycle, the next cycle to issue when it closed;
and the array's restore count then, which every call of
`cm2_array_restore()` that passes its item check advances before it
writes, the one writer of state outside execution (section 7.1).
`cm2_array_quiet_valid()` is true exactly when the window the token
names is still kept, the array runs, no trace sink is attached, the next
cycle to issue is the token's end cycle and the restore count is the
token's. Every way to leave the array in another state than the window
left, the counters aside, fails one of these tests: an issued bundle
advances the next cycle (a stop returns it, but only on an array that
has stopped), a restore advances the count, and a sink is seen directly;
an observe executes nothing, since nothing is queued after the window.
So no call has to discard the window when the array moves on: a lost
window is found where it would be used, the row match answers false and
the quiet repeat refuses it. A kept window is derived state: snapshots
omit it.

**The row match.** A copy of the kept window's bundle j whose record in
section s differs from the window's only in its MADDR lines executes as
the window's bundle j did when, for each cycle of the record that
addresses memory:

- `memory_row_index()` reduces the copy's lines exactly when it reduced
  the window's (section 5.5, `memory-address-alias`); and
- the row the copy's lines reach and the row the window's lines reached
  hold the same in every processor of section s: the same data, check
  representation and may-deviate bit, which the engine's `rows_equal`
  operation compares, and the same written bit, which the array
  compares.

A cycle that addresses no memory matches any lines, since decode reads
them only through `memory_row_index()` and only for a cycle that
addresses memory. `cm2_array_quiet_row_matches()` is the test. It is
pure, and false when the token is not valid. Each engine writes
`rows_equal` beside its per-row storage, and it compares everything that
storage keeps for a row: the reference engine's data, raw check bits and
may-deviate bit, the packed engine's data, deviation and may-deviate
bit. It reads rows as the step functions do, through the commit bitmaps,
so that a row in a unit never committed reads as zeros without touching
memory. The may-deviate bit (`deviation_rows`, section 7.3) is derived
state, which nothing observable reads; it is compared because the
bundle's marks read it, so that a copy reads of its row exactly what its
original read.

The test suffices because a bundle's issue and step reach its row in
three places only: the step reads the row through the one row accessor
(section 6.1), which gives its data, its check representation and its
written bit; the step reduces the lines through `memory_row_index()`;
and issue reads the row's may-deviate bit for the bundle's marks
(section 7.3). The marks also read the mark summary's queued counts,
so a copy issued behind other queued bundles can be marked otherwise
than its original, as any bundle can between run-ahead and lockstep;
a mark steers only when work runs (section 7.3), and nothing in the
induction below reads one. The rows are compared in the state the
window left, which holds the rows of its start state, since the window
was quiet and its token is valid.

A quiet window also leaves every may-deviate bit as it found it, though
no installer compares the bits: the write funnel sets a row's bit when
it stores a word that deviates (section 7.3), a quiet window stores only
the words its rows already hold, and a row that holds a deviating word
has its bit set already, because the word was stored through the
funnel, by a step or by a restore.

The sequencer asks at most K · p · S row matches of one application,
with K at most 256 periods (`SEQ_ACTIVE_CHUNK`, `design-sequencer.md`
§5.7), p at most 32 bundles and S at most 4 sections; each compares two
rows of one section, P/(8S) bytes each for P processors: 1 KiB on 8,192
processors and one section, 2 KiB on 65,536 and four.

**The quiet repeat.** `cm2_array_quiet_repeat()` applies `count` copies of
the kept window the token names, copy i with the MADDR lines `lines[i]`.
With `array-quiet-repeat` on, it advances the cycle count by count · p,
through `array_skip_cycles()`, and each section's count of clocked bundles by
count times the window's bundles that clock it, through
`section_clocked()` once for each bundle of the window and each section it
clocks, with `count` copies and the activity cell the audit kept for that
bundle (section 9.3); a copy's MADDR lines change no cell, which does not
depend on them (decision D35). It reads each pipeline's form under the
count before the copies, then advances the count, and only then writes the
form back under the advanced count n, the i-th oldest output into entry (n
+ i) mod 3, so that `recent[c mod 3]` again holds the output of the bundle
whose count was c (section 5.6): constant time per section, reading no row
and executing no step. With the fast path off, it issues the copies one by
one through `cm2_array_issue()`, each copy under an audit of its own; a
copy whose audit is not quiet fails the call with `CM2_ERR_INTERNAL`,
naming the copy, the bundle and the first element that changed. Either way
the cycles issued and the state after the call are the same, and the call
consumes the kept window.

**Why a quiet repeat equals issuing the copies** (invariant I18). Call
two states *alike* when they agree in every element of the canonical
state but the counters and the pipelines' entries, and each section's
pipeline has the same form in both. A step depends on nothing more: it
reads a pipeline only through its form, when it moves a leaving READ
word into `rdata` and writes its outputs into the entry the count names
(section 5.6); it reads the cycle count only to label records, through
`array_step_bundle_cycle()` (section 6.15), whose one other reader, the
lights' strobe, item 1 excludes; and it reads a section's count only
through `array_step_section_clock()`, which only parts call, and item 1
excludes parts. The proof is by induction over the copies, bundle by
bundle. Before the first copy the state is alike the window's start
state: no commit of the window changed an element, each pipeline has
the form it had at the start (item 2), the may-deviate bits are as they
were (above), and the token's validity says that nothing has changed
the array since. Suppose that copy i's bundle j starts from a state
alike the one the window's bundle j started from. Its record is the
window's, or a matched copy of it, so its decoded cycle is the window's
but for the row, and its row holds what the window's row held. Every
step function, hook and resolution reads only the state before the
step, the decoded cycle and the buses (invariant I2), so the step
computes what the window's bundle j computed: the same next values,
which item 2 makes equal to the values they replace; the same outputs,
pushed in the same order, which keeps the forms alike; the same
inferences, which the record already holds with an earlier cycle; and
no stop. The next bundle starts from a state alike its original's.
After count copies the state is alike the window's end state, with the
counters advanced by the copies' bundles, and so alike what the quiet
repeat leaves. Two alike states with the same counters are equal
element by element, since each pipeline's entries are its form placed
by its count.

**The lights.** A strobe fails the owner test, so no quiet window holds
one and no quiet repeat crosses one. Between strobes no light's stored
state changes and each lit-cycle total is a closed form of the cycle
count (`design-panel.md` P6, §6.2), so a view at any cycle, one inside a
repeated stretch included, reads what issuing every copy gives.

**Cost.** An audit costs its window's bundles on the serial path, each
executed alone, with the comparisons made as the installers copy: for
the blinking display's scan, 25 bundles of which three are active,
about one stepped period on one thread (*estimate*). A window
that its caller ends at the first refusal costs only the bundles up to
the one that changed something. A row match compares two rows of
P/(8S) bytes, 1 KiB on 8,192 processors, in 30 to 100 ns (*estimate* at
tens of bytes a nanosecond), and less where a row lies in a unit never
committed. A quiet repeat costs constant time per section with the fast
path on, and its copies with it off. While no window is open, each
installer pays one test of a flag per commit.

**Example.** In the scan of `design-sequencer.md` §6.17 on memory that
holds nothing, the audited window is one pass at address a. Its LOADB
and LOADA load row a's bits, zero in every processor, and their flags
into latches that already hold those values, and set ALU-SUM and
ALU-CARRY to the values the previous pass left there; its STORE writes
row 0x173 and flag 7 with the values they hold; the pipeline ends with
the form it began with, three idle bundles' outputs and a read-data
register no READ touched. A copy's LOADB at row
a + 1 matches: row a + 1, like row a, holds zero in every processor,
neither row's written bit or may-deviate bit is set, and neither
address is reduced. A quiet repeat of 230 copies adds 5,750 to the
cycle count and to the section's count of clocked bundles, and writes
the pipeline's form back under the advanced count, each output
5,750 mod 3 = 2 entries on.

### 6.18 The fixed cost of a bundle

A bundle's host time has a part that grows with the machine and a part
that does not. On one thread, `array-context` takes 346 ns a bundle at
8,192 processors, of which decode at issue takes 128 ns, the step's
bookkeeping 66 ns and the tracking of written bits, inferences and
errors 16 ns; at 65,536 processors in four sections it takes 1,976 ns,
1,352 of them in the kernels, and the four sections repeat most of the
per-bundle work, 404 ns more than one section does (host measurements
§21, measured). This section specifies how issue, the step driver and
the packed engine cut that cost, by two rules: each fact is computed
once, at the scope of what it depends on, and each common step function
makes one pass over its words.

**Scopes.** Each fact that issue or the step computes depends on some
inputs, and those inputs decide how often it must be computed: never
less often than they change, which would be wrong, and no more often,
which only costs time.

| Fact | Depends on | Computed |
|---|---|---|
| the static decode: the decoded cycle without its row | the cycle fields but MADDR, the heard bit, the parameters | once per distinct key, by the decode memo |
| the row and its alias | MADDR, the memory size, and whether the static decode uses MADDR without a part's per-node rows | per decoded cycle, at issue |
| the selection | the section's chip select and the cycle's opcode | per clocked section, at issue |
| the class facts: the chips-alone test, whether a part reads the lanes, the lane rules, the static half of the marks | the decoded cycle and the select class | once per pair of decoded cycle and class in a bundle, at issue |
| whether no clocked section drives or writes a lane | the decoded cycle and the select entry | per clocked section, at issue, only in a bundle whose parts may read the lanes |
| the dynamic half of the marks | the mark summary, the rows that may deviate, the parts' committed state | per decoded cycle at issue, and a part's issue hook per section |
| the inferences the cycle decides | the decoded cycle and the section's selection | per clocked section, by the driver |
| the written bits a step sets | the items the section's step covered | per clocked section, at commit, as one mask |

The *heard bit* is whether some section of the section's partition
group latches its cube pins, so that the chips of a send-only cube code
send (`design-router.md` §6.1). Three things hold each fact to its
scope:

- `decode_static()` sets MADDR to 0 in its copy of the fields before it
  reads them, and a part's decode hook receives only those fields,
  masked to the part's own members, and a configuration the array
  froze at creation (section 7.2). No decode can therefore depend on
  MADDR or on dynamic state (invariant I19).
- The class-facts walk receives a section's cycle, select entry and
  part masks, never its selection, so it cannot depend on which chip
  the section selects.
- Where the structure cannot rule a mistake out, a test compares with a
  reference computation. The differential suite's reference machine
  decodes every record with the memo off (section 11.4), and the
  marks' oracle test recomputes every section's marks with the
  per-section walk (section 11.2).

| Mechanism | Kind | Checked against |
|---|---|---|
| class facts per bundle | internal rewrite of issue | the per-section marks walk, kept as a test oracle; the differential suite for the chips-alone mark; the marks' always-on checks (section 7.3) |
| the decode memo | fast path `array-decode-memo`, with its own registry entry | decoding every record |
| bookkeeping by masks | internal rewrite of the packed engine and the driver | the differential suite; the written-bit and audit unit tests |
| cycle-decided inferences in the driver | internal rewrite of the driver and both engines | the inference unit tests; the pinned inference records |
| the one-pass STORE | internal rewrite of the packed engine | the scalar reference engine |
| the flipper identity flags | part of `array-flip-skip` | the full exchange network |

A fast path keeps a slower definition beside it and a switch between
them. The internal rewrites compute the same function in fewer passes
and keep no second implementation, except the marks' oracle, which
only tests call. The packed engine's rewrites are checked against the
reference engine, as every packed kernel is. The driver's, which both
engines share, are checked by the unit and pinned tests that fix what
they compute. Only the memo replaces work with a lookup whose
correctness rests on a property of its own, invariant I19, so only the
memo is a fast path of its own. It has its own entry in the registry,
`array-decode-memo`, since every fast path has an off switch
(`CLAUDE.md`). A memo fault therefore shows as the memo's, and the
harness runs the packed engine without the memo as well as with it.

**Class facts per bundle.** What issue derives per section from its
selection, beyond the selection itself, reads the selection only
through its select entry and its part masks (`array_selection_t`). The
masks follow from the entry and the cycle, and the entry follows from
the select class, which `array_select_class()` gives from the
selection's kind and the opcode: no board addressed, a board under
READ, or a board under LOADI (section 5.2). Issue computes those
derived facts in one walk over the section's actions:

```c
/*
 * What a section's actions decide, given its cycle, select entry and
 * part masks: a function of the decoded cycle, the select class and the
 * parameters alone.
 */
typedef struct array_class_facts {
	uint8_t		lanes_open;	/* ARRAY_BUS_MEMORY rules open */
	bool		chips_alone;	/* array_chips_alone() */
	bool		parts_read_lanes; /* array_parts_read_lanes() */
	bool		send_reads_lanes; /* array_cube_send_reads_lanes() */
	bool		cube_pins;	/* the chips declare the cube pins */
	bool		may_stop;	/* a stop declared or a rule open */
	bool		declared_error;	/* an error other than the memory
					   checks and the part code */
	bool		loads_memory;	/* the chips load the lanes */
	bool		part_drives_lanes;
	bool		part_code_declared;
	bool		node_local;
} array_class_facts_t;

/*
 * One walk over cycle's actions with this select entry: the table
 * entries, the entry, each acting part's declaration. The lane rules
 * are evaluated once, for the chips-alone test and may_stop alike.
 */
static void	class_facts(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, const array_action_t *entry,
		    uint8_t used_parts, array_class_facts_t *facts);
```

`array_section_action()`, `array_chips_action()`, `array_chips_alone()`,
`array_parts_read_lanes()`, `array_cube_send_reads_lanes()` and
`array_lane_rules_open()` each take the entry, and the part masks where
they read them, in place of the section, with section forms that pass
the section's, so one implementation serves the walk and the step.
`array_lanes_undriven()` is no class fact: decode asks it only in a
bundle whose parts or cube sends may read the lanes, after the walk
(section 6.12). During one issue, issue
keeps the facts of each pair of decoded cycle and class it has
computed, at most three per decoded cycle, and a later section with the
same pair takes them instead of walking again. Nothing is stored in the
decoded cycle, which does not grow. Of the marks' inputs from array
state, parity mode, the row's deviation bit and the queued counts are
the same for every section that shares a decoded cycle, so issue
computes them once per decoded cycle. A part's issue hook is the
exception: it can read state of its own section, as SPRINT's reads
which error conditions the section's blocks arm, so issue calls it for
each clocked section whose facts declare a part code and never reuses
its result:

```text
marks(bundle):
    may_stop = bundle has a decode-time stop, or strict mode
    idle = AND over the decoded cycles of cycle_idle(c)
    node_local = true; may_raise_error = false
    for each decoded cycle c:
        parity = c.pmode or c is ROUTE or parity_chips or queued status
                 writes
        deviate = queued deviating writes, or c's row's bit (any bit for
                  a node_rows part)
    for each clocked section s, with cycle c and class k:
        f = facts(c, k), walked on the pair's first use
        fails = parity(c) or deviate(c) or f.part_drives_lanes
        may_stop |= f.may_stop
        may_raise_error |= f.declared_error or (f.loads_memory and fails)
        node_local &= f.node_local
        if f.part_code_declared:
            # the part's issue hook, per section, never reused
            may_raise_error |= part_code_kept(c, s, fails)
```

The walk evaluates the definitions of sections 6.12, 6.14 and 7.3 on a
section's actions. Those are its cycle's actions and its select entry,
and its masks follow from them, so two sections with the same cycle and
class have the same facts. The per-section walk that evaluates section
7.3 section by section stays in `decode.c` as the marks' oracle, which
only tests call: over random bundles, the marks and the chips-alone mark
that issue computes must equal it bit for bit (section 11.2). A mark
wider than the oracle's would pass every other check, since a mark only
steers work.

Acceptance checks a clocked section's cycle fields only when they
differ from every earlier clocked section's (`cm2_cycle_fields_equal()`),
since equal fields get the same verdict, and checks its chip select and
masks always. On one section the class facts spare the second
evaluation of the lane rules and the second walk over the actions,
about 5 to 10 ns a bundle. On four agreeing sections they also spare
three of the four walks and canonical checks, most of the 159 ns that
the three further sections add at issue, about 90 to 120 ns (estimates
from the profile, host measurements §21).

**The decode memo.** A loop issues few distinct records once MADDR is
set aside: an LLS loop three, and the blinking display's address scan
six, against 23,280 with their MADDR lines (research survey §65,
finding 4). The decode memo keeps the static decodes of recent records
and serves a record whose key equals one it holds. It is the fast path
`array-decode-memo`, whose reference decodes every record.

The decode splits in two, on both paths:

```c
/* The key: what the static decode reads of a record. */
typedef struct array_decode_key {
	cm2_cycle_fields_t	fields;		/* MADDR 0 */
	bool			heard;		/* the heard bit */
} array_decode_key_t;

/* The one maker of keys: a copy of fields with MADDR set to 0. */
static array_decode_key_t	decode_key(const cm2_cycle_fields_t *fields,
				    bool heard);

/*
 * The static decode of a record: every member of the decoded cycle but
 * its issue cycle, group, row, alias and selections, which it leaves
 * zero, and the cycle's decode-time stop. Its first act is
 * decode_key(); it reads nothing of fields afterwards. Reads the key,
 * the parameters and the parts' frozen configurations only.
 */
static void	decode_static(const cm2_array_params_t *params,
		    const cm2_cycle_fields_t *fields, bool heard,
		    array_cycle_t *cycle, array_stop_t *stop);

/*
 * The row of a decoded cycle that uses MADDR and takes no part's
 * per-node rows, with its alias, from the record's MADDR lines through
 * memory_row_index() (section 5.5); row 0 and no alias otherwise.
 */
static void	bind_row(const cm2_array_params_t *params, uint32_t maddr,
		    array_cycle_t *cycle);
```

`decode_cycle()` does, for each group of agreeing sections:

1. With the fast path on, it makes the record's key with `decode_key()`
   and looks it up. On a hit it copies the slot's cycle and stop into
   the queue entry. On a miss it calls `decode_static()` into the slot,
   replacing what the slot held, and copies the result. With the fast
   path off it calls `decode_static()` into the queue entry.
2. It assigns the issue cycle, clears the group and the selections, and
   calls `bind_row()` with the record's MADDR. Issue then sets the
   group bit by bit, as each section joins the cycle (`group |=`), and
   each section's selection. Nothing a slot held for an earlier bundle
   survives these assignments.

`array_decode()`, which `cm2_array_record_idle()` calls, is
`decode_static()` then `bind_row()` without the memo, so the idle test
stays pure.

```c
#define ARRAY_DECODE_MEMO_ENTRIES	256	/* a power of two */
_Static_assert((ARRAY_DECODE_MEMO_ENTRIES &
    (ARRAY_DECODE_MEMO_ENTRIES - 1)) == 0, "a mask picks the slot");

typedef struct array_memo_entry {
	bool			valid;
	array_decode_key_t	key;
	array_stop_t		stop;		/* decode_static()'s */
	array_cycle_t		cycle;		/* decode_static()'s */
} array_memo_entry_t;
```

- *Key.* The cycle fields with MADDR set to 0, and the heard bit. Two
  keys are equal when `cm2_cycle_fields_equal()` finds their fields
  equal and their heard bits agree. Equality alone decides a hit.
- *Hash.* `cm2_cycle_fields_hash()` is generated beside the equality
  from the same field table (`design-microword.md` §5.5), so every
  member enters it. In `uint32_t` arithmetic it starts at 2166136261
  and, for each member in member order, each converted to `uint32_t`
  (a `bool` to 0 or 1), sets h = (h ^ member) * 16777619; the memo
  then mixes in the heard bit the same way and folds the high half
  down, h ^= h >> 16. No member is wider than 24 bits, and no shift is
  of 32 or more. The slot is h & (ARRAY_DECODE_MEMO_ENTRIES - 1). A
  weak hash costs only collisions.
- *Collisions.* The memo is direct-mapped: two keys that share a slot
  evict each other, so a loop whose records share a slot misses on
  each of them every period, and the worst case, every record of a
  stream sharing one slot, misses on every bundle. A loop of k distinct
  records avoids any shared slot with a probability of about the
  product of 1 - i/256 for i below k, about 94% for k = 6 (estimate).
- *Bounds.* The table has a fixed 256 entries, about 230 KB on the
  primary host (estimated from the 752-byte decoded cycle, host
  measurements §21), allocated and charged to the budget when an array
  is created with the fast path on (section 10.4); creation fails with
  `CM2_ERR_NOMEM`, charging nothing, when the table cannot be
  allocated. No record makes it grow. A lookup costs a hash, one
  comparison and one copy; a miss adds one decode. A stream whose
  records all miss, crafted to collide or merely varied, costs one
  decode and one copy a decoded cycle.
- *Invalidation.* None. An entry is a function of its key and the
  parameters, and an array's parameters are fixed when it is created
  and reachable afterwards only as `const` (section 7.1), the fast-path
  set, strict mode and the parts' states, hooks and frozen
  configurations among them. The events that change an array change
  none of an entry's inputs:

  | Event | What it changes | Why the entries stay valid |
  |---|---|---|
  | restore | canonical state, the mark summary, the parts' state | the static decode reads none of them; the marks are computed after the lookup |
  | another fast-path set, strict mode or configuration | nothing in an array: a machine created with others creates another array | the parameters are fixed for the array's life |
  | trace attach and detach | the sink | the decode reads no sink |
  | run-ahead | how many bundles are queued when one is issued | the static decode reads no dynamic state; run-ahead already decodes a bundle up to 4,096 bundles before it executes (section 7.3) |
  | a stop, a discard, a failed array | the queue, the run state | an entry holds no queued bundle |
  | an audit and a quiet repeat (section 6.17) | the counters; a matched copy's MADDR lines | the decode reads no counter, and a copy's record differs from its original only in MADDR, which the key sets aside, so a repeat's copies hit |

- *Purity.* An entry is a function of its key by invariant I19. A
  part's decode hook receives the fields masked to the members
  `bundle_fields.c` lists for the part, with MADDR 0 whatever the list
  says, and its frozen configuration: at creation the array copies the
  `config_size` bytes the part's ops declare from `part_config` into
  storage of its own, and hooks receive only that `const` copy, NULL
  for a size of 0 (section 7.2). A change to the caller's configuration
  after creation, as a test part may make, therefore reaches no decode.
  A configuration is plain data: a pointer inside it would reach
  whatever it points at, which only the memo-off reference machine
  would catch. Every pointer the decode writes into a cycle or its
  stop points at a static decode table, a part's static action or a
  static name, never into the cycle, so a byte copy of a decoded cycle
  is the same cycle.
- *Threads and snapshots.* Only issue touches the memo, on the issuing
  thread. The memo is not state: snapshots omit it, restore leaves it,
  and the snapshot format is unchanged.

The path counter `decode-hits` counts the decodes the memo served
(section 9.3). On a hit the memo replaces `decode_cycle()`, 55 to 60 ns
a bundle, a figure that includes the clear of the 752-byte cycle, about
9 ns at 8,192 processors, since the profile charges the clear to the
decode (host measurements §21, measured), with a hash, a comparison and
a copy, about 15 to 25 ns (estimate: the copy reads and writes what the
clear wrote). It saves about 30 to 45 ns a bundle at either size
(estimate), and a miss costs about one copy more than a decode without
the memo. It is also the cache `design-sequencer.md` §15 weighs for
stepped scan slots, in which `decode_cycle()` takes 16.0% of a slot
(research survey §65, finding 6).

A part that needs MADDR, such as a model of the matrix board's
configuration EEPROM or of the I/O boards' registers (section 5.1),
reads it in the step, where it acts, through a step accessor of the
executing section's raw MADDR lines, `array_step_maddr()` in `part.h`.
No part cm2 models reads MADDR, so `part.h` declares the accessor only
beside a part that calls it. Its decode sees MADDR as 0, as every decode does, so
the memo serves its cycles too (decision D35 in design §15).

**Bookkeeping by masks.** Two pieces of the step's bookkeeping visit
only the members a mask names, where a loop over a fixed list would
test every member:

- *The engine's commit.* The packed engine keeps its dirty bits as one
  64-bit mask per section, bit e for element e (a static assertion
  holds `PACKED_ELEMENT_COUNT` to at most 64). `element_write()` and
  `element_change()` set bits, and `begin_step` clears them all, as it
  clears the step's coverage and staged writes, so no commit sees a bit
  an earlier step set, whether that step committed or was discarded. The
  commit visits the set bits of the OR of the masks in ascending element
  order: an audit window notes only the first change, so the order fixes
  which change a refusal names. The per-section bits the commit reads for the
  flippers and the pending codes are the same bits, so there is one
  representation and nothing to keep in step with it. On the parallel
  path each shard keeps its own dirty masks, which the driver ORs after
  the barrier, as it reduces the coverage (section 6.13).
- *The written bits.* The engine operation `covered` returns the mask of
  the items a range's step covered: the packed engine returns its
  `covered[section]`, and the reference engine computes each item's bit
  as it computes the item's test. Per clocked section the driver sets
  the bits of `writes & (covered | section-wide items) & ~written`
  other than memory, visiting set bits, and memory's row as section 6.4
  sets it. A bit already set is skipped because `written_set()` would
  leave it as it is and report no change to an audit.

Together they save 22 to 30 ns of an `array-context` bundle at 8,192
processors and 90 to 123 ns at 65,536, the medians of four passes (host
measurements §24, measured); its confirmation passes on the committed
source give 33 ns and 62 to 119 ns, the spread at 65,536 being the base
build's. `array-nop`, whose NOPs load no item,
takes 12 to 18 ns and 38 to 51 ns less. Four sections at 8,192
processors take 86 to 99 ns less, 19 to 23 ns for each section after
the first (derived, ibid.).

**Cycle-decided inferences in the driver.** `record_cycle_inferences()`
is one function of the driver, which `record_driver_inferences()` calls
once per clocked section; the engines record none of what it records.
It records `instr-unused-bits-ignored`, `memory-address-alias`,
`loadi-bit-order`, `partial-write`, `route-check-lanes`,
`route-memory-check`, `cube-cntl-pins`, `cube-chip-parity`,
`rug-reserved-no-op`, `reserved-flag-write`, `parity-error-executes`,
`request-write` for a STORE of FLAGW 6, and, for a READ or a RUG read
of register 21, the selection's outcome through
`array_record_selection()`, naming the selected chip where the
selection names a chip and `ARRAY_NO_CHIP` otherwise. The record is the
one the engines would make:

- `array_record()` records an inference once per step, whoever calls it;
- the step's entries reach the record only at its commit, so where in
  the step they are recorded changes nothing a commit sees;
- a strict-mode stop's precedence, by chip, reason, action rank and
  inference, does not depend on the order of the raises, and the driver
  reads the stop only after every phase (section 6.1).

It gains nothing measurable on one thread (estimate). It writes the
conditions once instead of once per engine, and on the parallel path it
takes these records off the shards.

**The one-pass STORE.** For each word of its range a STORE computes the
carry by the section's carry table, flag FLAGW's next word, and the
global term, latch and cube select; in a bundle the chips take alone
whose cycle writes, it also computes the word it drives, the sum by the
section's sum table through the flipper and the select with C. Its
per-word form (section 6.14) is three functions of one word w and the
section-wide values:

- *term:* `carry = carry(A, B, F)` and the global term
  `term = COND & carry`. The receive and the step bus by bus's drive of
  the global lines (`compute_global_terms()`) both take the term from
  it.
- *drive:* `out = select(COND, flip(sum(A, B, F)), C)`, where flip
  applies the word's four masks except in a run whose flippers are all
  at the identity under `array-flip-skip`.
- *receive:* the flag's next word `select(COND, carry, flag)`; the
  global latch's word, `nonzero_bit(term) ^ lane ones`; cube select's
  word, `(CUBE ^ cube-sel-xor) & 0xF` per lane; and two accumulators,
  the OR of `~latch & Global-Enable & lane ones` for the run's half of
  the section, and COND's missing bits, `missing |= ~COND & processors`,
  where `processors` is the run's mask of the bits that hold processors.
  For FLAGW 6, which copies R into REQUEST, and the flags 4, 5 and 7,
  which a STORE does not write, the flag reads as zero words and its
  next word goes to a scratch row, so every STORE takes the same loop.

The pass walks the range in runs (`word_run_at()`). A run ends at the
first of the range's end, the end of the section's half, the machine's
partial last word, and the first block whose flippers the drive takes
otherwise than the run's first. So every word of a run lies in one
half and flips alike, and holds a processor in every bit, except the
machine's partial last word, a run of its own, whose mask clears the
bits beyond the processors. Each run is one loop with no test per word,
in one of three modes: the receive alone; the receive and the drive
through the flippers; and the receive and the drive with the flippers
at the identity.

In a bundle the chips take alone, the step decides how its write takes
the drive (`packed_step_alone()`):

1. A cycle that writes neither half takes the receive alone.
2. A clean write, of both halves in ECC mode on every chip at the
   cycle's row (section 5.5), takes every word of its row from the drive
   and stores no deviation. The pass writes each word's drive, less the
   bits beyond the processors, which stay zero in the rows, as the
   staged row's word and ORs it into the data bits; then the STORE
   reserves the row's units.
3. Any other write, of one half, in the cycle's parity mode, with a
   chip whose Parity-p is set or at per-node rows, takes the drive's
   words from the same pass in the engine's drive scratch, and
   `prepare_write()`, the one definition of a merged write, merges them
   with the stored row, stages their deviation and reserves the row.

After the pass the STORE pulls each half's global line whose
accumulator is not zero. It covers the global latch and cube select, as
`field_load()` covers every chip field a step loads, and flag FLAGW
when `missing` is zero. A processor whose COND is clear in any word, a
full word before a partial last word included, leaves the flag
uncovered.

In a section whose cycle includes the lights' action, the STORE also
fills the step's light inputs (`design-panel.md` §6.1) from the words
its pass reads and writes: a chip's term bit is the complement of its
next Global-latch, and its Global-latch and Led-Enable bits are those of
the state before the step. Where next state is scratch, as on one
thread, a loop over the range's blocks after the pass gathers each
block's bits, masks them to the machine's chips with
`array_block_chip_mask()` and writes them through
`array_step_chips_light_inputs()`, as `pass_light_inputs()` does. Where
the pass writes chip state in place (section 6.13), each run's loop
gathers them before it writes the word's next latch, and ORs each
block's bits into its inputs, which the driver clears before the step,
so a block two runs share gets both runs' bits. These are the inputs
the step bus by bus's global drive writes, so the lights' receive sees
the same inputs on both steps (section 6.12).

The step bus by bus computes the drive on each of its data-lane drives,
LO, HI and CHECK, into the drive scratch; its drive of the global lines
takes each word's term from the term function, and its receive takes
the receive alone, its write being prepared from the resolved lanes.
The staged row and the commit's copy of it stay: a step can still stop
after the chips' receive, and memory must then be as it was (section
6.1).

With the flippers at the identity, a clean write's pass reads eight
planes, A, B, F, C, COND, the flag, Global-Enable and cube-sel-xor, and
writes four, the flag, the global latch, cube select and the staged
row; the commit's copy reads and writes one more each, so the STORE
moves 14 planes. Its loop spends 33 instructions a word, against an
estimate of 20 to 30 (host measurements §23.1, measured). Staging the
clean write's row in the pass, rather than taking it through the drive
scratch and `prepare_write()`, saves 64 to 129 ns of an
`array-context` bundle at 65,536 processors, and 5 to 11 ns at 8,192 in
five of six passes (ibid.). A STORE made of one pass per computation,
as in the build that host measurements §21 profiles, moves 34 planes,
27 read and 7 written, and spends about 50 instructions a word
(estimates from that record's loop counts: the one pass computes the
carry once, loads every operand once, vectorizes the global lines, and
makes no scan and one loop). Those passes take 80 ns of a bundle at
8,192 processors and 784 ns at 65,536, the flipper scan apart
(derived: the sum of the profile's STORE categories, ibid.). The
one pass saves about 28 ns and 333 ns of them, the medians of five
passes of `array-context` (host measurements §23.1, measured), against
an estimate of 35 to 50 and 350 to 450 ns, and a trial loop of 26.5
instructions a word gains nothing more (host measurements §23), so the
loop's instruction count does not bound its cost (inference: its vector
operations do). LOADA, LOADB and LOADI make one pass per element they
write, and take their per-word forms with the fused kernels that need
them (section 6.14).

**The flipper identity flags.** The packed engine keeps one flag per
1,024-processor block, 16 words, set when all four flipper masks of
every word of the block are zero. A one-section machine whose processor
count is not a multiple of 1,024 ends in a partial block, whose flag
covers the words it holds. `derive_flip_masks()`, the one writer
of the masks, rescans each block its range of words touches after it
writes the masks: the commit's range is a section whose flip registers
changed, and restore's is the one word of the chip it restores, whose
block it rescans whole. A block belongs to one shard (section 6.13), so
a shard that rederives the masks of its blocks writes only their flags.
Under `array-flip-skip` the STORE's drive and RUG-R-A and RUG-R-C skip
the flip of a block whose flag is set. In a block whose flag is clear,
both flip every word, which keeps the loop free of a branch per word.
With the fast path off both apply the four swaps to every word. A delta
swap with a zero mask returns its word, and a flag is set only when
every word of its block has zero masks, so each skip is exact. The
flags remove the scan of four mask words per data word, 20 ns of a
bundle at 8,192 processors and 144 ns at 65,536 (host measurements §21,
measured). `array-flip`, whose random flip registers leave no block
at the identity, takes 26 to 38 ns less a bundle at 8,192 processors and
221 to 248 ns less at 65,536 (host measurements §22, measured), against
a baseline that also ran the scan. Less the scan's share, the
branch-free flip, which the compiler vectorizes, gains about 6 to 18 ns
and 77 to 104 ns over a test per word (derived from the two
measurements, an estimate). Both compute the same words.

**What stays.**

- LOADA writes every I/O latch and I/O-from-pin field each time. The
  packed kernel computes both from the section's words of the current
  line array, which sits beside the other per-chip registers, four
  chips' lines to a 64-bit word and two shifts and masks a word
  (`design-framebuffer.md` §7.2). The two fields' stores take 4.7% of a
  bundle at 65,536 processors (measured, ibid., as constant stores) and
  about 5 ns at 8,192 (estimated from LOADA's other loops, 6 ns there);
  the line array's read adds one load a word, estimated at under 2.5%
  of a LOADA at 65,536 (`design-framebuffer.md` §12.1), which
  `array-lls` checks against that design's budget (§12.2). Section 15
  says why no constant fill replaces the read.
- Bundles whose sections differ decode once per distinct record
  (section 6.13), each through the memo.
- The key holds every cycle field but MADDR. Among them are `fp_instr`,
  the FPU instruction bus, which carries a literal or the Y bus in
  formats 4 and 5, and the INSTR bits a NOP or a READ ignores. A loop
  whose words vary those, as an FPU loop that streams literals varies
  `fp_instr` every word, misses on every bundle and pays one copy more
  than decoding. Setting another field aside would need it to reach
  the cycle only through one bound function, as MADDR does.

**Sharding and fusion.** Issue runs on the issuing thread and the work
after a barrier on the driver's thread, so no shard count divides
either (section 6.13): the memo and the class facts cut the first, the
bookkeeping by masks the second. The parallel path's range loop and the
fused kernel call the STORE's per-word functions that the serial path
calls, so the three compute a STORE by one definition (invariant I7).
The flipper flags are per block and the dirty masks per shard, so no
two shards write the same one. Section 12.1 projects what these cuts
leave.

## 7. Interfaces

### 7.1 The array API

`include/cm2/array.h` declares the array side's interface to the rest of
libcm2: the sequencer model, the test-program runner, the FEBI model's
recording, the native API's inspection calls, snapshots and the
benchmarks. Every function that can fail returns a `cm2_status_t` and
fills an optional `cm2_error_t` (`include/cm2/error.h`).

```c
typedef struct cm2_array cm2_array_t;		/* opaque */

typedef enum cm2_chip_kind {
	CM2_CHIP_BETA,		/* status serial number 1 */
	CM2_CHIP_BOXER,		/* 2 */
	CM2_CHIP_STUD		/* 4 */
} cm2_chip_kind_t;

/* How a part of the array side is present (section 7.2). */
typedef enum cm2_array_part_state {
	CM2_ARRAY_PART_ABSENT,		/* the machine has none */
	CM2_ARRAY_PART_UNMODELED,	/* present; a bundle needing it stops */
	CM2_ARRAY_PART_MODELED		/* present, with hooks */
} cm2_array_part_state_t;

typedef struct cm2_array_params {
	uint32_t		 processors;	/* 32..65,536, multiple of 32 */
	uint32_t		 memory_bits;	/* 64..2^20, power of two */
	uint32_t		 sections;	/* 1..4, equal (section 7.1) */
	uint32_t		 first_chip;	/* chip 0's physical address */
	const cm2_chip_kind_t	*chip_kinds;	/* one per chip */
	cm2_fastpath_set_t	 fastpaths;
	uint32_t		 shards;	/* 0: default (section 6.13) */
	bool			 strict;	/* exercised inferences stop */
	cm2_budget_t		*budget;	/* charged at creation */
	cm2_array_part_state_t	 part_state[CM2_ARRAY_PART_COUNT];
	const cm2_array_part_ops_t *part_ops[CM2_ARRAY_PART_COUNT];
	/* Copied at creation, config_size bytes; decode reads the copy. */
	const void		*part_config[CM2_ARRAY_PART_COUNT];
	void			*part_self[CM2_ARRAY_PART_COUNT];
} cm2_array_params_t;

typedef enum cm2_array_run {
	CM2_ARRAY_RUNNING,
	CM2_ARRAY_STOPPED,	/* a modeled stop; see the stop record */
	CM2_ARRAY_FAILED	/* a host failure or internal error */
} cm2_array_run_t;

/* What the array tells the issuer about a bundle (section 7.3). */
typedef struct cm2_array_issued {
	cm2_array_run_t	run;		/* after the call */
	bool		may_stop;	/* it can raise a modeled stop */
	bool		may_raise_error;	/* can assert an error line */
	bool		idle;		/* every decoded cycle is idle (6.15) */
} cm2_array_issued_t;

typedef enum cm2_array_output {
	CM2_ARRAY_OUTPUT_GLOBAL,	/* bit h: the global line of half h */
	CM2_ARRAY_OUTPUT_READ_DATA,	/* the read-data register */
	CM2_ARRAY_OUTPUT_ERROR,		/* bit h: CM ERR of half h */
	CM2_ARRAY_OUTPUT_HALT		/* bit h: half h's CM ERR pending */
} cm2_array_output_t;

#define CM2_ARRAY_GLOBAL_LATENCY	2
#define CM2_ARRAY_READ_LATENCY		2
#define CM2_ARRAY_ERROR_LATENCY		3
/* The longest period a repeat or a quiet repeat takes (6.15, 6.17). */
#define CM2_ARRAY_PERIOD_MAX		32
/* Observe after everything. */
#define CM2_ARRAY_NOW			UINT64_MAX

/*
 * A view: the caller's handle on the array as a microword executing in
 * one cycle sees it. cm2_array_observe() fills it and the caller holds it
 * by value; its members are the array's to read.
 */
typedef struct cm2_array_view {
	cm2_array_t	*array;
	uint64_t	 cycle;		/* the cycle it shows */
	uint64_t	 generation;	/* the observe that filled it */
} cm2_array_view_t;

/*
 * The kinds of state element; each has a table of fields (section 7.1).
 * The canonical walk takes them in this order (section 7.8): the counters
 * first, since restore bounds each count of clocked bundles by the cycle
 * count.
 */
typedef enum cm2_array_item_kind {
	CM2_ARRAY_ITEM_COUNTER,		/* the cycle count; the path counters */
	CM2_ARRAY_ITEM_MEMORY,		/* chip, row: data, check */
	CM2_ARRAY_ITEM_PLANE,		/* chip: a latch or flag plane (5.3) */
	CM2_ARRAY_ITEM_CHIP,		/* chip: per-chip element (5.3, 5.4) */
	CM2_ARRAY_ITEM_SECTION,		/* section: a section latch or source */
	CM2_ARRAY_ITEM_WRITTEN,		/* section, and row for memory (6.4) */
	CM2_ARRAY_ITEM_PIPELINE,	/* section, entry: a pipeline entry */
	CM2_ARRAY_ITEM_KIND_COUNT
} cm2_array_item_kind_t;

/* One element: its kind, its field and the indices its kind uses. */
typedef struct cm2_array_item {
	cm2_array_item_kind_t	kind;
	uint32_t		field;		/* index in the kind's table */
	uint32_t		chip;
	uint32_t		row;
	uint32_t		section;
	uint32_t		entry;		/* a pipeline entry (below) */
} cm2_array_item_t;

cm2_status_t	cm2_array_create(const cm2_array_params_t *params,
		    cm2_array_t **arrayp, cm2_error_t *error);
void		cm2_array_destroy(cm2_array_t *array);
/* The chips each section holds, P/(16S), by which chips are placed. */
uint32_t	cm2_array_section_chips(const cm2_array_t *array);
cm2_status_t	cm2_array_issue(cm2_array_t *array,
		    const cm2_bundle_t *bundle, cm2_array_issued_t *issued,
		    cm2_error_t *error);
cm2_status_t	cm2_array_repeat(cm2_array_t *array,
		    const cm2_bundle_t *bundles, uint32_t period,
		    uint64_t count, cm2_array_issued_t *issued,
		    cm2_error_t *error);

/*
 * A section's sense pipeline in time order (section 5.6): the packed
 * outputs of its last three clocked bundles, oldest first, and its packed
 * read-data register. All members are uint64_t, so the struct has no
 * padding and two forms compare member by member.
 */
typedef struct cm2_array_pipeline_form {
	uint64_t	 outputs[3];	/* entry (clocked + i) mod 3 */
	uint64_t	 rdata;		/* entry 3: RDATA, undriven flag */
} cm2_array_pipeline_form_t;

/* The form of a section's five PIPELINE values, by entry. Pure. */
void		cm2_array_pipeline_form(
		    const uint64_t values[CM2_ARRAY_PIPELINE_CLOCKED_ENTRY + 1],
		    cm2_array_pipeline_form_t *form);

/* The name of a kept quiet window (section 6.17). */
typedef struct cm2_array_quiet_token {
	uint64_t	 window;	/* the audit's serial, from 1 */
	uint64_t	 end_cycle;	/* the next cycle to issue at its end */
	uint64_t	 restores;	/* the array's restore count then */
} cm2_array_quiet_token_t;

/* What an audit found (section 6.17). */
typedef struct cm2_array_audit {
	bool			 quiet;	/* the conditions of 6.17 held */
	uint64_t		 first_cycle; /* the window's first bundle */
	uint32_t		 bundles; /* bundles issued in the window */
	const char		*refusal; /* static: the condition that
					     failed, or NULL when quiet */
	cm2_array_quiet_token_t	 token;	/* with quiet: the kept window */
} cm2_array_audit_t;

cm2_status_t	cm2_array_audit_begin(cm2_array_t *array,
		    cm2_error_t *error);
/* The first condition the open window has failed, or NULL. Pure. */
const char	*cm2_array_audit_refusal(const cm2_array_t *array);
cm2_status_t	cm2_array_audit_end(cm2_array_t *array,
		    cm2_array_audit_t *audit, cm2_error_t *error);
/* Whether the window a token names can still be repeated. Pure. */
bool		cm2_array_quiet_valid(const cm2_array_t *array,
		    const cm2_array_quiet_token_t *token);
/* Whether a copy of a kept window's bundle repeats it (6.17). Pure. */
bool		cm2_array_quiet_row_matches(const cm2_array_t *array,
		    const cm2_array_quiet_token_t *token, uint32_t slot,
		    uint32_t section, uint32_t lines);
cm2_status_t	cm2_array_quiet_repeat(cm2_array_t *array,
		    const cm2_array_quiet_token_t *token, uint64_t count,
		    const uint32_t (*lines)[CM2_ARRAY_PERIOD_MAX]
			[CM2_ARRAY_MAX_SECTIONS],
		    cm2_array_issued_t *issued, cm2_error_t *error);
/* Whether one section record is idle (section 6.15). Pure. */
bool		cm2_array_record_idle(const cm2_array_t *array,
		    const cm2_section_record_t *record);
cm2_status_t	cm2_array_observe(cm2_array_t *array, uint64_t cycle,
		    cm2_array_view_t *view, cm2_error_t *error);
cm2_status_t	cm2_array_sample(cm2_array_t *array,
		    const cm2_array_view_t *view, cm2_array_output_t output,
		    uint32_t section, uint16_t *value, cm2_error_t *error);
cm2_status_t	cm2_array_read(const cm2_array_view_t *view,
		    const cm2_array_item_t *item, uint64_t *value,
		    cm2_error_t *error);
cm2_status_t	cm2_array_read_observation(const cm2_array_view_t *view,
		    const cm2_array_item_t *item, uint64_t *value,
		    cm2_error_t *error);
cm2_status_t	cm2_array_restore(cm2_array_t *array,
		    const cm2_array_item_t *item, uint64_t value,
		    cm2_error_t *error);
cm2_status_t	cm2_array_restore_inference(cm2_array_t *array,
		    cm2_inference_t inference, uint64_t cycle,
		    cm2_error_t *error);
cm2_status_t	cm2_array_record_inference(cm2_array_t *array,
		    cm2_inference_t inference, cm2_error_t *error);
/* The machine's inference record, copied: the one way to read it. */
void		cm2_array_inferences(const cm2_array_t *array,
		    cm2_inference_record_t *record);
cm2_status_t	cm2_array_read_lights(const cm2_array_view_t *view,
		    uint32_t first, uint32_t count, cm2_light_reading_t *out,
		    cm2_error_t *error);
```

The contracts:

- **`cm2_array_create`.** Validates every parameter (ranges; the section
  division: equal sections of whole nodes, at most 16,384 processors
  each, and of whole 1,024-processor blocks when there are two or more
  sections; `first_chip` a multiple of 32, and `first_chip` plus the
  chip count at most 4,096; one kind per chip, the same in every chip,
  since design §9.4 reserves a mixed population; at most 64 shards and
  no more than the machine's 1,024-processor blocks; part states
  against hooks: a modeled part needs its hooks, the others must have
  none),
  charges the budget for rows, deviation store, bitmaps,
  the mark summary, planes, queue and sealed part in full (each queue
  entry with room for one decoded cycle per section), reserves the
  address space,
  starts the shard workers, and returns an array in the power-up state at
  cycle 0. Fails with `CM2_ERR_INVALID`, `CM2_ERR_BUDGET` or
  `CM2_ERR_NOMEM`, leaving nothing allocated and the budget unchanged.
  The machine creates its array with `first_chip` 0, so its chips have
  physical addresses from 0 across every section
  (`design-partitions.md` §5.1); other values serve the test machines of
  invariant I14. The caller owns the array; the array keeps pointers to the
  budget and the parts' state, which must outlive it, and holds the
  machine's inference record itself, in its sealed part, empty at
  creation (section 7.4).
- **`cm2_array_section_chips`.** Returns the chips per section, the
  processor count over 16 times the section count, which creation
  computes once and by which the array places chip c in section c
  divided by it. Pure. The machine hands it to the sequencer at
  creation, so the quarter tag's section bits come from the same value
  (`design-partitions.md` §5.4, invariant M8).
- **`cm2_array_issue`.** Reads the records of the sections in the bundle's
  mask `clocked`, decodes the cycle fields of each group of agreeing
  records once, reduces each section's chip select to its selection, takes
  the bundle's decode-time stop and computes its marks over every section's
  actions (sections 5.2, 7.3), and appends the bundle to the queue as the
  bundle of the next cycle. Its `idle` is true exactly when
  `cm2_array_record_idle()` finds the record of every clocked section
  idle. A full queue (4,096 bundles) is drained first.
  On a stopped array the bundle is discarded and `run` says
  `CM2_ARRAY_STOPPED`; the caller halts. Fails with `CM2_ERR_NOMEM` or
  `CM2_ERR_INTERNAL` from a drain, after which the array is
  `CM2_ARRAY_FAILED`; with `CM2_ERR_INVALID` on a failed array, which
  accepts nothing but `cm2_array_destroy`; and with `CM2_ERR_INVALID`,
  issuing nothing, for a bundle whose records are not canonical or that
  would take the cycle count to 2^63. A mask that is zero or names a
  section the machine lacks, or a `group` out of its canonical form
  (section 5.1), fails with `CM2_ERR_INVALID`, the array unchanged: no
  producer in cm2 issues one (`design-partitions.md` §5.5), but an
  embedder's bundle can, and it is invalid input (section 5.1).
- **`cm2_array_record_idle`.** The one idle test of section 6.15: true
  when every cycle the record decodes to has opcode NOP and no action it
  selects, the chips' or a part's, declares a stop, an error, a bus, a
  part use or an item it loads. It decodes the record's cycle fields as
  issue does and reads only the array's parameters and the parts'
  configuration, never dynamic state or chip select, so it is pure and
  may be called on a stopped or failed array. A record that is not
  canonical is a bug in the caller and stops through `cm2_fatal()`.
- **`cm2_array_repeat`.** Issues `count` copies of the period of `period`
  bundles `bundles[0]` to `bundles[period − 1]`, `period` from 1 to
  `CM2_ARRAY_PERIOD_MAX` (32), the longest loop idle or active skipping
  repeats (`design-sequencer.md` §6.9, §6.17); a period of 1 is the
  one-bundle repeat. A period whose bundles do not all have the same
  mask fails with
  `CM2_ERR_INTERNAL` and issues nothing: the sequencer repeats only
  periods of one mask (`design-partitions.md` §6.10), and the
  test-program parser refuses the others. A period with a mask or a
  `group` that `cm2_array_issue()` refuses fails as issue does, with
  `CM2_ERR_INVALID`, and issues nothing. A period is idle when every
  bundle of it is idle (section 6.15).
  For an idle period it drains the array before each bundle of the first
  four copies, whatever the fast paths; with `array-idle-skip` on, once
  the array is quiescent at the start of one of those copies, and only at
  the start of a copy, it executes that copy through the ordinary step,
  drained before each bundle, and advances the cycle count, and each
  clocked section's count of clocked bundles with its activity
  histogram, past the remaining copies in constant time; otherwise it
  issues the copies one by one and drains at the end. Either way the
  copies of an idle period have executed when the call returns, `run` is
  the state after them, and neither the cycles issued and executed nor
  any section's activity depends on the fast path. A period with an
  active bundle takes the one path of `cm2_array_issue()` whatever the
  fast paths: its
  copies are queued, `run` reports the stops already executed, and every
  cycle of the repeat can still be observed, so run-ahead and batching
  continue across it. A stop ends the call there, as stepping would. A
  count that would take the cycle count to 2^63, or a period with a
  record that is not canonical, fails with `CM2_ERR_INVALID` and issues
  nothing; a count that ends at 2^63 − 1 succeeds.
- **`cm2_array_pipeline_form`.** Fills `*form` from `values[e]`, the
  value of a section's PIPELINE item of entry e as the item table reads
  it (entries 0 to 2 the packed outputs, `CM2_ARRAY_PIPELINE_RDATA_ENTRY`
  the packed read-data register, `CM2_ARRAY_PIPELINE_CLOCKED_ENTRY` the
  count): `outputs[i]` is `values[(clocked + i) mod 3]` and `rdata` is
  `values[3]`. It is the one definition of a pipeline's order in time:
  the audit's comparison and the differential suite's check of audited
  windows both compute forms with it, so they cannot disagree, and the
  quiet repeat writes back the form it computes, `outputs[i]` into
  entry (n + i) mod 3 under the advanced count n (section 6.17). Pure;
  it reads only its arguments and accepts any values.
- **`cm2_array_audit_begin`.** Drains the queue, discards any kept
  window, closes any open window, opens one at the next cycle to issue
  and takes each section's pipeline form (section 6.17).
  Every bundle issued while the window is open takes the serial, unfused
  path. It fails as a drain fails, with
  `CM2_ERR_NOMEM` or `CM2_ERR_INTERNAL`, after which the array has
  failed, and with `CM2_ERR_INVALID` on a stopped or failed array,
  opening nothing.
- **`cm2_array_audit_refusal`.** The static name of the first condition
  the open window has failed among the bundles it has executed:
  `owner`, `changed: <kind>`, `stopped`, `trace-sink` or `too-long`;
  `no-window` when no window is open, as after a restore closed it; NULL
  while the window has failed none. The pipelines are compared only at
  the end, so `pipeline` never appears here. It executes nothing, reads
  one member and changes nothing.
- **`cm2_array_audit_end`.** Drains the queue, closes the open window
  and fills `*audit`: `quiet` when the conditions of section 6.17 held,
  `first_cycle` and `bundles` the window's, `refusal` naming the first
  condition that failed, one of those above or `pipeline`, and for a
  quiet window the `token` that names it. A quiet window is kept until
  the next `cm2_array_audit_begin()` or the quiet repeat that consumes
  it. It fails only as a drain fails, with `CM2_ERR_NOMEM` or
  `CM2_ERR_INTERNAL`, after which the array has failed and no window is
  kept.
- **`cm2_array_quiet_valid`.** True exactly when the window `token`
  names is still kept (the audit `token->window` is the last begun and
  its window quiet), the array runs, no trace sink is attached, the next
  cycle to issue is `token->end_cycle` and the array's restore count is
  `token->restores` (section 6.17). The restore count is advanced by
  every call of `cm2_array_restore()` that passes its item check, before
  it writes. It is pure.
- **`cm2_array_quiet_row_matches`.** The row match of section 6.17 for
  the kept window's bundle `slot` in `section`, with the MADDR lines
  `lines`: true when that copy executes as the window's bundle did. It
  is false when `token` is not valid, when `slot` is not below the
  window's count of bundles, when the window's bundle does not clock
  `section`, and when the rows differ. It is pure. A `lines` value above
  the twenty lines' width is a bug in the caller and stops through
  `cm2_fatal()`.
- **`cm2_array_quiet_repeat`.** Applies `count` copies of the kept
  window `token` names, copy i with `lines[i][j][s]` the MADDR lines of
  bundle j's record in section s (section 6.17). It requires a valid
  token, a `count` of at least 1, and a cycle count that stays below
  2^63; a call that breaks one is a bug in the caller and fails with
  `CM2_ERR_INTERNAL`, issuing nothing. With `array-quiet-repeat` on, it
  advances the cycle count by `count` times the window's length and
  each section's count, with its activity histogram, by `count` times
  the window's bundles that clock it, and writes each pipeline's form
  back under the advanced count
  (`cm2_array_pipeline_form()`), in constant time per section; with it
  off, it issues the copies, each under an audit, and fails with
  `CM2_ERR_INTERNAL` at the first copy whose audit is not quiet, after
  which the array is `CM2_ARRAY_FAILED`.
  `issued->run` is the state after the call and its marks are false.
  The call consumes the kept window.
- **`cm2_array_observe`.** Executes every queued bundle issued before
  `cycle` (`CM2_ARRAY_NOW`: all of them) and fills `*view`, a handle the
  caller owns, with the array as a microword executing in that cycle
  sees it. The array numbers the calls that issue, observe, restore or
  record, every attachment and every detach call of a trace sink, and
  every bundle it executes; a view carries the number of the observe
  that filled it, and `cm2_array_sample()` and `cm2_array_read()`
  refuse a view whose number is not the array's latest with
  `CM2_ERR_INVALID`.
  A view is therefore valid until the next such call or executed bundle,
  including a call refused after draining the queue, such as a restore
  refused at a stop its drain reached. A copy kept from an earlier
  observe stays stale even when the caller fills the same storage again.
  Nothing is allocated per view (section 10.4). `cycle` must lie between
  the next bundle to execute and the next bundle to issue: the view of
  an earlier cycle no longer exists, and one of a later cycle would
  depend on bundles not yet issued, so either fails with
  `CM2_ERR_INVALID`. This is design §4.2's one draining accessor: every
  other read of the array's state takes a view, or, as
  `cm2_array_inferences()` does, refuses unless nothing is queued.
- **`cm2_array_sample`.** A microword's sample of one sense output of one
  section in the view's cycle (section 6.10), located in the section's
  pipeline by its count of clocked bundles (section 5.6), or, with
  `CM2_ARRAY_OUTPUT_HALT`, the halt sample of section 6.10; a section
  beyond the machine's fails with `CM2_ERR_INVALID`. It records the
  inferences the value rests on in the machine's record. In strict mode
  an exercised inference stops the array: the stop record names the
  inference and the cycle, and the view's run state reads
  `CM2_ARRAY_STOPPED`. A sample on a view whose array an earlier sample
  of the same observe stopped still returns its value and `CM2_OK`; in
  strict mode its own inferences would stop the array too, so it records
  nothing, and the first stop record and the run state stand. A caller
  that takes several samples of one observe, such as the halt samples of
  one stop transition, therefore takes all of them, and the stop the
  array reports is the first's. The sequencer takes its samples, its error
  samples and halt samples among them (`design-sequencer.md` §6.14),
  only through this function.
- **`cm2_array_read`.** Inspection through a current view: any element an
  item names, the stop record or a sense value; nothing is recorded.
  Every index is checked against the machine's sizes; an index out of
  range or a stale view fails with `CM2_ERR_INVALID`. An observation-only
  field fails the same way, naming the field, so no holder of a view, the
  sequencer and the FEBI among them, can read a front-panel light.
- **`cm2_array_read_observation`.** As `cm2_array_read()`, and it serves
  observation-only fields too. It, `cm2_array_read_lights()` and
  `cm2_array_trace_attach()`, whose sink receives every canonical
  element, the observation-only ones included (section 7.8), are
  *restricted functions*: the build's import check lets only the objects
  its table names reference them, which are the inspection functions,
  the snapshot writer, the test-program runner and the trace renderer
  (design D24; `design-panel.md` P1).
- **`cm2_array_restore`.** Drains the queue and writes one element
  through the one function that writes it in execution: memory through
  the write funnel of section 5.5, a RUG field through the RUG map's
  write function (section 5.4), a plane with its padding masked, a
  pipeline entry in the canonical form that recording a bundle's
  outputs produces (section 5.6); the one exception is a section's
  count of clocked bundles, which it sets directly, since the function
  that advances the count in execution, `section_clocked()`, also
  counts activity, and a restore counts none. Restore accepts every
  value in canonical form on which the model's behavior is defined,
  whether or not a run from power-up
  reaches it, and those functions' own checks refuse the rest, so
  restore and execution cannot disagree about an element. They refuse a
  value with bits beyond the element's width, nonzero padding, or a
  pipeline entry out of canonical form; pin-test-p = 1, which the RUG
  write function refuses as it raises the stop `pin-test`, since no
  source describes the mode and the model has no behavior for it; a
  cycle count of 2^63 or more, the bound `cm2_array_repeat()` keeps; a
  section's count of clocked bundles above the cycle count, and a cycle
  count below any section's count, since a section is clocked at most
  once per bundle (section 5.6); a section's count of clocked bundles
  below the count it holds, on a machine that models a part with a
  settle hook, since such a part keeps time by that count and settles
  only forward (section 7.8), so a count taken back would leave its
  settled state ahead of its clock; and every restore while the array
  is stopped. A fresh machine, whose counts are 0, never meets the
  rule. A chip's serial number
  follows from its configured kind (section 5.10) and is read-only, as
  are the path counters of section 9.3. A refusal fails with
  `CM2_ERR_INVALID` naming the element and the reason, and restores
  nothing; the drain before it may have executed queued bundles.
  Restoring an element changes that element alone and sets no written
  bit (section 6.4), so restores commute but for the one pair whose
  acceptance depends on each other: a fresh machine takes a state whole
  when the cycle count comes before the counts of clocked bundles it
  bounds, as in the canonical walk's order (section 7.8). Test-program
  `init` statements and snapshot restore use it. A restore that passes
  its item check advances the array's restore count and closes an open
  audit window before it writes, so no installer reports its change as
  a bundle's and no quiet window's token survives it (section 6.17).
- **`cm2_array_restore_inference`.** Drains the queue and restores one
  entry of the machine's inference record through
  `cm2_inference_exercise()`, which keeps the earlier of two cycles; it
  records no use and makes no strict-mode stop. The record is restored
  through the array, not written directly, so that a trace sink sees it.
  It refuses, with `CM2_ERR_INVALID` and changing nothing, an inference
  outside the registry and a cycle of 2^63 or more. Unlike
  `cm2_array_restore()`, it accepts a stopped array, where nothing is
  queued, and changes neither the stop record nor the run state: the
  record is not part of the state a stop freezes, and a trace replays an
  entry recorded after its stop this way (section 5.9). Test-program
  `init inference` statements use it.
- **`cm2_array_record_inference`.** Records one exercised inference for
  work outside the array's steps: the FEBI's readings, the sequencer
  provenance a host access uses, and end-of-run metadata
  (`design-febi.md` §16.1; `design-sequencer.md` §6.13):
  - it drains the queue first, as `cm2_array_restore_inference()` does,
    then writes the entry at the next cycle to issue through
    `cm2_inference_exercise()`, which keeps the earlier cycle, and
    passes it to an attached trace sink, so the entry follows every
    bundle issued before it, in the record and in a trace, as in
    lockstep (invariant I16);
  - it never stops and never advances the cycle count; its caller
    checks the strict switch before the action that rests on the entry;
  - every caller holds the sequencer's bound that no bundle that can
    stop is queued when it calls (`design-sequencer.md` §6.14), so a
    stop the drain meets fails the array with `CM2_ERR_INTERNAL`;
  - like a restore, it makes every view stale, whether or not its drain
    executed anything, so a view's validity never depends on what was
    queued;
  - it is allowed on a stopped array, where nothing is queued, while the
    machine's record is open, and changes neither the stop record nor
    the run state.

  It fails, in this order: on a failed array with `CM2_ERR_INVALID`, as
  every call does; for an inference outside the registry with
  `CM2_ERR_INVALID`, changing nothing; as its drain fails, with
  `CM2_ERR_NOMEM` or `CM2_ERR_INTERNAL` and the array failed.
- **`cm2_array_inferences`.** Copies the machine's inference record, which
  the array owns, into `*record`, and is the one way to read it: the
  record lives in the array's sealed part, which no file but `array.c`
  can reach, and no pointer to it leaves the array, so no reader can
  hold one across a later issue (section 7.4). It requires an array
  that is running or stopped with no bundle queued
  (`cm2_array_has_queued()` false), as after `cm2_array_observe()` at
  `CM2_ARRAY_NOW`, a recording, a restore, a detach, or a stop, which
  discards what was queued. A call with a
  bundle queued, or on a failed array, is a bug in the caller and stops
  through `cm2_fatal()`, naming the queued count or the failure. It
  executes nothing, takes constant time, and leaves views valid.
- **`cm2_array_read_lights`.** Reads a run of front-panel lights through
  a current view, each light's lit cycles and latch at the view's cycle;
  nothing is recorded; a restricted function, as above. A stale view or
  a range beyond the array's chips fails with `CM2_ERR_INVALID` and
  fills nothing. It exists beside `cm2_array_read()` because a frame of
  the front-panel view reads every light (`design-panel.md` §6.2, §7.1).

`cm2_array_item_t` names an element by its kind and field, with the
indices its kind uses; a pipeline item's `entry` is 0 to 2 for
`recent[entry]`, 3 for the read-data register and 4 for the count of
clocked bundles (section 5.6). The kinds and their fields are closed
enumerations that index tables of names, indices and widths, which
`cm2_array_read()`, `cm2_array_restore()`, `array_step_read()`, the
test-program parser and the trace renderer share (section 5.8); the
written bits are a kind whose fields name the items they cover (section
6.4). The front-panel lights' fields, `light-latch` and
`light-lit-before` of `CM2_ARRAY_ITEM_CHIP` and `light-latched-at` of
`CM2_ARRAY_ITEM_SECTION`, are observation-only (design §1.2), a class
the item table records as a flag beside `canonical` and `read_only`:
`array_step_read()` and `cm2_array_read()` refuse them to every caller,
and only `cm2_array_read_observation()` serves them (`design-panel.md`
§5.1, P1). Values are `uint64_t` wherever an item crosses an interface,
so the widest element, the 64-bit cycle count, crosses each like any
other, and each field's width in the table bounds what restore accepts.
The `canonical` flag alone decides what is canonical state, and the walk
of section 7.8 derives its elements from it: the cycle count is
canonical, and the path counters are not.

**Trace sinks** attach and detach through two calls:

```c
cm2_status_t	cm2_array_trace_attach(cm2_array_t *array,
		    const cm2_array_trace_sink_t *sink, cm2_error_t *error);
cm2_status_t	cm2_array_trace_detach(cm2_array_t *array,
		    cm2_error_t *error);
```

On attaching, a sink receives the array's state as restore records, one for
each element of the canonical state of section 7.8 that differs from its
power-up value, in the order of the traversal of section 7.8, then the
machine's inference record, read after the drain, one entry with its
first cycle at a time. It
then receives, per executed bundle, its cycle, its mask, its groups and
its section records; the skipped copies of a repeat as one `repeat`
record with its period (an audit is never quiet while a sink is
attached, so no quiet repeat passes a sink by); each sample with its
value; the stop, with the
stopping bundle's mask, groups and records, or none for a stop at a
sample; when asked, the sense outputs after each bundle, read without
recording anything; and every restore made
while it is attached, of an element or of the inference record, and every
entry `cm2_array_record_inference()` writes, at its place among the
bundles, since the recorder drains before it writes. What a sink
receives is a function of the bundles issued and the
samples their words need, the same with run-ahead on and off: the
sequencer samples a section's error lines only when one of the section's
last three bundles asserted a line, never because a mark is set, and looks
for such a line through `cm2_array_read()`, which a sink does not receive
(`design-sequencer.md` §6.14, S5).

The sink changes only where the queue is empty, so that every bundle
executes under the sink that was attached when it was issued, as in
lockstep (invariant I17). Attaching drains the queue before it installs
the sink, so the bundles issued before the attachment execute untraced,
as lockstep executed them before it. An array takes one sink at a time:
attaching while a sink is attached fails with `CM2_ERR_INVALID` before
anything executes. `cm2_array_trace_detach()` ends the attachment at
the same kind of boundary:

- it executes the queued bundles with the sink still attached, through
  the first stop or failure, after which the rest are discarded as in
  lockstep, so the sink receives each bundle that executes before the
  detach, and then removes the sink, whatever the drain returned;
- it returns `CM2_OK`, also when the drain meets a modeled stop, which
  the sink then receives as its last record;
- it returns the drain's failure, `CM2_ERR_NOMEM` or
  `CM2_ERR_INTERNAL`, after which the array is failed and the trace ends
  where it failed;
- on an array that had failed before the call, whose failure discarded
  the queue, it removes the sink with nothing drained and returns
  `CM2_ERR_INVALID`, as every call on a failed array does;
- it drains in the same way with no sink attached, so what it leaves
  does not depend on whether a sink was there, and for the same reason
  every call makes every view stale.

No hook of the sink is called once it returns, so the caller may then
release the sink's state. `cm2_array_destroy()` with a sink attached
detaches it first in the same way and ignores the status, so a trace
whose sink was never detached still holds every bundle that executes
before the destroy, through the first stop or failure; a sink's state must therefore last until its attachment
ends, at the detach or the destroy. A caller that needs to know whether
the end of its trace failed detaches before it destroys.

A sink that wants per-bundle records
makes every bundle take the serial, unfused path (section 6.13), so a
trace shows exactly the bundles the reference semantics executed. A sink
attaches only to a running array: on a stopped one
`cm2_array_trace_attach()` fails with `CM2_ERR_INVALID` and the sink
receives nothing, because the trace would start after the stop, could not
show it, and would not replay to the same end (section 5.9). A sink may
supply an accept hook, which attaching calls after draining the queue
and checking that the array runs, and before the begin hook; the hook
may read the array but not act on it. When it refuses the array, it
sets the error, attaching fails with its status and the sink receives
nothing. The text trace's hook refuses an array its replay machine
would not reproduce (section 5.9). The array owns
the machine's inference record, so every entry reaches it through the
array, and a sink sees each one: through the bundles and samples that
write it, which the replay executes again, or through the `inference`
hook, for the entries `cm2_array_record_inference()` and
`cm2_array_restore_inference()` write. The record a replay ends with is
therefore the original's. An entry
`cm2_array_record_inference()` writes after a stop, while the record is
open, follows the stop record in the trace; a replay applies it to the
record without resuming the array, so the replay ends with the original
stop and the same record (`design-febi.md` §16.1).

### 7.2 Parts

A part is a component of the array side with its own model: the router
(`design-router.md`), the cube wires, on which NEWS travels (same),
SPRINT and the FPUs (`design-sprint-fpu.md`, `design-fpu.md`), the
matrix board, the
direct CM read and write path, and the I/O system. Their enumeration is
closed; adding a part
adds an entry, a row of `bundle_fields.c` for every bundle field it
owns and its name among the readers of every other field it reads, its
slot in `array_part_cycles_t`, and its hooks:

```c
typedef enum cm2_array_part {
	CM2_ARRAY_PART_ROUTER,		/* the router */
	CM2_ARRAY_PART_CUBE_WIRES,
	CM2_ARRAY_PART_SPRINT,		/* SPRINT and its node's FPU */
	CM2_ARRAY_PART_MATRIX_BOARD,	/* the processor boards' registers */
	CM2_ARRAY_PART_DIRECT_PATH,	/* CM-RW */
	CM2_ARRAY_PART_IO,
	CM2_ARRAY_PART_COUNT
} cm2_array_part_t;
```

The front-panel lights are not a part either: like the chips and the
memory port, they are built into the array side, with the owner kind
`BUNDLE_OWNER_LIGHTS` of LATCH-LED in `bundle_fields.c`, no part state
and no hooks a caller supplies, so `cm2_array_params_t` does not name
them and a zeroed one stays valid. Their action declares that it loads
their items and nothing else. They have no drive, rows or resolve hook,
so a strobe keeps no bundle off the one-pass step (section 6.12). The
step driver runs
their receive after every range's receives, on both of the packed
engine's steps (section 6.1), and their receive and commit only on
ranges whose cycle includes the action; their state is observation-only
and lives in the item tables (`design-panel.md` §5.1, §6.1, §7.1).

**States.** An absent part is one the machine does not have; the array
behaves as the hardware does without it: its bundle fields act on
nothing, it drives no lane, and a write enable it would have satisfied
finds no driver (`floating-write`). An unmodeled part is present but has
no model in this build. Which actions need a part is not a list: every
action that involves a part says so in its decode-table entry, with the
part and its use (section 5.2), from the bracketed marks of section 6.3's
table and the parts' own decodes. With the part unmodeled, issue applies
one rule to every such action, in each section's cycle and select entry
(section 5.2):

- an *internal* action, which changes only the part's own state, is
  skipped: nothing can observe the state it would have changed except a
  later observable action, which stops;
- an *observable* action, which reads the part's state into the chips or
  lets the part drive a bus, stops with `part-unmodeled`, naming the part
  and the action; where the action applies only to chips in a certain
  state (B from the route bus under BSEL where WDS is 19), it declares the
  stop and the receive raises it if any chip is in that state.

Which parts a build models is a property of the build, not of the
machine: the router, the cube wires and SPRINT are unmodeled in a build
without their models; the direct path is unmodeled in every build; and
the matrix board has the bounded model below. SPRINT is present in every
configuration (design §9.4) and absent on the engine-test machines of
section 5.8 unless their machine line names it. The FPUs are not a part:
SPRINT models each node's FPU and owns the FPU fields, which act on
nothing with `fpu none` (`design-sprint-fpu.md` §3.1). The I/O system is
modeled in every machine built from a configuration, with no board or
one framebuffer (decision D33), and absent on the engine-test machines
of section 5.8 unless their machine line names `io`. Every machine has
a router, cube wires, a matrix board and a direct path, so
`cm2_array_create()` refuses any of them absent with `CM2_ERR_INVALID`,
and it refuses the I/O system unmodeled with `CM2_ERR_UNSUPPORTED`,
since every build has its model; the one function that states this
rule, `array_check_part_state()`, also serves the test-program parser
(section 5.8).

**Hooks.** A modeled part supplies:

```c
/* The array's side of one step, as a part sees it (section 6.1). */
typedef struct array_step array_step_t;

/* A run of whole 1,024-processor blocks: one section's or one shard's. */
typedef struct array_range {
	uint32_t	first_block;
	uint32_t	end_block;		/* one past the last */
} array_range_t;

/* Whether a part's model reaches beyond its range's section (6.1). */
typedef enum cm2_array_part_reach {
	CM2_ARRAY_REACH_OWN_SECTION,	/* its range's section only */
	CM2_ARRAY_REACH_ANY_RECORDS	/* joins sections, whatever records */
} cm2_array_part_reach_t;

/* What issue knows of one clocked section for a part's issue hook (7.3). */
typedef struct array_issue_facts {
	/*
	 * The chips' memory-check test for the section's cycle: lanes a
	 * reader loads may fail their check, at the cycle's row, or at
	 * every row for a node_rows action.
	 */
	bool	lanes_may_fail_check;
	/* A queued bundle has an action of this part that declares arms. */
	bool	queued_arming;
} array_issue_facts_t;

typedef struct cm2_array_part_ops {
	cm2_array_part_reach_t	reach;
	/*
	 * The bytes of part_config the array copies when it is created, the
	 * part's frozen configuration, which its decode reads; plain data,
	 * without pointers. 0: the decode reads none and receives NULL.
	 */
	size_t	config_size;
	/*
	 * Decode the cycle fields of one group of agreeing sections into the
	 * part's slot: whether it acts, its decoded fields, and the action
	 * declaring what it can do. Reads only the frozen configuration,
	 * never the part's dynamic state; chip select is not among the
	 * fields, MADDR is 0 (section 6.18), and every field bundle_fields.c
	 * does not list for the part is zero.
	 */
	void	(*decode)(const void *config,
		    const cm2_cycle_fields_t *fields,
		    array_part_cycle_t *slot);
	/*
	 * At issue, per clocked section where the part acts: the subset of
	 * the action's declared errors the section can raise, from the
	 * part's committed state and facts. Changes nothing. NULL keeps
	 * every declared error.
	 */
	uint8_t	(*issue)(const void *self, const array_part_cycle_t *slot,
		    uint32_t section, const array_issue_facts_t *facts);
	/*
	 * For a node_rows action, on the serial path before the drives:
	 * rows[j] is the row of node j of range, counted from the range's
	 * first node, through memory_row_index(), from the part's state
	 * before the step, which the array has settled.
	 */
	void	(*rows)(const void *self, array_step_t *step,
		    array_range_t range, uint32_t *rows);
	/* Drive one bus for the chips in range, into the part's own slot. */
	void	(*drive)(const void *self, const array_step_t *step,
		    array_bus_t bus, array_range_t range,
		    array_part_drive_t *mine);
	/* Compute next state for range; raise and record through step. */
	void	(*receive)(void *self, array_step_t *step,
		    array_range_t range);
	void	(*commit)(void *self, array_range_t range);
	void	(*discard)(void *self);		/* after a stop */
	bool	(*idle)(const void *self);	/* section 6.15 */
	/*
	 * Resolve the cube pins of every chip from the chips' drive slot,
	 * once per latching bundle, after every drive and before any
	 * receive (the cube-wire part; design-router.md section 6.1).
	 */
	void	(*resolve)(const void *self, const array_step_t *step,
		    const array_part_drive_t *chips, array_cube_pins_t *out);
	/*
	 * A value the chips read from the part, for chip: a function of the
	 * part's state before the step, its section's router-pending field
	 * and decoded cycle, and the chip's state before the step.
	 * Node-local; reached only through array_step_part_value(), which
	 * fails the array on an argument out of range, a call in the wrong
	 * phase or a read the calling action does not declare.
	 */
	uint16_t (*value)(const void *self, const array_step_t *step,
		    array_part_value_t what, uint32_t chip, uint32_t arg);
	/*
	 * Between bundles: bring the part's representation to its canonical
	 * state, clocks[s] being section s's count of clocked bundles, for
	 * every section of the machine. Changes no canonical value, records
	 * nothing, raises nothing, allocates nothing; a second call with
	 * the same clocks does nothing. Called only by array_part_settled()
	 * (section 7.8). NULL for a part whose representation is canonical
	 * after every commit.
	 */
	void	(*settle)(void *self, const uint64_t *clocks);
	/*
	 * A part whose state a schema declares: its generated functions.
	 * encode, digest and differs read a part array_part_settled() has
	 * settled. restore runs on the fresh machine's part after the
	 * array's own elements, with clocks as for settle, from the
	 * restored counts, for the relations that bound the part's time.
	 */
	void	(*encode)(const void *self, const cm2_schema_writer_t *out);
	void	(*digest)(const void *self, const cm2_schema_writer_t *out);
	bool	(*differs)(const void *self, const void *other, uint32_t set,
		    cm2_schema_difference_t *difference);
	cm2_status_t (*restore)(void *self, const uint64_t *clocks,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
	/* The generated layout lines of the part's root owner. */
	void	(*layout)(const cm2_schema_writer_t *out);
	/* The generated bound of the part's saved form for its context. */
	size_t	(*max_bytes)(const void *self);
} cm2_array_part_ops_t;

/*
 * What a hook reads of the array, through step. The first two give the
 * range's own section and serve every part, and the third the executing
 * bundle's cycle. The others take a chip or a section and check it
 * against the caller's reach, each through one validator (below).
 */
const array_cycle_t	*array_step_cycle(const array_step_t *step);
const array_selection_t	*array_step_selection(const array_step_t *step);
uint64_t		 array_step_bundle_cycle(const array_step_t *step);
const array_cycle_t	*array_step_chip_cycle(const array_step_t *step,
			    uint32_t chip);
uint64_t		 array_step_read(const array_step_t *step,
			    const cm2_array_item_t *item);
/*
 * A chip's resolved memory lanes, data in bits 15:0 and check in 21:16,
 * once they resolve; to a part p, only where array_part_reads_lanes()
 * holds for it. These lanes and their bulk form below are the only
 * resolved buses a part reads: array_step_cube_pins() serves the chips
 * alone.
 */
uint32_t		 array_step_lanes(const array_step_t *step,
			    uint32_t chip);
bool			 array_step_clocks_chip(const array_step_t *step,
			    uint32_t chip);
/*
 * The bundles that clocked the range's section before this one: the
 * bundle's clock in that section, the part's time (section 5.6).
 */
uint64_t		 array_step_section_clock(const array_step_t *step);
/*
 * The bulk form of array_step_lanes() for a node-local part. For node
 * n, the j-th of range: words[j] holds the resolved data lanes of chips
 * 2n (bits 15:0) and 2n + 1 (bits 31:16), and syndromes[2j + h] the
 * resolved check lanes of chip 2n + h XOR E of its resolved data lanes,
 * whoever drove them.
 */
void			 array_step_node_words(const array_step_t *step,
			    array_range_t range, uint32_t *words,
			    uint8_t *syndromes);

/*
 * The chips' one way to read a part's value (design-router.md section
 * 7.1): calls the part's value hook for chip, a chip of the caller's
 * range, through action, the chips' action the value is read under;
 * with the part unmodeled it raises part-unmodeled on the chip through
 * action and returns 0, with the part absent it returns 0, and it fails
 * the array when action does not declare the part in its value_parts.
 * While the hook runs the part reaches what action's node locality
 * allows. A value read calls none of the part's other hooks.
 */
uint16_t		 array_step_part_value(array_step_t *step,
			    const array_action_t *action,
			    cm2_array_part_t part, array_part_value_t what,
			    uint32_t chip, uint32_t arg);
/* The range's section's router-pending field before the step. */
uint8_t			 array_step_router_pending(const array_step_t *step);
/* Whether RUG register reg, below 32, is the router's by the RUG map. */
bool			 array_rug_is_router(uint32_t reg);
/* The chips' engine: chip's entry of the resolved cube pins. */
array_cube_pins_t	 array_step_cube_pins(array_step_t *step,
			    uint32_t chip);
```

`array_part_value_t` names the values a part gives the chips (flag 6,
the route bus, a router register, the wire output, the router output,
the message-present term, and the I/O system's I/O line for a chip,
`ARRAY_VALUE_IO_LINE`) and `array_cube_pins_t` what one chip's cube
pins carry in a latching bundle; `design-router.md` §§5.1, 7.1 define
both, and `design-framebuffer.md` §§5.3, 7.2 the I/O line's value.
`array_step_read()` refuses section items to a node-local caller,
since on the parallel path the stored value is not the
bundle's, so the pending field has its own reader, which serves the
bundle's value on every path. `array_step_cube_pins()` serves the chips'
engine alone, as the data lanes do; no part calls it.

Every step function that takes an index, these, the chips' own (the data
lanes before the check lanes resolve, the error pin and codes) and the
raise and record functions, goes through one of three validators: for a
chip, for a section, and, for `array_step_read()` alone, for the whole
machine. Each checks bounds first, so no index outside the machine,
`CM2_ARRAY_NO_CHIP` among them, reaches an array an accessor indexes;
`array_raise()` and `array_record()` take `CM2_ARRAY_NO_CHIP` as "no
chip" before they validate, and `array_raise_error()`, whose error
always belongs to a chip, refuses it. Then each applies one set of reach
rules. To read, the step driver reaches everything; the chips reach
their range's section; a part of reach `CM2_ARRAY_REACH_OWN_SECTION`
reaches its range's section, and a part whose action in the cycle is
node-local reaches only the chips of its range, since a word beyond them
may belong to another range's step on a parallel path. To act on a chip,
by a stop, an error, an inference or the error pin, every caller stays
in its step's section, and a node-local part in its range. A section the
bundle does not clock does not step: its state before the step reads as
it stands through `array_step_read()`, but it has no decoded cycle and
resolves no bus. The validators therefore take a third use, reading what
the step decodes or resolves (`array_step_chip_cycle()`,
`array_step_lanes()`, `array_step_node_words()`, which checks each chip
of its range, and the chips' data lanes), and
that use refuses a chip or section outside the bundle's clocked mask,
failing the array with `CM2_ERR_INTERNAL`; a part whose reach joins
sections asks `array_step_clocks_chip()` first. A part therefore never
reads what a fast path left in an unclocked section's slots, and no
accessor carries a rule of its own.
`array_step_error_codes()` follows the same rule: it reads the error
codes the step itself has raised, which are complete only for the
section being received. A refused index fails the array with
`CM2_ERR_INTERNAL`, naming the caller and what it asked for. Each
accessor then checks its phase: a bus is read only after it resolves.
The validators guard the step functions. A part's drive slot, an
`array_part_drive_t` with an entry for every chip of the machine, is
indexed by the part itself, under `part.h`'s contract that a drive hook
writes only the entries of the chips in its range.

The lanes have one gate. Three accessors serve resolved lanes:
`array_step_lanes()` and `array_step_node_words()` in `part.h`, and
`array_step_data_lanes()` in `array_impl.h`, which serves the data
lanes before the check lanes resolve, for a ROUTE's check drive. All
three call one validator first, which passes the chips and the step
driver, and a part p only where `array_part_reads_lanes(cycle, p)`
holds (section 5.2): p's slot acts and its action declares a memory
read. Every other caller, the lights' receive among them, is refused.
The one-pass admission calls the same function, and takes a bundle in
which it passes some part only where no clocked section drives or
writes a memory lane; the one pass then fills every clocked section's
lanes with the stored word before the first receive, through the
function the step bus by bus fills them with, so the three accessors
serve on both steps (section 6.12, invariant I20). A
value hook is gated as its
part, since `array_step_part_value()` sets the caller to the part
before it calls the hook. A part therefore reads the lanes only in a
cycle its declaration says it does, and the step driver's records
follow the same declaration. No accessor serves a part the instruction
bus or the global lines; the step driver alone reads them, into the
sense pipelines. `array_step_read()` serves a step caller only items of
the canonical state, by the `canonical` flag of the item's field, so
no step reads a path counter, such as `chips-alone-bundles`, whose
value depends on which step ran. It also refuses a part the written
bits and the sense pipelines, which only the step driver keeps.

The contract:

- `decode` sees the part's configuration, the static description it was
  created with, and the cycle fields of one group of agreeing sections
  that `bundle_fields.c` lists for the part, as owner or reader, every
  other field zero; it runs once for each decoded cycle (section 5.2),
  and chip select never reaches it. A field the part reads without being
  listed for it therefore reads as idle, and the part's own tests fail
  until the list names it, which is what lets the step driver record the
  provenance's inferences for the part (section 5.2). It fills the
  part's decoded fields and one `array_action_t`: the stops and error
  codes the part can raise in the cycle, the buses it drives always and
  in some states, whether the chips read lanes it drives, the items it
  reads, memory among them, which decides whether it may read the
  resolved lanes, and whether its action stays within each node. A part
  whose action declares no bus and no per-node rows keeps no bundle off
  the one-pass step but one in which it declares a memory read and some
  clocked section drives or writes a memory lane (section 6.12). The
  action declares a use, internal at least, and declares `reads_instr`
  only for a part that `bundle_fields.c` lists as a reader of `instr`;
  decode checks both of every acting part slot, as it checks
  `node_rows` and `settle_only`. An acting part therefore never leaves
  a record idle (section 6.15), and a declared INSTR read belongs to a
  part whose decode sees INSTR. The marks are derived from it (section
  7.3), so it must declare everything the part's other hooks can do in
  the cycle. A part that acts on a section's selection, as the
  matrix board does, is involved through the select entry of that
  section instead (section 5.2). The part members say what else the
  array does for the action: `ecc_check_lanes`, the resolver drives the
  check lanes the action declares with E of the resolved data lanes;
  `node_rows`, memory is reached at the rows the part's rows hook gives,
  not at the cycle's row; `arms`, the action may change what the part's
  issue hook reads; `late_global`, the action may assert the late global
  line through `array_part_late_global()` (section 6.1); `reads_instr`,
  the action's work takes a value from INSTR, which the bus-read rule
  reads (section 5.2); `settle_only`,
  the slot acts only so the part's hooks run and it settles, as an eager
  reference path does: the action declares nothing but an internal use,
  no bus read and no INSTR read among the rest, which decode checks, and
  the part takes part in the cycle without consuming any of its bundle
  fields, so the provenance recorders do not count it (taking part never
  implies using a field). A decode may read the fast-path set its copy
  of the configuration carries (decision D35), and a fast path may
  change the decode in one way only: it may add or remove a
  `settle_only` slot. A slot that acts other than by settling, its
  action and the fields it consumes are the same under every fast-path
  set, so `field_parts`, and the activity histogram that counts it, are
  equal with every fast path on and off (section 9.3; decision D37).
  SPRINT's decode reads `sprint-lazy`, which, off, adds a settle-only
  slot to every bundle (`design-sprint-fpu.md` §6.8). The decode test
  of section 11.2 checks the rule for every part.
- `issue`, when supplied, runs in `cm2_array_issue()` once per clocked
  section where the part acts, after decode, with the part's committed
  state and the section's `array_issue_facts_t`, and returns the declared
  errors the section can raise; the error mark is derived from what it
  returns (section 7.3). It changes nothing, so a bundle discarded after
  a stop leaves no trace of its issue. A part that raises its part code
  in a bundle whose error mark is clear fails the array through the mark
  check of section 7.3, always on, which is how a hook that narrows too
  far shows.
- `rows` runs for a `node_rows` action on the serial path, before the
  drives (section 6.1), and is the only source of the action's rows. It
  reads the part's state before the step, which the array has settled
  through `array_part_settled()` before the step began, and it is called
  for no other purpose: `array_step_node_row()` serves it alone.
- The memory port takes one address per node in a cycle, so a
  `node_rows` action shares no cycle with another action that loads
  from memory or drives the memory lanes, of the chips or of another
  part, which would reach the cycle's row. The decode stops such a pair
  as `part-unmodeled`, naming the `node_rows` action. The chips' write
  entry is not such an action: the write funnel stores the resolved
  lanes at the part's rows. Two parts declaring `node_rows` in one cycle
  that reach memory are such a pair, and a step that finds two parts'
  rows in a cycle anyway fails the array (section 6.1).
- `drive` runs once per bus, in the order of section 6.1, for every part
  whose declaration in the range's section says it may drive that bus,
  on ranges inside one section (section 6.1). It reads the part's state
  before the step and, through the accessors above, the decoded cycle and
  selection of the range's section, the chip state its sources say it
  reads and the buses resolved before this one, and it writes only
  `mine`. `resolve()` reads every slot and checks each against the
  declaration (section 6.1), so a part cannot change a bus behind the
  resolver's back. A part drives a section's instruction bus whole or
  not at all: the bus carries one word, and a partial drive fails the
  array with `CM2_ERR_INTERNAL`. The router has no drive hook: the
  chips drive every lane and pin it supplies a value for
  (`design-router.md` §7.2).
- `resolve`, the cube-wire part's alone, runs once per latching bundle
  over every chip, after every drive and before any receive. It reads
  only the chips' drive slot, the bundle's clocked mask and partition
  groups and the machine's sizes, and writes one entry per chip, which
  the chips' receive reads through `array_step_cube_pins()`. It runs
  once, so the order in which sections drove cannot matter
  (`design-router.md` §§6.1, 7.3).
- `value` gives the chips a value the part holds, through
  `array_step_part_value()` only: a function of the part's state before
  the step, its section's router-pending field, its section's decoded
  cycle, a fact of the bundle that `array_step_cycle()` gives, and the
  chip's state before the step, so a read changes nothing and needs no
  receive. An
  argument out of range, a call in the wrong phase or an undeclared use
  fails the array with `CM2_ERR_INTERNAL` through `array_fail()`; the
  chips' tables select `what` and the RUG map selects a register, so no
  guest value reaches the hook unchecked (`design-router.md` §7.1).
- `settle` serves a part that keeps work in flight lazily, as SPRINT
  does (`design-sprint-fpu.md` §6.8): its representation may lag its
  canonical state, the state settled to every section's count of
  clocked bundles, after bundles the part did not act in and after
  idle copies skipped in constant time (section 6.15). Only
  `array_part_settled()` calls it, between bundles, so every reader of a
  part's state between bundles sees the canonical state (section 7.8).
- `encode`, `differs` and `restore` serve a part whose state a state
  schema declares (decision D27): each is a call of the schema's
  generated function with the part's context (section 7.8;
  `design-router.md` §7.5). The state digest hashes what `encode`
  writes, so a part has no digest of its own and no transient field
  reaches the digest. The first two read the part only after
  `array_part_settled()` has settled it, so they take it as `const`;
  `restore` writes a fresh part and receives the restored counts of
  clocked bundles, which the part's relations bound its clocks by.
- `receive` computes the part's next state for the blocks in `range`
  from its state before the step and, where its action declares a
  memory read, the resolved lanes, keeps it apart from its current state
  until `commit`, and raises stops and errors and records inferences
  only through `step` (section 6.1). It runs before the chips' receive
  of the same range, on both of the packed engine's steps and on every
  path, so the chip state and memory it reads through the accessors are
  the state before the step, also where the parallel path writes in
  place (invariant I2).
  Errors a part raises (router message parity; SPRINT's error output,
  with the part code of section 6.7) reach the sense pipelines through
  the same per-half error lines.
- `commit` makes the next state of `range` current; `discard` drops every
  next state of the step. On the serial path the ranges are the
  sections; on the parallel path each shard calls the hooks for its own
  blocks, a section at a time, only in cycles where the part declared its
  action node-local, and the part must then touch only the state of the
  nodes in `range`. It reaches the array's state only through
  `array_step_read()`, which refuses anything outside the range in such a
  cycle (below); the sharded suite checks the part's own state under
  ThreadSanitizer.
- `reach` says whether the part's model stays inside its range's
  section, and the accessors enforce it. `array_step_cycle()` and
  `array_step_selection()` give the decoded cycle and the selection of
  the range's section and serve every part. `array_step_chip_cycle()`
  gives the cycle of another chip's section and exists for parts that
  join sections: called by a part of reach
  `CM2_ARRAY_REACH_OWN_SECTION`, it fails through `array_fail()`
  whatever the chip. `array_step_read()` reads one element of the state
  before the step, an item of section 7.1; called by such a part with an
  item outside its range's section, it fails the same way. It refuses
  the front-panel lights' items to every caller, so no step function
  reads a light (`design-panel.md` P1). In a cycle where the calling
  part's action is node-local, it serves only the elements of the chips
  in the range, memory, planes and per-chip elements, and refuses every
  other item, whatever the part's reach. A node-local action depends
  only on its own nodes (section 1.3), and on the parallel path, which
  runs only node-local cycles, a word beyond the range may already hold
  another shard's next state. A read across nodes inside the range sees
  the state before the step on every path (invariant I2), so a part
  whose node-local declaration is wrong computes what the serial path
  computes or fails, and never races; the failure appears at the shard
  counts that put the nodes in different shards, which the sharded suite
  runs. Every index an item carries is checked against the machine's
  sizes first, as `cm2_array_read()` checks it. A refused call returns
  the range's own cycle or 0, so the part runs on to its return without
  touching memory the array does not own, and the failure stands. A
  part's own state is beyond the array's reach: whether an own-section
  part keeps it per section is checked by its design's
  sections-as-machines comparison (invariant I14), not by the array. The
  cube wires join sections and model records that differ (section 6.1);
  the router, SPRINT, the matrix board, the direct path and the I/O
  system reach their own section only (`design-router.md` §7.2 for the
  router). `array_step_bundle_cycle()` gives the executing
  bundle's cycle; the record functions and the front-panel lights'
  receive are its only callers. `array_step_light_inputs()`, which
  `part.h` does not declare, serves the lights' receive and refuses
  every other caller, with what the chips wrote for a block of the range
  in a strobing cycle: their global drive on the step bus by bus, their
  pass on the one-pass step (`design-panel.md` §6.1).

**SPRINT.** SPRINT and each node's FPU are one part
(`design-sprint-fpu.md`). SPRINT drives node words onto the data lanes of
both chips of a node and latches them through `array_step_node_words()`,
at the cycle's row or, in an ISOP, at per-node rows its rows hook gives
through `memory_row_index()` (design §5.2, §6). Its stores declare
`ecc_check_lanes`, so they carry the chips' ECC check bits and leave no
deviation (section 6.6). It takes its controls from INSTR<15:0>, the bits
the chips read in the same word (`design-sprint-fpu.md` §6.1), so
`bundle_fields.c` lists SPRINT among INSTR's readers and the step driver
records `alu-byte-every-format` for it (section 5.2). Its error output
uses the part code and its global output the late global lines
(sections 6.7, 6.10), and its issue hook narrows its declared error from
its armed state and `lanes_may_fail_check` (section 7.3;
`design-sprint-fpu.md` §6.11).

**The router and the cube wires** (decision D29). The router part keeps
per-chip state, declared in its state schema, reaches its own section
only, declares every action node-local and `reads_instr`, since ROUTE's
fields and a RUG write's register come from INSTR, and drives no bus.
It acts in two kinds of bundle: ROUTE, beyond the chip's pins, and the RUG writes
of its registers, which `array_rug_is_router()` names from the RUG map.
Every other use is a read through its `value` hook: flag 6, its grant,
in LOADA and LOADB; the route bus under BSEL where WDS is 19; a RUG read
of a router register; the wire output under WDS 19 and in a read of
register 26; and the router output and message-present term that the
chips drive in ROUTE (section 6.3). What LOADA and STORE do to its
latches the router-pending field notes, and the router applies it at
its next action and in every read (section 6.13). It builds the router
registers' field widths from the chip kinds (section 5.4). The
cube-wire part has no state and the reach
`CM2_ARRAY_REACH_ANY_RECORDS`; its `resolve` hook gives every chip's
cube pins in each latching bundle (section 6.9). `design-router.md`
owns both parts, and its §6.2 answers the timing question of section
6.9 (`design-router.md` §§3.1, 6.4, 7.2, 7.3).

**The I/O system** (decision D33; `design-framebuffer.md`). The part
holds no board or one framebuffer, as the configuration's `io` key
says, reaches its own section only, owns `io_cntl` and `io_select`, and
reads a register command's register through `array_step_maddr()`
(decision D35). Its slot acts for IO-CNTL 1 to 6, code 7 is a
decode-time stop, and `design-framebuffer.md` §7.2's table gives each
command's action and the part's hooks. A bundle with an I/O command
fails the owner test and runs on the serial path, where the one-pass
step takes it unless the bundle's other actions, or a register read on
a machine with a board, keep it bus by bus (section 6.12); a bundle
without one never involves the part.

**The matrix board.** The 1991 software gives each matrix board, by the
manual's inference a processor board of 32 chips, a register block, which
it calls the matrix RUG (manual §5.8). A section whose cycle is a READ
or LOADI and whose chip-select value has bit 12 set addresses register
bits 4:0 of the board of that section that bits 11:5 name (section 6.8);
sections address their boards independently. The board is involved
through the section's select entry, and it takes the board and the
register from the section's selection, `index` and `board_reg`, through
`array_step_selection()`; its decode hook acts only on ENC-FLD-B, the
cycle field it owns. `board.c` models the board as far as the 1991 cold
boot uses it:

- a READ of register 0, the status register, makes the board drive its
  section's instruction bus with bits 11:0 all 0, configuration not
  busy, and the memory-part code of the machine's memory size: 1, 2 or 4
  for 65,536, 262,144 or 1,048,576 bits per processor, and 0 for the
  other sizes that only test machines have, a code TMC's decoder reports
  as "no memory" (inference `board-status`; the layout is manual §5.8's;
  research survey §39). Bits 11:0 are the bits the 1991 error
  mask covers: the cube-dimension parity errors, bit 7 under its name
  for a dimension-control parity error, bit 8 the thermal warning, and
  the instruction, I/O and MADDR parity errors. The software counts a
  board with any of them set as in error, and its hot-board search
  counts the boards with bit 8 set [ARC61 tape 2, cm-optional
  `defs/beta/f6101/matrix-board-specification.sbin4`, the mask;
  `paris/hardware/common/f6101/common-ucode-interface.lisp`,
  matrix-board-error-p; `hardware/error/f6101/find-cm-error.lisp`,
  find-hot-boards and the error finder]. Cold boot drops bits 8, 9 and
  11 from the mask when told to ignore them [ARC61 tape 2, cm-optional
  `boot/beta/f6101/lisp-hardware-interface.lisp`]. Bit 7's other name,
  DC-on, reads as a power indicator a working board would set; the model
  follows the mask, under which a 1 there is an error (part of inference
  `board-status`). TMC's status tester agrees: it expects bits 11:0,
  DC-on among them, to read 0 on a working board, skips the
  configuration-busy bit, and computes the expected memory-part code
  from the memory size [ARC61 tape 2, cm-optional
  `diagnostics/chip/f6102/matrix-rug-tester.sbin4`; research survey
  §39]. `coldboot-paris` checks for hot boards in its last step (manual
  §16.4);
- a LOADI to register 0 changes nothing on the board and records
  `board-status-loadi` on the board's first chip; the chips take it with
  no chip selected, as every LOADI addressed to a board. Two sources of
  such a LOADI are known:
  - cold boot's search for the highest chip on a machine of 128 boards
    ends with a LOADI and a STORE at chip select 0x1000 followed by a
    read of the same register, and the search's limit is 4096 less the
    offset whatever the read answers. None of the 1991 matrix-RUG
    routines, TMC's status tester or the Lisp cold boot writes register
    0, the configuration EEPROM's write needs an NVM enable that cold
    boot's sequencer register 2 does not hold, and the chip the write
    would otherwise reach already holds the value, so no reading of the
    board's decode changes what cold boot computes [ARC611
    `etc.sun4/coldboot-paris`, `__CMI_find_high_chip_address`, static
    analysis; ARC61 tape 2, cm-optional
    `paris/hardware/common/f6101/common-ucode-interface.lisp`; manual
    §§10.3, 16.4; research survey §55];
  - `cmverify`'s hot-board check (`-H`) ends with a status read of the
    last board, and the LOADIs of routines that do not load the
    chip-select register, the first of them OCMI::SET-CONTEXT's, are
    then addressed to that board's register 0 until a routine loads the
    register again. The verifier's later tests run after these LOADIs;
    its manual page prints a run with the check whose later groups all
    report 0 errors on a real machine, and with this model
    `cmverify -H` runs on past them [ARC611 `etc.sun4/cmverify`, static
    analysis; ARC611 `microcode-cm2/paris-ucode.cs`, OCMI::SET-CONTEXT;
    ARC611 `man/CMOST/man8/cmverify.8`; manual §§5.8, 18; research
    survey §56];
- a LOADI to register 2, which clears the board's bus parity, changes
  nothing: the model never sets a board's parity error, so there is
  nothing to clear. `coldboot-paris` issues it to every board number
  from 0 to 127, attached or not, in its fourth step, and to boards
  OFF/32 to LIM/32 − 1 in its last, which are all the attached boards
  only when the section starts at chip 0; the 1991 Lisp cold boot
  issues it four times and skips only its last clear, on simulators and
  with the diagnostic microcode (manual §16.4) [ARC611
  `etc.sun4/coldboot-paris`, static analysis; ARC61 tape 2, cm-optional
  `boot/beta/f6101/boot.lisp`, `boot/beta/f6101/init.lisp`];
- a READ or LOADI of any other register, among them register 1, the
  configuration EEPROM, stops as `part-unmodeled`, naming the matrix
  board and the select entry. The board's receive raises it on the
  board's first chip, in the section that addresses the register, since
  which register a section addresses is a fact of its selection, not of
  the cycle; the select entries declare the stop (section 6.3);
- a bundle whose ENC-FLD-B forces MATRIX-PARITY-ERROR stops at decode as
  `part-unmodeled`, naming the matrix board and the action.

The bounded model has no state, so it adds nothing to snapshots. This
document models the board as far as cold boot uses it, which also
covers `cmverify`'s hot-board check: status reads and the LOADIs at
register 0 that follow it (research survey §56). The rest, the
configuration EEPROM, forced board parity errors and the direct path,
belongs to `design-matrix-board.md`, written when a user of them,
`cmverify` or a configuration tool, is scheduled; plan Stage 6, whose
exit runs `cmverify`, lists it among its needs. Cold boot needs only the
two registers the bounded model covers, and the rest has no user before
`cmverify`. The boundary is the part's hooks: a fuller model replaces
`board.c` behind them, and nothing else in this document changes. One
design for the whole board is section 15's alternative.

**The direct path.** ENC-FLD-B's CM-RW code selects the direct CM read
and write path, through which microcode uses CM memory as scratch memory
(manual §5.7). No document describes what it does to the array's buses,
so every bundle that selects it stops as `part-unmodeled`, naming the
direct path. The 6.1.04 microcode uses it in 12 words, among them the
single-chip direct read routine (research survey §19, finding 4).

### 7.3 The sequencer and the microword decoder

`design-microword.md` generates the bundle from the field table and owns
the producer's side of section 5.1: MADDR and chip-select carry the values
in effect for the bundle's own nanoinstruction, a literal field the
microword's LIT-VERT does not select, in section 5.1's sense, is zero,
each section record holds what its own sequencer drives, the field
table marks chip select as the record's selection input and the three
inference masks as recorder members, so that the generated record
keeps them outside the cycle fields, and each record carries in those
masks every inference of the producer's, which the array records when
it executes the bundle: the bits of `inferred` and `seq_marks` always,
the provenance's where a result uses a marked value (section 5.1). The
bundle's mask `clocked` names the sections whose sequencers execute it
(`design-partitions.md` §5.5), and its `group` names each clocked
section's partition group (section 5.1). Neither formation nor
the sequencer records them. `design-sequencer.md` owns sampling, the
error latch, run-ahead, and idle and active skipping, and relies on these
array-side contracts:

- **Sampling.** A microword in cycle M takes a sample with
  `cm2_array_observe(array, M, ...)` and `cm2_array_sample()`. The values
  depend only on bundles issued before M, at the latencies of section
  6.10, so the sequencer may issue bundle M before or after sampling.
  When a core stops running, the sequencer takes its section's halt
  sample the same way, at the next cycle to issue (section 6.10).
- **Idle skipping.** The sequencer applies the bundles of the cycles it
  skips through `cm2_array_repeat()`, a period of up to 32 bundles at a
  time, the one way to apply bundles without stepping each, so a skipped
  cycle records and stops as a stepped one would; `cm2_array_issued_t`'s
  `idle` tells it which bundles are idle, and the array's horizon says
  when the call takes constant time (section 6.15).
- **Active skipping.** The sequencer audits the one period it observes
  with `cm2_array_audit_begin()` and `cm2_array_audit_end()`, closes
  the audit, ending the log's candidacy for an active summary, at the
  first refusal `cm2_array_audit_refusal()` reports, asks
  `cm2_array_quiet_row_matches()` of every record whose lines differ
  from the observed one, checks `cm2_array_quiet_valid()` before it
  advances the cost model, and applies the periods it evaluated with
  `cm2_array_quiet_repeat()` (section 6.17; `design-sequencer.md`
  §6.17). Every bundle of a skipped period is the observed one or a
  matched copy, the one way to apply active bundles without stepping
  each.
- **A record per section.** The array takes one bundle per cycle for
  every section of the machine, with one section record per section,
  and what the sections send back, read data and the half lines, is
  kept per section. The array asks nothing of the records'
  agreement: sections whose records differ, from per-section data as in
  the time-sharing copy or from sequencers on different paths, each run
  their own cycle, and sections whose chip selects alone differ share one
  (sections 5.1, 6.1). Every clocked section steps in the same cycle,
  as design §9.2's lockstep inference has it, and a section outside the
  mask does not step. Sequencers that branch differently on their own
  data, as cold boot's chip-offset probe makes them do between
  synchronizations, keep executing one word each per slot on their own
  records (`design-partitions.md` §6.7; section 16.3, question 2).
- **Marks.** `cm2_array_issue()` reports two marks per bundle, computed
  once when the bundle is issued over the actions of every section: the
  entries its cycle selects, its select entry and each acting part's
  declaration in its cycle.
  - `may_stop` is set when the bundle has a decode-time stop, when strict
    mode is on, when any of those actions declares a stop, or when the
    lane rule of section 6.1 can fail on a section's declared drivers,
    that is when a written memory lane group (`ARRAY_BUS_MEMORY`) has no
    driver that declares it in `drives`, or when two or more declare a
    group in `drives` or `may_drive`; the other buses have no stop of
    their own;
  - `may_raise_error` is set when any of those actions declares an error
    code other than the memory checks and the part code (a forced
    instruction-parity error, a RUG access to register 30, ROUTE's
    message parity, a part's other errors), when an action has the chips
    load from memory and the word may fail its check, or when a part's
    issue hook keeps its declared part code in some clocked section. The
    word may fail its check when parity mode is possible on some chip,
    the row may hold a deviating word, or a part may drive lanes the
    chips read; that one test is also `lanes_may_fail_check`, which
    issue gives a part's issue hook for each clocked section, at every
    row for a `node_rows` action, so a part that checks the lanes it
    latches, as SPRINT does, lists none of their drivers itself.

  Node locality is derived the same way, as the AND of the same actions'
  declarations. A mark may be set for a bundle that neither stops nor
  raises an error; it is never clear for one that does (invariant I13).
  The marks are the bundle's alone: a decoded cycle shared by several
  sections carries none, so that nothing in it depends on another
  section's selection. Issue computes the class facts these definitions
  read from a section's actions once per pair of decoded cycle and
  select class in a bundle, and reuses them for every section that
  shares both. A part's issue hook is not reused: it can read state of
  its own section, as SPRINT's reads which error conditions the
  section's blocks arm, so issue calls it for each clocked section
  (section 6.18).

**The summary behind the error mark.** "Parity mode possible" and "row
may deviate" come from a summary of array state that is not part of
canonical state: snapshots omit it, restore rebuilds it, and nothing
observable depends on it.

```c
typedef struct array_mark_summary {
	/* Committed facts, kept by the commit and restore funnels. */
	uint32_t	 parity_chips;		/* chips with Parity-p set */
	/* What bundles issued and not yet executed may add. */
	uint32_t	 queued_status_writes;	/* RUG writes to register 21 */
	/* Writes that may deviate. */
	uint32_t	 queued_deviating_writes;
	/* Part actions that declare arms, by part (section 7.2). */
	uint32_t	 queued_arming[CM2_ARRAY_PART_COUNT];
} array_mark_summary_t;

/*
 * Whether a write of the cycle may leave a deviating word: false only
 * when every lane written is driven, both halves and the check lanes,
 * by drivers whose check lanes carry E of their data: the chips in ECC
 * mode, or a part whose action declares ecc_check_lanes. `parity` is
 * whether parity mode holds (at execution, for one chip) or may hold
 * (at issue).
 */
bool	array_write_may_deviate(const array_cycle_t *cycle, bool parity);
```

- `array_write_may_deviate()` is the one test of whether a write may
  deviate. The write funnel evaluates it at execution with each chip's
  actual mode (section 5.5), and issue evaluates it with parity mode
  possible as defined below. A write a part drives may deviate unless
  the part's action declares `ecc_check_lanes` and the write takes both
  halves, so SPRINT's whole-word stores leave every row clean.
- `parity_chips` counts the chips whose Parity-p is set. The one function
  that writes Parity-p, used by the commit of a register-21 write and by
  restore, keeps it.
- "Row may deviate" is a bit per row, `deviation_rows`, that each engine
  keeps beside its rows and reports through its `row_may_deviate`
  operation, with a cached flag, whether any bit is set, which its
  `any_row_may_deviate` operation reports. Bit r is set when a write
  executes at row r for which the test holds on some chip, at the rows
  the write actually reaches, and when a restore stores a word with
  nonzero deviation there. One engine operation writes both, and
  nothing else does:

  ```c
  	/*
  	 * Set row's may-deviate bit and the engine's flag that some row
  	 * may deviate. The step driver's thread alone calls it, never a
  	 * shard; the bit and the flag are never cleared.
  	 */
  	void		(*mark_row_may_deviate)(void *engine, uint32_t row);
  ```

  Its callers are the serial path's write funnel, which runs on the
  driver's thread at the commit; restore; and the step driver before a
  parallel or fused run, for every row a write of the run may deviate,
  by the test issue applied when it counted the write in
  `queued_deviating_writes` (section 6.13). Setting it before the run
  is what lets a load or write later in the same run find the
  deviations an earlier bundle stored: both read and write a row's
  deviation bytes only where its bit is set. Issue's test is the
  execution test with parity mode possible, so it holds wherever a
  chip's write can store a nonzero deviation. The write funnel on those
  paths therefore only reads the bit, and finding it clear where it
  stores a nonzero deviation is an internal failure that sets the
  shard's fail bit. A later issue's check of every row, for a
  `node_rows` action, reads the flag the operation set. The bit always
  covers every row that holds a deviating word.
- The queued counts cover bundles that are issued and not yet executed. A
  bundle adds to `queued_status_writes` when one of its cycles is a RUG
  write to register 21, and to `queued_deviating_writes` when the test
  holds for the write of one of its cycles with parity mode possible,
  and to `queued_arming[p]` when part p's action in one of its cycles
  declares `arms`. A part's per-node rows, such as SPRINT's, are not
  known at issue, so while such a write is queued every row may deviate.
  The bundle keeps what it added and takes exactly that back when it
  executes or is discarded after a stop.
- At issue, parity mode is possible for a cycle when it sets PMODE, is a
  ROUTE, or `parity_chips` or `queued_status_writes` is nonzero; the
  cycle's row may deviate when its bit in `deviation_rows` is set or
  `queued_deviating_writes` is nonzero, and every row may deviate, for a
  `node_rows` action, when any bit of `deviation_rows` is set or that
  count is nonzero. A part's issue hook gets, for each clocked section,
  `lanes_may_fail_check` as the memory-check test above over its rows,
  and `queued_arming` as whether its part's count is nonzero; the part's
  own state, committed by the bundles that executed, covers the rest
  (`design-sprint-fpu.md` §6.11).

After a full drain the queued counts are zero and the summary holds only
facts about committed state. A mark computed against it can depend on
when the queue was last drained, which is harmless because a mark only
steers work, and is never narrower than the truth. The sequencer uses
`may_raise_error` only to decide when it inspects a section's error
lines through `cm2_array_read()`, which records nothing: it samples them
only when the inspection finds a line that one of the section's last
three bundles asserted, and no unmarked bundle asserts one, so a mark
that differs between drain points changes when work runs and nothing
else (`design-sequencer.md` §6.14).

**Checking the marks.** A bundle cannot stop or raise an error without
its mark, because the raise functions of section 6.1 check the
declarations and the error mark and fail the array with
`CM2_ERR_INTERNAL` naming the bundle. The check is always on, in every
build and fast-path set; it costs a test per raise.

**Stops and run-ahead.** A stop halts the array at its bundle; bundles
issued after it are discarded. The array's stop record does not depend
on how far the sequencer ran ahead, and neither does the inference
record: every inference a bundle's records mark is recorded when the
bundle executes (section 5.2), so a discarded bundle records nothing,
and a strict-mode stop for a marked inference falls at its bundle, in
issue order with every other stop. Whether the sequencer bounds its
run-ahead at bundles marked `may_stop`, so that its own registers at a
halt are independent of run-ahead as well, is `design-sequencer.md`'s
decision: it does, draining each such bundle at the end of the slot
that issued it (`design-sequencer.md` §6.14; section 16.3, question 1).
The recorder of host work drains the queue before it writes, and the
bound keeps that drain from stopping: no bundle queued ahead of the
entry can stop, and a stop the drain meets fails the array with
`CM2_ERR_INTERNAL` (section 7.1; invariant I16).

### 7.4 The inference registry

Inferences form a core registry, as fast paths do:
`include/cm2/inference.h` declares `cm2_inference_t`, one entry per
labelled inference in cm2, and `src/core/inference.c` holds a table with
designated initializers giving each entry's name, owning design document
and section, statement and evidence; a unit test checks that every entry is
filled. A machine has one `cm2_inference_record_t`, which holds for each
inference the first cycle that exercised it, and
`cm2_inference_exercise(record, id, cycle)` is the only writer and keeps
the earliest cycle it is given, so the record does not depend on the order
in which paths or shards report.

**The array owns the record, and one function reads it.** The machine's
record lives in the array's *sealed part*, a structure that
`src/array/array_impl.h` declares without its members and only
`src/array/array.c` defines, as the front-panel lights' state is
declared there and defined only in `lights.c`
(`src/array/array_impl.h:224-225`). The array allocates the sealed part
at creation, charged to the budget with the rest and the record empty,
and frees it at destruction. The trace sink lives there too (section
7.1, invariant I17). `struct cm2_array` holds only a pointer to it, so
the thirty other translation units that see that structure, the array's
own files and the tests that include `array_impl.h`, can pass the
pointer but not read through it: a read of the record outside
`array.c` by any route but the accessor does not compile. No
parameter, member or pointer outside the sealed part holds the record.
Every write goes through `array.c`: the recording of a bundle's marks
as it executes and of a sample's inferences,
`cm2_array_restore_inference()` and `cm2_array_record_inference()`.
Every read goes through `cm2_array_inferences()`, which copies the
record out and stops the process through `cm2_fatal()` if a bundle is
queued or the array has failed (section 7.1); inside `array.c`, the
attach's dump of the record reads through it too. No reader can
therefore find the record before a queued bundle has written its entries
(invariant I16), and no list of readers has to be kept in step with the
rule: outside `array.c`, code that reads the record another way does
not build, and a reader that does not observe first stops at its first
read with a bundle queued, in any test that runs with run-ahead on.

```c
/* array_impl.h: complete only in array.c. */
typedef struct array_sealed array_sealed_t;

struct cm2_array {
	...
	array_sealed_t		*sealed;	/* the record and the sink */
	...
};

/* array.c */
struct array_sealed {
	cm2_inference_record_t	 record;	/* the machine's */
	bool			 traced;	/* a sink is attached */
	cm2_array_trace_sink_t	 trace;		/* valid while traced */
};
```

The record's saved form is the machine root's field
`inferences`, whose hooks read through `cm2_array_inferences()` and
restore through `cm2_array_restore_inference()` (`design-snapshot.md`
§5.4).

Each subsystem records an inference when the work that rests on it
executes, never ahead of it, so work a stop discards records nothing
(decision D7). Work outside the array's steps records through
`cm2_array_record_inference()` (section 7.1), which drains the queue
before it writes, so the entry follows the bundles issued before it in
the record and in an attached trace (invariant I16). An entry is found
by its name too, as
the step driver resolves the bits of a record's `inferred` and
`seq_marks` masks (section 5.2). Strict mode is a machine parameter;
each subsystem checks it before the work that rests on an inference and
raises its own modeled stop naming the inference. The cost model's
labelled readings are not entries: they underlie every run from its
first cycle, and the cost model's version identifies them
(`design-timing.md` §6.11; decision D7).
Design §1.2 and decision D7 require runs to record the inferences they
exercised; this registry is how, for every subsystem. The array's entries
are listed with their evidence in section 16.2.

### 7.5 Fast paths

The array registers nine fast paths in `include/cm2/fastpath.h`:

| Name | What it does | Reference it must equal |
|---|---|---|
| `array-packed` | the packed engine | the scalar reference engine |
| `array-chips-alone` | the packed engine's one-pass step of a bundle in which the step bus by bus would call no rows or drive hook, strobes and bundles that latch included, with the cube pins run through `step_bus()` before the receives, and the lanes filled with their stored words before the cube pins and the receives where a part or a cube send reads them and no clocked section drives or writes one (section 6.12, invariant I20) | the packed engine's step bus by bus |
| `array-simd128` | 128-bit NEON kernels | the 64-bit packed kernels |
| `array-shard` | the parallel path across shards | one thread |
| `array-fuse` | fused LLS and LILS kernels | bundle-by-bundle execution |
| `array-flip-skip` | skipping the flip of a 1,024-processor block whose flippers are all at the identity (section 6.18) | the full exchange network |
| `array-idle-skip` | `cm2_array_repeat()` skips the idle copies of a quiescent array (section 6.15) | issuing every copy |
| `array-quiet-repeat` | `cm2_array_quiet_repeat()` advances the counters past the copies of a quiet window (section 6.17) | issuing every copy, each under an audit |
| `array-decode-memo` | issue takes a record's static decode from a fixed table of recent ones, keyed by the cycle fields with MADDR set to 0 and the heard bit (section 6.18) | decoding every record |

The machine's fast-path set selects them; the harness runs every array
test with all on, all off and each off in turn (`tests/harness.h`).

### 7.6 Tools

**`cm2-nano`** runs test programs:

```text
cm2-nano [-FIdv] [-T trace] [-j shards] [-n fastpath] program ...
```

| Flag | Meaning |
|---|---|
| `-F` | no fast paths (the reference engine) |
| `-I` | strict: every exercised inference stops |
| `-T trace` | write a trace to this file, which must not exist |
| `-d` | differential: run each program also with no fast paths, compare the canonical state after each statement, and report the first divergence with the decoded bundle |
| `-j shards` | shard count, 1 to 64, checked against the machine |
| `-n fastpath` | disable one fast path by name; may repeat |
| `-v` | print each bundle decoded, with its cycle and sense outputs |

`-F` and `-d` exclude each other, since `-d` against no fast paths
compares the reference engine with itself; `-T` and `-v` exclude each
other, since the array takes one trace sink at a time. `-T` takes one
program, writes the trace only after the program parses, refuses an
existing file, bounds the trace at 1 MiB and fails the run when the
trace is cut.

It prints one line per failed expectation and a summary per program, and
exits 0 when every program passed and 1 otherwise. Program paths appear
in its own diagnostics only; the library never sees them (design §2.4).

The trace takes its name only when it is whole. `cm2-nano` opens the
trace's directory, which needs read permission on it, creates in it a
staging directory of mode 0700 under a random name with `mkdirat()`,
which never takes an existing name, opens it, and requires that what it
opened is a directory of the effective user with permissions 0700 (a
set-group-ID bit, which a Linux directory inherits from a set-group-ID
parent, is allowed), else it refuses the trace; then it writes the trace
there. The random name, drawn from the host's random source through the
platform layer, keeps another writer of the directory from claiming the
name in advance, and the check refuses a directory swapped in between
creation and opening, and one a umask left open to others or closed to
its owner. A trace written whole is published with `linkat()` into the
directory under its name, which fails if the name exists, so the refusal
of an existing file holds at publication too, and the staged file and
the staging directory are then removed. A trace that is not written
whole (a write error, a cut at the size limit, or a run that cannot go
on) is never published: only the staged file and the staging directory
are removed, with a warning saying so, and the run's summary reads
"trace not written" instead of "ok". Nothing stands under the trace's
name but a whole trace, and nothing under it is ever removed, so no
process that can write the directory can make `cm2-nano` remove or
replace a file there. A filesystem without hard links cannot take a
trace. A program path holding a control character, a byte above 0x7e, a
quote, a backslash or a colon is printed quoted.

**`cm2-bench`** runs the array workloads of section 12.4. Each reports
bundles per second for the chosen fast-path set, with host, compiler,
flags, workload and baseline in its header.

### 7.7 Configuration

The configuration names the processor chips' kind with a `chip` key:
`beta`, `boxer` or `stud` in every chip, or a mixed population as a
comma-separated list of kinds with chip ranges, a form that design §9.4
reserves, like a mixed `fpu` value, and the parser rejects;
`design-febi.md` owns its syntax. A machine may mix kinds [ARC611
`man/CMOST/man8/cmverify.8`; manual §18]. The configuration layer turns
the value into the per-chip kinds of `cm2_array_params_t`, and the
router part takes its sizes from the same kinds (manual §21). Design
§9.4's table carries the key. It is required and has no default: a
machine's chip kind is guest-visible, since the router initialization
reads it and the router registers' widths follow it, so a default would
hide a choice that changes what the guest sees. A default kind is section
15's alternative. The key's value for the first machine, `beta`, is a
placeholder: the plan's target machines name no chip kind, and the kinds
differ only in the router's sizes.

### 7.8 Snapshots

The array's part of a snapshot is its canonical state: every element
whose field the item table of section 7.1 marks canonical, at every index
the machine has, and each modeled part's schema state. The parameters
(processor count, memory size, sections, first chip, chip kinds) are the
configuration's, which the snapshot's identity names by its hash
(`design-snapshot.md` §5.4). The tables mark the cycle count, memory
as data and check bits per chip and row, every plane without padding,
every per-chip register, each section's section-wide latches, the
pending errors, the sense pipelines with each section's count of clocked
bundles (section 5.6), the written bits of section 6.4 and the source
fields of section 5.3, since both decide which inferences later bundles
record, and the front-panel lights' latches, lit-cycle totals and
last-strobe cycles, observation-only state on which later readings of
the lights depend (`design-panel.md` §5.1). They leave out the serial
number, which follows from the chip kinds, and the path counters.
Restoring an element changes that element alone (section 7.1), so
restores into a fresh machine commute, but for the cycle count, which
comes before the counts of clocked bundles it bounds. A snapshot omits
the elements that hold 0 and carries every other, so a word at power-up,
data 0 with valid ECC-mode check bits, costs the byte of its check bits
(`design-snapshot.md` §5.4); which host pages an engine has committed is
not part of it. The mark summary of
section 7.3 is not canonical: restore rebuilds it from the restored
state. `design-snapshot.md` owns the format. Restore goes through
`cm2_array_restore()` element by element, so a snapshot is validated
exactly like a test program's `init`, and a snapshot of a different
machine is refused before any element is read (design §1.3). The
canonical form is engine-independent: check bits are stored as check
bits, not deviations, and a snapshot taken from one engine restores into
the other.

**Parts' state.** A modeled part whose state a state schema declares,
the router (`design-router.md` §5.3) and SPRINT
(`design-sprint-fpu.md` §5.5), keeps that state outside the item tables
(decision D27). The state digest and the snapshot writer take it, after
the canonical walk, through the part's `encode` hook, the digest
hashing the saved form, and the engine comparison through its `differs`
hook, part by part in the order of `cm2_array_part_t`, so no consumer
names a part; restore runs the
part's `restore` hook on the fresh machine's part, with the restored
counts of clocked bundles (`design-state-schema.md` §7.2;
`design-router.md` §7.5). The `flag6` plane and the router-pending field
are item-table state and travel in the canonical walk.

Every reader of a part's state between bundles reaches the part through
one funnel, which settles it first:

```c
/*
 * The part's self as its canonical state stands between bundles: calls
 * the part's settle hook, when it has one, with every section's count of
 * clocked bundles, then returns self for reading. NULL for a part that
 * is not modeled. Called during a step, it fails the array with
 * CM2_ERR_INTERNAL; the queue may hold bundles not yet executed, whose
 * clocks the counts do not include.
 */
const void	*array_part_settled(cm2_array_t *array, cm2_array_part_t part);

/*
 * The same for a part's own readers outside the array, such as
 * sprint_read(): CM2_ERR_INVALID for a stale view, or a part that is not
 * modeled, filling nothing.
 */
cm2_status_t	array_part_settled_at(const cm2_array_view_t *view,
		    cm2_array_part_t part, const void **selfp,
		    cm2_error_t *error);
```

The state digest, the engine comparison and the snapshot writer get a
part's self from `array_part_settled()` and from nowhere else, and a
part's exported readers take a view and get their own state from
`array_part_settled_at()`, so no reader can see a representation that
lags the canonical state. `array_part_settled()` is the only caller of
`settle`. Settling only moves a part forward to its sections' counts,
which therefore never go back under a part with a settle hook:
`cm2_array_restore()` refuses a count below the one a section holds on
such a machine (section 7.1). A part whose representation is canonical
after every commit, the router, has no settle hook, and the funnel
hands it out as it stands.

**One traversal.** Every consumer of the canonical state walks it
through one function, `array_canonical_state()`: the state digest and
the engine comparison of the test-program runner (section 5.9 and
`cm2-nano -d`, section 7.6), the restore records a trace sink receives
on attaching (section 7.1), and the snapshot section's writer and
reader, which take the walk's elements and keep no list of their own.
The visitor returns whether the walk goes on: the snapshot reader stops
at the first value it refuses, and every other visitor takes every
element. Its walk is derived from the item tables, not written out. For
each item kind in the order of
`cm2_array_item_kind_t`, which puts the counters first so that a copy
restored in walk order sets the cycle count before the counts it bounds,
each field of the kind's table in table order whose `canonical` flag is
set, and each tuple of the indices the field's `uses` bits name (chip,
then row, then section, then entry: chips, rows and sections from 0 up
to the machine's counts, the entries of the pipeline that hold the
field, and only 0 for an index the field does not use), it visits the
tuple and reads it through `array_read_item()`. One function of the item
table, `array_field_index_range()`, gives each index's range, and
`array_item_check()`, which `cm2_array_read()` and `cm2_array_restore()`
use, takes its ranges from it too, so membership, index ranges and order
come from the table and the ranges those functions accept. A field added
to a table with the flag set is digested, compared, traced and written
to snapshots with no other edit, and every element the walk visits is
one whose indices restore accepts. The walk holds no list of fields, no
field range and no code for one kind. Its two options select, they do
not enumerate: `ARRAY_STATE_CHANGED_ONLY` skips elements at their
power-up value (`array_item_power_up()`), and `ARRAY_STATE_NO_MEMORY`
skips the kind `CM2_ARRAY_ITEM_MEMORY`. The walk reads observation-only
fields, the lights', like any other, because they are canonical. It is
internal to the array, and trace attach, the one public function that
hands its elements out, is restricted (section 7.1), so no holder of a
view reaches the lights through it (`design-panel.md` P1). A unit test
proves the coverage from the tables (section 11.2, "Canonical
traversal").

**The snapshot section.** `src/array/snapshot.c` writes and reads the
array's section in the form `design-snapshot.md` §5.4 gives it: runs over
the walk that skip the elements holding 0, whatever their power-up
value, then the saved form of each modeled part whose state a schema
declares, in part order, through the part interface. The machine's
configuration, which the snapshot's identity names, fixes every index
range, so the section carries no parameters.

```c
/*
 * Write the array's section to out: maximal runs over the canonical
 * walk, skipping the elements that hold 0, then each part's form with
 * its length. Drained by the caller. Write errors are the sink's to
 * keep; CM2_ERR_NOMEM for a part's buffer.
 */
cm2_status_t	array_snapshot_write(cm2_array_t *array,
		    const cm2_schema_writer_t *out, cm2_error_t *error);

/*
 * Read the section from the open section of r into array, which is
 * fresh from creation: compares each element, 0 for a skipped one, with
 * the fresh value and restores a differing one through
 * cm2_array_restore(); refuses a run of skip 0 and count 0, a run past
 * the walk, a section that ends before the walk, a part's form above its
 * bound and bytes after the last part with CM2_ERR_INVALID, and passes
 * on a part's refusal, stopping there.
 */
cm2_status_t	array_snapshot_read(cm2_array_t *array, snap_reader_t *r,
		    cm2_error_t *error);

/*
 * The section's layout lines (design-snapshot.md 5.5): the run line,
 * one line per canonical field with its width and index ranges from the
 * item tables, then each part's lines. A property of the build.
 */
void		array_snapshot_layout(const cm2_schema_writer_t *out);

/*
 * Whether arrays a and b, of one configuration, differ in the array
 * root's fields of set, CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED: the
 * state digest, memory included when with_memory, and for the compared
 * set the parts' differs hooks. Fails as either array's drain fails.
 */
cm2_status_t	array_snapshot_differs(cm2_array_t *a, cm2_array_t *b,
		    uint32_t set, bool with_memory, bool *differs,
		    cm2_error_t *error);
```

## 8. Compatibility and migration

The array side has no earlier data, files or users: nothing is migrated.
Four existing interfaces grow:

- **Configuration.** The key table gains `chip` (section 7.7). Design
  §9.4 allows a key to be added without a format change, but there are no
  defaults, so every existing configuration file, including the test data
  under `tests/data/`, has to name the key; a file without it fails to
  parse with the missing-key diagnostic the key table produces for every
  key (`src/core/config_keys.h:3-13`).
- **Fast-path registry.** Five entries (section 7.5). The registry has
  room for 31 (`src/core/fastpath.c:18-19`), and the harness covers added
  entries without test changes.
- **Inference registry.** A core table (section 7.4) that every
  subsystem's inferences join; there is no earlier form to migrate.
- **Bundle.** The array consumes fields the field table already marks as
  array-facing; `bundle_fields.c` adds no field. Beside `clocked`, the
  bundle carries each clocked section's partition group, `group[]`,
  which the scheduler fills (section 5.1; `design-router.md` §5.1).

The machine's inference record moves into the array, read only through
`cm2_array_inferences()` (section 7.4). The record's saved form is the
machine root's field `inferences`, so where the record lives in memory
does not change snapshots (`design-snapshot.md` §5.4).

`cm2_array_trace_detach()` returns a status and drains the queue,
returning `CM2_ERR_INVALID` on a failed array, and attaching over an
attached sink is refused (section 7.1). Their callers
are the test-program runner, the tests and the test support code. The
text trace's format does not change, and neither does any trace whose
detach finds the queue empty, as the test runner's does after the
observe that ends a run.

The one-pass admission of section 6.12 changes which step runs a
bundle, never what it computes, so no snapshot, recording, trace or
test program changes with it; only the read-only `chips-alone-bundles`
counter, a statistic outside canonical state, depends on it. The part
interface has no instruction-bus accessor, since no part reads that
bus. `array_step_lanes()` refuses a part that declares no memory read,
as `array_step_node_words()` does, and `array_step_read()` refuses the
path counters to every step caller (section 7.2). The router's ROUTE
action declares the memory read its receive makes.

The test-program format carries its version in its first line,
`cm2-array-test 1`; the parser refuses any other version. Field names,
not bit positions, appear in programs, so a corrected INSTR layout
changes `instr_fields.c` and leaves programs and traces valid. A change
that would alter a program's meaning (a field renamed or split) takes the
next format version and comes with a converter. Snapshots are
`design-snapshot.md`'s: the array's section is laid out from the item
tables, whose canonical fields, widths and index ranges enter the
snapshot layout digest, so a change to them changes which snapshots a
build reads (decision D28), and the snapshot's identity names the
machine the section describes.

## 9. Failure handling, diagnostics and debuggability

### 9.1 Failures

| Failure | Detected by | State left | Cleanup | What the user sees |
|---|---|---|---|---|
| invalid parameters | `cm2_array_create` | nothing allocated | none | `CM2_ERR_INVALID` naming the parameter and its range |
| budget too small for the machine | `cm2_array_create` | nothing allocated; budget unchanged | none | `CM2_ERR_BUDGET` with the bytes needed and available |
| host memory exhausted at creation, or a worker that does not start | `cm2_array_create` | nothing allocated; started workers joined | the create path | `CM2_ERR_NOMEM` |
| host page commit fails | the serial path, before it stores anything | the state before the bundle; the array `FAILED` | the caller destroys the array | `CM2_ERR_NOMEM` naming the cycle |
| modeled stop | decode, `resolve()` or a receive | the state before the stopping bundle; the bundles queued after it discarded | none | the stop record: cycle, reason, chip, the action and its part or the inference, and the decoded bundle (section 9.2) |
| strict inference | the recording site, in a step or a sample | as a modeled stop | none | the stop record names the inference and its section 16.2 entry |
| a stop or error no action declares, an error the mark excludes, a driver outside its declaration, a raise on the parallel path or in a fused kernel, or another failed internal check | the raise functions and `resolve()` (section 6.1); the step driver after a barrier | unspecified, since a run may have updated state in place; the array `FAILED` | the caller destroys the array | `CM2_ERR_INTERNAL` naming the bundle, its cycle, the chip, the action and the check; after a barrier, the failure the order of section 6.1 picks |
| a recording whose drain meets a stop, against the sequencer's bound | `cm2_array_record_inference()` (section 7.1) | the entry not written; the array `FAILED`, which, as at every failure, discards the queued bundles | the caller destroys the array | `CM2_ERR_INTERNAL` naming the inference and the stop's cycle and reason |
| a read of the inference record with a bundle queued, or of a failed array's | `cm2_array_inferences()` (section 7.4) | none: the process stops | none | `cm2_fatal()`'s message naming the queued count or the failure; a bug in the caller |
| the drain that ends a trace fails | `cm2_array_trace_detach()`, or `cm2_array_destroy()` with a sink attached (section 7.1) | the sink removed, its trace ending where the array failed; the array `FAILED`, or freed by the destroy | the caller destroys the array | from the detach, `CM2_ERR_NOMEM` or `CM2_ERR_INTERNAL` as from any drain, and `CM2_ERR_INVALID` from a detach of an array that had already failed; from the destroy, nothing, so a caller that needs the status detaches first |
| an attachment while a sink is attached | `cm2_array_trace_attach()` (section 7.1) | unchanged, the attached sink still attached | none | `CM2_ERR_INVALID`: an array takes one sink at a time |
| stale view, index out of range, value too wide, nonzero padding, a value the element's writer refuses, a read-only element | the accessor | unchanged | none | `CM2_ERR_INVALID` naming the item and the reason |
| malformed test program | the parser, before anything runs | nothing run | none | `file:line: message`; exit 1 |
| failed expectation | the runner | the program continues | none | the line, expected and observed values, cycle, engine and fast-path set; exit 1 |
| differential divergence | `cm2-nano -d`, the differential suite | both machines kept for the report | none | the first bundle that diverged, the element, both values, and the bundle decoded |
| a quiet repeat whose token is not valid, or with a count of 0 or one that reaches 2^63 | `cm2_array_quiet_repeat` | unchanged | none | `CM2_ERR_INTERNAL` naming the condition; a bug in the caller, which checks `cm2_array_quiet_valid()` first |
| a copy that is not quiet, with `array-quiet-repeat` off | the copy's audit | the copies up to the failing one executed; the array `FAILED` | the caller destroys the array | `CM2_ERR_INTERNAL` naming the copy, the bundle, the element and both values; a wrong row match or evaluation upstream |

A failed host page commit is a condition of the host, not machine state:
it is reported as a failure, never as a stop, and a replay of the same
input, on another host or with other fast paths, need not meet it, so
bit-exactness compares only runs that no host failure ended. The
internal errors and modeled stops above are functions of the input, and
every replay meets them at the same point.

### 9.2 Stop reasons

`array_stop_reason_t` is closed. Each reason has a value, a name, a
one-line description and its source, in one table:

| Value | Reason | Raised when | Phase | Source |
|---|---|---|---|---|
| 1 | `part-unmodeled` | an observable action of a part that is present but unmodeled, or a case the part's model does not cover (the matrix board's bounded model, the router's cases of `design-router.md` §5.6); names the part and the action | decode, or receive for an action that depends on chip state or on a section's selection (section 7.2) | design §1.2 |
| 2 | `reserved-flag` | a FLAGR or COND field of 4 or 5 (a FLAGW of 4 or 5 writes nothing, inference `reserved-flag-write`) | decode | BETA p. 5 |
| 3 | `reserved-rug-op` | RUG op 4 (write, C, NEWS) | decode | BETA p. 10 |
| 4 | `unknown-rug-read` | a RUG read of register 26, cube-out, on a chip whose WDS is not 19 | receive | BETA p. 17; `design-router.md` §5.2 |
| 5 | `reserved-write-enable` | WE-CNTL 3 | decode | companion §3.11 |
| 6 | `floating-write` | a written lane with no driver | resolve | section 6.1 |
| 7 | `bus-conflict` | a lane with two or more drivers | resolve | section 6.1 |
| 8 | `pin-test` | a RUG write sets pin-test-p | receive | BETA p. 16 (the mode's behavior is described nowhere) |
| 9 | `reserved-cube-select` | SENDR or LATCHR with a reserved WDS or WDR | receive | BETA pp. 23-24 |
| 10 | `ecc5-latch` | LATCHR with WDR 28, from the ECC5 latch, whose loading no source describes | receive | BETA p. 24 |
| 11 | `latchr-conflict` | LATCHR during ROUTE, RUG-NEWS or RUG-CUBE | decode | BETA pp. 6-7 |
| 12 | `strict-inference` | strict mode and an exercised inference; names it | where it is recorded | design §1.2, D7 |
| 13 | `cube-wire-conflict` | a chip latches a cube pin whose wire both ends drive | receive, by the latching chip through its cube entry | no source describes two drivers on a cube wire (`design-router.md` §5.6) |
| 14 | `bus-read-conflict` | a cycle in which an action declares `reads_bus` holds another that declares `reads_bus` or reads INSTR (the bus-read rule, section 5.2); names both | decode | the sequencer releases INSTR in a bus read [BETA p. 7; `design-framebuffer.md` §6.1] |

Each value is written in the enumeration beside its reason, and 0 is
`ARRAY_STOP_NONE`, which no stop has. The values are append-only: a
reason the model adds takes the next value, and none is renumbered or
reused, because a recording's END record carries the value inside the
machine's stop code (design D26; `design-sequencer.md` §9). Precedence
orders reasons by value (section 6.1). The public stop record that
`cm2_array_read_stop()` fills through a current view carries the value
beside the reason's name, so the machine fills D26's reason from it
without a table of its own:

```c
/* The array's stop record, as the public header gives it. */
typedef struct cm2_array_stop_info {
	uint64_t	 cycle;		/* the stopping bundle or sample */
	uint32_t	 reason_value;	/* the reason's value (section 9.2) */
	const char	*reason;	/* the stop reason's name */
	const char	*description;	/* its one-line description */
	uint32_t	 chip;		/* raising chip, or CM2_ARRAY_NO_CHIP */
	const char	*action;	/* the action that raised it, or NULL */
	const char	*part;		/* part-unmodeled's part, or NULL */
	cm2_inference_t	 inference;	/* for strict-inference; else NONE */
} cm2_array_stop_info_t;
```

A unit test checks that every reason has a name, a description and a
source, that every reason an action declares is in the enumeration
(invariant I10), and that each reason has the value this table gives,
so a renumbering fails.

### 9.3 Diagnostics

- **The stop record** prints as one line: cycle, reason, chip, the action
  and its part or the inference, then the bundle in test-program syntax,
  so the stopping bundle can be pasted into a program. A host failure is
  reported as a status, never as a stop.
- **Traces** (section 5.9) replay as test programs from the state they
  start in, stops included; `cm2-nano -T` and the machine's trace sinks
  write them.
- **`cm2-nano -v`** prints each bundle decoded with its sense outputs, and
  `-d` names the first divergence between engines or fast-path sets.
- **The inference record** lists each exercised inference with the first
  cycle that exercised it; a run's summary prints it.
- **Inspection** through views (section 7.1) shows every element by name,
  with the same names test programs use, so a monitor command and a test
  expectation describe state identically.
- **Counters** in the view count bundles executed on each path (parallel,
  serial, fused, and among them those the packed engine took in one pass
  as the chips' alone, section 6.12), runs dispatched, drains of the
  queue that executed at least one bundle (`cm2-bench
  seq-runahead-depth` divides the bundles by them), cycles the idle and
  the quiet repeat advanced past without stepping them
  (`skipped-cycles`, sections 6.15, 6.17), host pages committed and the
  decodes the decode memo served (`decode-hits`, section 6.18), for
  performance work; they are excluded from canonical state and from
  comparisons.
- **The activity histogram** of each section counts its clocked cycles by
  the decoded cycle's opcode, the parts the section uses but a part
  whose slot only settles (`field_parts`) and whether the cycle strobes
  the lights: one increment of one
  of its 1,024 cells (`ARRAY_ACTIVITY_CELLS`) per section-cycle, for the
  front panel's Activity tab. It is a count of modeled work under decision
  D37, not state: no item names it, so no snapshot, digest, comparison of
  state or restore reaches it, and no step reads it. `section_clocked()`
  counts it as it advances the section's count of clocked bundles (section
  5.6), so it is the same with every fast path on and off, and the engine,
  shard, fusion and drain pairs compare it (section 11.4).
  `cm2_array_read_activity()` reads one section's sums through a view and
  `cm2_array_opcode_name()` names the opcodes; `design-panel-page.md`
  §§5.3 and 7.3 give the cell, the repeats' share and the contracts.

## 10. Security

### 10.1 Trust boundaries

| Boundary | Untrusted input | Funnel | Limits |
|---|---|---|---|
| bundles from the sequencer | every field of every section record, as the guest's microcode and each sequencer's data formed it | `array_decode()`: field tables of full range; `memory_row_index()`; `selected_chip()`; records read only for the sections the mask clocks, a mask outside the machine refused | the queue holds 4,096 bundles |
| test programs | the file | the parser (section 10.3) | 1 MiB, 8,192-byte lines, 2^26 bundles |
| restore: test-program `init`, snapshots, the native API | element values and indices | `cm2_array_restore()`: index checks, then each element's one writer with its checks (section 7.1) | one element per call |
| configuration | the `chip` value and the machine's sizes | the configuration layer, then `cm2_array_create()` | the key table's values |

Guest actions are untrusted (design §2.4). A microcode image can issue any
bundle in any order; the array turns every one into state changes,
errors, or a modeled stop, and none into host undefined behavior.
Which of the packed engine's two steps runs a bundle is a function of
its decoded actions' declarations and of whether it latches
(section 6.12), so a bundle chooses only the path, both paths compute
the same state, and neither ends a bundle in `cm2_fatal()`: a strobe,
or any other owner's receive, in a bundle the one-pass step takes is an
ordinary case, not a failure.

### 10.2 Guest-derived indices

Every value a bundle carries that becomes an index is reduced where it is
formed (invariant I5). Each section record is reduced on its own by the
same rules, and records are indexed only by section numbers below
`sections`:

| Value | Width | Becomes an index through |
|---|---|---|
| MADDR, and SPRINT's per-node addresses | 20 | `memory_row_index()`: AND with memory_bits − 1 |
| chip-select | 13 | `selected_chip()`, per section: equality of bits 11:0 with the physical address of a chip of that section, or of bits 11:5 with a board of that section when bit 12 is set; the index it returns is a chip or board of the section, and the section index is a loop counter bounded by `sections` |
| RUG REG | 5 | the 32-entry RUG map |
| FLAGR, COND, FLAGW | 3 | 8-entry flag tables |
| ALUC, ALUS | 8 | a shift of at most 7 (section 6.2) |
| cube-select, CUBE, cube-sel-xor | 4 | a processor within the chip, 0-15 |
| WDS, WDR | 5 | 32-entry tables |
| syndromes | 6 | the 64-entry syndrome class table |
| ROUTE fields, SPRINT and FPU fields | as defined | the owning part's tables, held to the same rule |
| the cycle fields but MADDR, with the heard bit | the record's | the decode memo's slot: their hash ANDed with `ARRAY_DECODE_MEMO_ENTRIES` − 1 (section 6.18) |
| a selection's kind with the opcode | 2 and 3 | `array_select_class()`: one of the three select classes |
| the opcode, a section's field parts and the strobe | 3, `CM2_ARRAY_PART_COUNT` and 1 | the section's activity histogram: the cell they form lies below `ARRAY_ACTIVITY_CELLS` by their widths, which a `_Static_assert` keeps within `uint16_t` (section 9.3) |

Each table's length is tied to its field's width by a `_Static_assert`.
No shift count comes from guest data except through a table or a mask
that bounds it, as the generated-C rules require (`CLAUDE.md`).

### 10.3 The test-program parser

The parser reads a file of at most 1 MiB into memory, refuses bytes outside
printable ASCII, tab and LF, and processes it line by line in a loop: no
recursion and no backtracking. Each line has at most 8,192 bytes and 256
tokens (section 5.8); numbers are parsed with explicit range checks against
the field's width, trailing characters refused; names are looked up in the
shared tables. `repeat` counts are at most 2^20 and periods at most
`CM2_ARRAY_PERIOD_MAX` (32) bundles, and the running total of bundles is
checked against 2^26 before
each statement runs, so a program cannot request unbounded work. Diagnostics
quote program text only through `cm2_quote()` (`include/cm2/error.h`). The
fuzz target `fuzz_testprog` runs the parser and a bounded run of the result
under ASan and UBSan.

### 10.4 Resources

All host memory the array uses is charged to the machine's budget when the
array is created: rows, deviation store, commit bitmaps, written bits, the
mark summary, planes, per-chip arrays, scratch for the serial path, the
queue, per-shard outputs, the audit's pipeline copies and kept
window, at most `CM2_ARRAY_PERIOD_MAX` bundles, the parts' frozen
configurations, and with `array-decode-memo` on the decode memo's fixed
table of 256 entries (section 6.18). No guest action allocates
afterwards, and commits
only back memory already charged; a record chooses only which memo slot
it replaces, through its hash masked to the table, and a miss costs one
decode. Shard workers are started at creation
and joined at destruction. Time is bounded per bundle by the machine's
size, and a program's run by its bundle count. The one-pass admission
tests each driver's declaration and each part's slot once, per pair of
decoded cycle and select class (section 6.18).

### 10.5 Information flow and residual risks

The array has no secrets and starts no subprocess. Its diagnostics name
cycles, chips and items, never host paths (design §2.4). Traces of runs
of Thinking Machines microcode derive from proprietary material and are
kept only in `historical/` (design §2.3); `cm2-nano -T` refuses an
existing file and writes where the user says.

Residual risks accepted:

- A part's hooks run inside the step with the array's trust. The phase
  discipline (a drive writes only its own slot; only `resolve()` combines
  the slots, and it checks every driver against its declaration; stops,
  errors and inferences pass through the raise functions) and the
  differential suite are the protection; parts are cm2 code, reviewed like
  the array.
- An inference whose detector misses a case is recorded too seldom, so a
  run can depend on it without saying so. Each detector has a unit test
  that exercises it and one that must not.
- Sharding relies on C11 atomics and the platform's condition variables
  being correct; ThreadSanitizer runs the sharded suite.
- `cm2-nano -T` stages its trace in a directory of its own beside the
  trace's name (section 7.6). A run killed by a signal leaves that
  directory and the partial trace in it, under a `.cm2-nano-` name,
  never under the trace's name; the tool installs no handler to remove
  them. A process that can write the trace's directory and swaps a
  directory of its own in for the staging directory is refused, but the
  removal that follows may delete the swapped-in directory if it is
  empty; that is all it can make the tool remove. The trace's directory
  must be readable, since the tool opens it to work relative to it.
  The check on the staging directory sees its owner and mode bits only:
  an inheritable ACL on the trace's directory carries into the staging
  directory and may grant others access to the trace while it is staged.

## 11. Verification and testing

### 11.1 Map of requirements and invariants

| Requirement or invariant | Tests |
|---|---|
| F1, F2, I1 | decoder unit tests (section 11.2); pinned cycle tests (section 11.3) |
| F3, I4 | ECC and write-funnel unit tests; restore round trips; memory pinned tests |
| F4 | RUG map, flipper, error and chip-select unit tests |
| F5, I9 | sense-latency tests; the drain-independence test (section 11.4) |
| F6, I8 | exhaustive truth tables; the differential suite |
| F7, I6, I7 | sharded and fused differential runs; ThreadSanitizer |
| F8, I10 | stop-reason and decode-table classification tests; one test per inference that exercises it and one that must not; the provenance, inferred-mask, row and run-ahead tests (section 11.2) |
| F9, I3 | lane-resolution unit tests with test parts; the bundle fuzz target |
| F10 | read and restore round trips over every item kind; bad-index and bad-value tests |
| F11 | `cm2-nano` on `tests/array/*.cm2t`; parser unit tests; `fuzz_testprog` |
| F12 | trace round trip: a trace attached after `init` statements, restores and bundles replays as a program from the traced state and pins the same state (section 11.2) |
| F12, I17 | the detach unit tests (section 11.2); the recording and traces property test, which compares every stretch of trace against a lockstep array (section 11.4); the sequencer's run-ahead pair (`design-sequencer.md` S5) |
| F13, I13 | quiescence and `cm2_array_repeat()` tests; mark tests with test parts that declare too little; the differential suite and fuzz targets with random drains |
| F14 | `cm2-bench` workloads run in `make bench`, not in `make check` |
| F15 | matrix-board unit tests; the cold-boot pinned tests (section 11.3) |
| F16, I14 | the section unit tests and the masks-per-section tests (section 11.2); the sections-as-machines property and records that differ in the differential suite (section 11.4); the time-sharing pinned test (section 11.3) |
| F17, I16 | by type outside `array.c`, the record's storage being in the sealed part (section 7.4); the recording unit tests, among them a read with a bundle queued, and the traced recordings of the trace tests (section 11.2); the recording and traces property test (section 11.4); the sequencer's Recording test (`design-sequencer.md` §11.2) and run-ahead pair (`design-sequencer.md` S5) |
| F18 | the audit and quiet-repeat tests named under I18 |
| I2 | the reference engine's separate next state; pinned same-cycle cases |
| I5 | `_Static_assert`s; the bundle fuzz target under ASan and UBSan |
| I11 | by type; no test |
| I12 | the padding test at 32 and 96 processors |
| I15 | the written-bit unit tests (section 11.2); the written bits compared after every bundle in the differential suite (section 11.4) |
| I18 | the audit and quiet-repeat unit tests (section 11.2); every audited window of the differential suite checked against the canonical walk (section 11.4); the sequencer's active-skipping pair (`design-sequencer.md` §11.4) |
| I19 | the decode-memo and frozen-configuration unit tests (section 11.2); the differential suite's reference machine, which decodes every record (section 11.4); the run-ahead and lockstep tests (section 11.2) |
| I20 | the hook-observation test, the pinned admission cases, the unit-scale engine pair, the cube send's lanes test, the lane-gate tests and the stored-words test (section 11.2); the engine pairs on streams with strobes, router reads and writes, bundles that latch under legal cube codes, board LOADIs and, on some seeds, SPRINT's words, with a floor per admitted behavior on the bundles executed in one pass beyond the owner test, SPRINT's memory-bus writes and the latching bundles among them, and that mark on a diverging bundle (section 11.4); `design-sprint-fpu.md`'s differential suite for SPRINT's words |
| section 6.18 | the marks' oracle test, and the class-facts, flipper-flag, bookkeeping and cycle-inference unit tests (section 11.2); the differential suite and the fuzz targets, with `array-flip-skip` and `array-decode-memo` toggled by the harness; the `cm2-bench` workloads before and after (section 12.4) |
| N1 | the differential suite under every fast-path set |
| N2 | the fuzz targets under ASan and UBSan; `make check-asan` |
| N3 | `cm2-bench array-lls` (section 12.4) |
| N4 | a creation test at 65,536 processors and 1 Mbit that checks the budget charge in both engines, and in the packed engine that no row page is committed |
| N5 | the suite on the Linux port without `array-simd128` |
| N6 | sharded runs at several shard counts compared bit for bit |
| N7 | the readability review before commit (`CLAUDE.md`) |
| N8 | the suite's wall time, reported by the harness |

### 11.2 Unit tests

In `make check`, each run once per fast-path set by the harness:

- **Decoder.** For each opcode, the INSTR fields, the must-be-zero bits
  and the don't-care bits partition bits 15:0; every value of every field
  encodes and decodes to itself; `bundle_fields.c` matches the field
  table's array-facing fields; every entry of every decode table is an
  action with a name, its part use, and declarations that are consistent
  (a decode-time stop's reason in `stops`; buses within the six).
- **Truth tables.** All 256 tables over all 8 input combinations in both
  engines, with bit n the output for n = 4A + 2B + F [BETA pp. 4-5].
- **ECC.** The six masks and E(0) = 0x0F; the 16 data columns are distinct
  and of weight 3; the syndrome census of section 6.6 (1, 16, 6, 31, 10);
  1,024 words with E = P, the first 205; word 73 as section 6.6 works
  it; every class in both engines; the write funnel's formula of section
  5.5 for full, half and part-driven writes in both modes.
- **Flipper.** Every entry of BETA's Table III [BETA pp. 19-20] and every
  setting of the 1991 table, the seven settings whose names differ
  included, given as control values, through both engines' flippers;
  random control words, reference against delta swaps.
- **Flipper identity flags** (section 6.18). After RUG writes of random
  and of identity values to flip0 and flip1 of random chips, restores
  of random flip registers, among them a restore of one chip that
  returns the last nonidentity chip of its block to the identity and
  one that takes a chip of an identity block away from it, and stops
  that discard such writes, each block's flag equals a scan of its
  words' masks: at 96 processors, whose one block is partial, at 8,192,
  and on the parallel path with eight shards. A STORE and a RUG-R-C in
  a block whose flag is set and in one with a single nonidentity chip,
  its last chip among the cases, give the reference engine's result
  with `array-flip-skip` on and off.
- **RUG map.** Every chip-owned register: field packing, read value, write
  effect, unused bits; the illegal register raises code 5 on write and,
  with its inference, on read; register 1 reads and writes the `flag6`
  plane; cube-out stops in the receive of a chip whose WDS is not 19 and
  reads the router's wire output under WDS 19; a router register reaches
  the router part, or follows the unmodeled-part rule.
- **Errors.** Raising, recording in the next step, suppression when
  either bundle references register 19, NOP and unselected READ after an
  error, several codes in one cycle, the pin under Error-Enable and
  Signal-All-Errors, `error-pin-enables` when bundle k or k+1 writes
  register 19, the syndrome recorded.
- **Chip selection.** In a 4-section machine, with `first_chip` 0 and
  nonzero: every chip of every section, with all four sections reading
  their own chip in the same READ; the same value in every section,
  which one section answers while the others read 0xFFFF; values naming
  a chip or board of another section, of the physical machine outside
  the array, and of no machine, each `ARRAY_SELECT_NONE`; bit 12 with
  a board of the section. A READ and a status read record their
  outcome's inference when they execute, and a LOADI when a later cycle
  reads COND; a RUG write and every other cycle record nothing. The
  cases that address a board run twice: with the matrix board modeled,
  the READ or LOADI reaches the board and records `chip-select-decode`;
  with it unmodeled, the bundle stops as `part-unmodeled` naming the
  board, at decode, also when only one of four agreeing sections
  addresses a board. A status read never involves the board and records
  in both. Creation refuses a `first_chip` that is not a multiple of 32
  and, with two or more sections, sections that are not whole
  1,024-processor blocks.
- **Sections.** In 2- and 4-section machines:
  - for random bundles, each group's shared cycle equals, member by
    member, the cycle `array_decode()` gives each of its sections' cycle
    fields alone, which is what makes sharing exact (section 5.2);
  - bundles whose records differ only in chip select share one decoded
    cycle, each section reading, writing or loading COND under its own
    selection, and run on the parallel path when otherwise eligible,
    with shards that span a section boundary; the pattern is the
    backward pass's, which loads each sequencer's own offset and keeps
    it through its petit-cycle loop [ARC61 tape 2, cm-optional
    `paris/hardware/router/f6102/backward.lisp`, bwd-init-for-vp-bank];
  - bundles whose records differ in INSTR, MADDR, WE-CNTL or the opcode:
    each section's chips execute their own record, decoded once per
    group of agreeing records; the section-wide latches, written bits
    and source fields diverge and agree again as the records do; a
    bundle whose sections differ runs on the parallel path when
    otherwise eligible, each shard running each section's blocks on its
    own cycle and section-wide values, with the result of the serial
    path; the time-sharing copy's LOADI and STORE pair stores each
    section's own word into its own chip;
  - decode-time stops in some sections' cycles or selections: the bundle
    stops with the stop of the lowest section that has one, the same
    whichever sections share a cycle.
- **Clocked mask.** `cm2_array_issue()` refuses a zero mask, one
  naming a section the machine lacks, and a `group` out of its
  canonical form, with `CM2_ERR_INVALID` and the array unchanged. In a
  4-section machine whose bundles clock section 2
  only in some cycles, section 2's memory, latches, pipeline and count of
  clocked bundles change only in its own bundles, its samples see its own
  last three clocked bundles, and the parallel and serial paths agree,
  the workers leaving its blocks untouched (`design-partitions.md`
  §11.2, frozen section).
- **Source fields.** LILS records nothing; LOADI followed by a STORE
  that uses COND records the LOADI's inferences at the STORE's cycle; a
  RUG read's ALU-SUM and COND record `rug-read-side-effects` only when a
  later cycle uses them; each case on the serial, parallel and fused
  paths with the same cycle in the record.
- **The record's provenance.** For each bit of a record's provenance,
  cycles that use the marked value record its inference and cycles that
  do not record nothing: `provenance-maddr` with a LOADA and a STORE
  with WE-CNTL 1 (`maddr-same-word`), and with a NOP and RUG op 6
  (nothing); `provenance-chip-select` with a READ and a status read
  (`chip-select-same-word`, beside the outcome's inference), with a LOADI
  whose COND a later STORE uses (recorded at the STORE's cycle) and one
  whose COND a LOADB loads first (nothing), and with a LOADA (nothing);
  `provenance-odd` with WE-CNTL 2 and with a ROUTE under a test router
  part (`odd-before-change`), and with WE-CNTL 1 (nothing);
  `provenance-alu-byte` with a LOADB, a LOADI and a STORE whose ALU byte
  sets only its must-be-zero bits 6:4 (`alu-byte-every-format`, beside
  `instr-unused-bits-ignored` for the STORE), and with a NOP and a READ
  (nothing); `provenance-io-select` with a register command and a block
  command of the I/O system (`io-select-same-word`), and with IO-CNTL 0
  (nothing). Test parts are models installed in the slots of the closed
  part enumeration, so each reads what `bundle_fields.c` lists for its
  slot: a model in SPRINT's slot, which the list names as a reader of
  `instr`, that acts in a NOP cycle records `alu-byte-every-format`, and
  the same model in the direct path's slot, which the list gives
  `enc_b` alone, sees INSTR as zero in its decode and records nothing;
  a model in any slot whose declaration writes memory records
  `maddr-same-word` in a NOP cycle; a test part's decode sees zero in
  every field its slot's row does not list, whatever the record holds
  there. Each case runs on the serial and parallel paths, and inside an
  LLS run with fusion on, where a cycle in which a test part acts runs
  unfused (the fused-bundle counter shows it) and records the same.
- **The record's inferred mask.** Each `inferred-` bit records its
  inference at its bundle's cycle, in a NOP cycle as in an operation, and a
  bundle whose mask is 0 records none of the three; likewise each bit of
  `seq_marks`; every bit name resolves to a registry entry, and the
  driver's provenance rows hold one row per provenance bit name of
  `cm2_bundle_members[]`.
- **Masks per section.** Two sections whose records differ in their
  inference masks alone share one decoded cycle, and each records the
  inferences of its own masks and no other's, with the same entries as
  a machine of one section given that section's records.
- **Run-ahead and lockstep.** A stream whose bundle k stops, once by a
  decode-time stop and once by a step's stop, and whose bundles after k
  mark inferences in both masks: issued all before bundle k executes,
  as run-ahead issues them, and one at a time with a drain after each,
  as lockstep does, the inference record is the same and holds nothing
  from the bundles after k; in strict mode with the first marked
  inference at bundle k + 1, the stop is bundle k's in both.
- **The row.** In a cycle whose declarations touch no memory, such as a
  NOP or RUG op 6, `row` and `row_aliased` are 0 whatever MADDR holds,
  and a test part that reads them there reads 0; in a LOADA, a STORE and
  a cycle in which a part declares a memory write they are MADDR's row,
  with `row_aliased` set and `memory-address-alias` recorded for an
  address above the installed size.
- **Undriven bus.** A READ that no chip or board of a section answers
  gives 0xFFFF at that section's read-data sample and records
  `undriven-bus-ones` there, at the sample, not at the READ; a READ
  that every section answers records no `undriven-bus-ones`. A register
  read that no I/O board answers does the same, with and without a board
  in the machine, also when its I/O select names the backplane behind a
  buffer board its section lacks (`design-framebuffer.md` §11.2).
- **The bus-read rule.** A READ-REG stops with `bus-read-conflict` at
  decode, naming the two actions, and the step changes nothing, beside
  each CM opcode whose INSTR row reads a bit, beside a READ and beside
  each SPRINT operation with an INSTR layout; a READ stops likewise
  beside a READ-REG, a WRITE-REG and each SPRINT operation with an INSTR
  layout. Neither stops beside SPRINT's NOP, with `sprint-lazy` on and
  off, or beside a NOP whose FPU fields carry LD STAT or STALL on a
  machine with FPUs; nor does a READ beside a block command, a WRITE-REG
  beside any operation but a READ, or a block command beside LOADA,
  LOADB or STORE.
  For every part that `bundle_fields.c` lists as a reader of `instr`,
  the test decodes each of the part's operations beside a READ-REG and
  beside a READ and requires the stop exactly where the part's action
  declares `reads_instr`. A test part that declares `reads_instr`
  without being listed fails decode, naming the part and the action. A
  part added to the list is covered with no edit to the test.
- **Matrix board.** A status READ returns the value of section 7.2 for
  each memory size, with bits 11:0, bits 7 and 8 among them, zero, and
  records `board-status`; a board is reached only through its own
  section's value, also when agreeing sections address their own boards
  in one bundle; a LOADI to register 2 changes nothing; a LOADI to
  register 0 changes nothing and records `board-status-loadi` on the
  board's first chip; every other
  register stops as `part-unmodeled` in the board's receive, on the
  board's first chip, naming the board and the select entry, also when
  only one section of a shared cycle addresses it; MATRIX-PARITY-ERROR
  and CM-RW stop at decode, naming the part and the action.
- **Cube controls.** For each of the seven nonzero CUBE-CNTL codes, the
  cube table's SENDR and LATCHR in the even-parity and odd-parity
  groups, and its declarations (the chip-side stops, the cube pins in
  `may_drive`, the cube-wire part's use). `cube_group()` against a
  direct count of 1s in the physical address, with first chips of even
  and of odd parity (0, 32, 512). With the cube-wire part unmodeled, the
  codes that stop and the codes that are skipped, none recording
  `cube-chip-parity`. With a test cube-wire part, which resolves the
  cube pins as section 6.1 has the cube-wire part do, codes 2, 3, 5 and
  6 record the inference, naming no chip, and so do the send-only codes
  1 and 4 when their partition group latches, latches that read none of
  their values included; a send-only code in a section whose partition
  group latches nothing drives nothing, raises nothing and records
  nothing, whether another group latches or not, and codes 0 and 7 do
  not record it (section 6.9).
- **Lanes.** With test parts that drive chosen lanes: floating writes,
  conflicts, half writes, check lanes from another driver, ROUTE's
  written half under each `odd` value and its check lanes, from a test
  router part's `value` hook, and a driver outside its declaration; a
  test part that declares `ecc_check_lanes` stores words with zero
  deviation in whole writes and with the expected deviation in half
  writes; `array_step_node_words()` gives the syndrome of lanes driven
  by memory, by chips in each mode and by a test part; a `node_rows`
  test part reads and writes each node at its own row, in whole writes
  and in writes of one half, records `memory-address-alias` for a
  reduced row, marks a row written only when every node of the section
  used it, stops as `part-unmodeled` beside a part that reads memory,
  and never runs on the parallel path.
- **Marks.** For each action, the marks it implies; a test part that
  raises a stop or an error it does not declare, drives a bus outside
  its declaration, or leaves a bus in its `drives` undriven fails the
  array with `CM2_ERR_INTERNAL`, on the serial path at once and on the
  parallel and fused paths through the fail bit after the barrier; the
  mark summary's rules of section 7.3, a restore that sets Parity-p
  included; `array_write_may_deviate()` against the write funnel's
  per-chip result for every write shape in both modes; marks stay
  conservative under random drain points. A test part whose issue hook
  drops its part code and which then raises it fails the array;
  `lanes_may_fail_check` holds for a STORE in parity mode, a ROUTE, a
  deviating row and a part's drive, and `queued_arming` while an arming
  bundle is queued; the part code and the late global reach the error
  and global samples at their latencies, and `array_part_late_global()`
  refuses an action that does not declare it.
- **Class facts** (section 6.18). The marks' oracle: over random
  bundles of one to four sections, with random records, chip selects
  and partition groups and with the parts modeled and not, the marks
  and the chips-alone mark that issue computes equal those of the
  per-section walk bit for bit. For every opcode, every selection kind
  (a chip, a board, nothing) and the matrix board modeled, unmodeled and
  absent, the facts the step and the marks read for a section are those
  `class_facts()` computes for its decoded cycle and select entry; a
  READ and a LOADI at a board in one section and at a chip in another
  of the same bundle get each their own entry, part masks and
  chips-alone value; a bundle of four agreeing sections and one of four
  sections whose chip selects alone differ get the marks of the same
  sections issued one at a time; in a bundle of two agreeing sections
  whose test part's issue hook keeps its part code in the second section
  only, `may_raise_error` is set; a section whose cycle fields equal an
  earlier section's is accepted without its own check, and a
  non-canonical field in a later section whose fields differ is still
  refused.
- **Unmodeled parts.** With the router unmodeled, LOADA and STORE run,
  declaring no router use, and a RUG write of a router register is
  skipped, while a flag 6 read, a RUG read of a router register, a read
  of register 26 or BSEL with WDS 19 on some chip, and ROUTE stop.
- **Sense pipelines.** Each output at its latency; each timing inference
  recorded exactly when section 6.10 says, among them `read-data-timing`
  at distance 2 and not at distance 3 after a READ. A halt sample after
  three bundles that asserted nothing reads 0 and records nothing; one
  after a bundle M−1, M−2 or M−3 that asserted a half's line reads that
  half's bit and records `halted-section-unclocked`, in strict mode as
  a stop, and no `error-sense-path`; it is written in a trace as an
  `expect sense` line with `halt=` and replays to the same record.
- **Quiescence.** The horizon after each kind of bundle; `idle` in
  `cm2_array_issued_t` exactly for idle bundles, and equal to
  `cm2_array_record_idle()` of every clocked record over random bundles;
  a record whose only field is a sequencer-only code, such as ENC-FLD-A
  15, idle, and one with a write enable, a part's operation or a
  register read active, the last on every machine a configuration
  builds, since IO-CNTL 1 with CM NOP reads the bus there; a test part
  whose decode fills an acting slot with no use fails decode, naming the
  part and the action; `repeat` of idle periods
  of 1 to 32 bundles in constant time, each clocked section's count
  advancing with the cycle count, and of others one by one; a count that would
  pass 2^63 refused; `repeat` of random idle bundles from random
  quiescent states against stepping every copy, in normal and in strict
  mode, with the same state, inference record and stop; `repeat 2 nop
  addr=64` on a machine of 64 bits per processor records nothing, and a
  LOADA at that address records `memory-address-alias`.
- **Audits and quiet repeats** (section 6.17). A window of a LOADB, a
  LOADA and a STORE that reload what the latches, flags and rows hold,
  with idle bundles around them, is quiet, on both engines. Each
  condition broken alone makes it not quiet and names its refusal, one
  case for each kind the audit compares: a STORE of another value
  (`changed: memory`), a LOADA of another value (`changed: plane`), a
  RUG write of another value and an error raised (`changed: chip`), a
  LOADB whose ALU-SUM byte differs from the one the latch holds, with
  the latch restored to its old value by a later LOADB of the window
  (`changed: section`), the first STORE that covers a row's every
  processor (`changed: written`), a READ among the window's last three
  bundles whose word differs from the one before the window, one whose
  word is the same but whose bus was undriven where the earlier one was
  driven, and a window of one NOP from a count of 0 mod 3 over entries
  holding an idle output, an idle output and a global one, which leaves
  every entry as it was while the global one moves from newest to
  middle (`pipeline`); windows of 1 to 6 idle bundles over three equal
  idle outputs, quiet whatever their count mod 3; a read of flag 6 with
  the router modeled
  and a strobe (`owner`), a stopping bundle (`stopped`), an attached
  trace sink (`trace-sink`), 33 bundles (`too-long`) and an end with no
  window (`no-window`). `cm2_array_audit_refusal()` names each
  at-commit refusal once the bundle that caused it has executed, and
  NULL before. A kind added to `cm2_array_item_kind_t` without a rule
  fails to build under the Makefile's `-Wswitch-enum` and `-Werror`, so
  no test pins that. After an issue or a restore, the token is no
  longer valid: `cm2_array_quiet_valid()` and
  `cm2_array_quiet_row_matches()` answer false and
  `cm2_array_quiet_repeat()` fails with `CM2_ERR_INTERNAL`; after an
  observe and after `cm2_array_record_inference()` it is still valid;
  with a trace sink attached it is not, and it is again once the sink
  detaches; a stop of a bundle issued after the window leaves the next
  cycle at the token's end cycle and the token not valid. Row match: a
  copy whose row holds the window row's data, check representation,
  may-deviate bit and written bit matches; each difference alone refuses
  it (one processor's bit, one stored check bit, a may-deviate bit set
  by an earlier deviating write whose word was later rewritten clean,
  the written bit), and so do lines that `memory_row_index()` reduces
  where the window's were not reduced; a cycle that addresses no memory
  matches any lines; a slot past the window and an unclocked section are
  refused. The quiet repeat on and off gives the same canonical state,
  inference record and samples at the next three cycles, with the
  copies' count at each residue modulo 3, so that every re-filing offset
  of the pipelines is met, with a window whose last three bundles drive
  global lines, on one, two and four sections and with a section outside
  the mask; a count that ends at 2^63 − 1 is accepted and one that
  reaches 2^63 refused. With the fast path off, a test build whose row
  match accepts a row that differs fails at that copy with
  `CM2_ERR_INTERNAL`, naming the element.
- **Accessors.** Read and restore of every item kind; out-of-range
  indices, sections and cycles, values too wide and nonzero padding
  refused; the cycle count read and restored above 2^32 and refused at
  2^63; pin-test-p = 1 refused, naming `pin-test`; a serial number and a
  path counter refused as read-only; a pipeline entry out of canonical
  form refused; the same elements restored in two orders giving the same
  state; a view kept from an earlier observe refused, also when the
  caller fills the same storage again.
- **Canonical traversal** (section 7.8). The test reads the item tables,
  not a list of its own. On a machine of one section at 96 processors
  and one of two sections at 2,048, the smallest that has two (each
  section a whole 1024-processor block), both at 64 bits per processor,
  the walk visits exactly the tuples of every canonical field that exist
  on the machine, each once and in the stated order, and no field
  without the flag. Which tuples exist the test derives from the
  machine's shape and the pipeline entries of section 7.1, not from the
  item table's ranges, and `array_item_check()` must accept exactly
  those tuples of a sweep wider than the machine.
  Then, for each canonical field at the first and at the last index
  tuple the check accepts, it restores the element to a value that
  differs from its present one, trying each single-bit value and then
  the width's largest value, and checks that the walk reports the value,
  that the state digest of section 5.9 changes, that the engine
  comparison of the differential runs (`array_gen_differ()`, which walks
  the state as the comparison of `cm2-nano -d` does) names that element
  as the first divergence between the machine and an unchanged copy, and
  that a trace attached afterwards carries its `init` line and replays
  to the same digest. The front-panel lights' three fields are covered
  like every other field, and `design-panel.md` §11.4 also names them in
  a test of its own. A field for which restore refuses every value tried
  fails the test, unless the field is one bit wide, so that both its
  values were tried: pin-test-p, whose restore accepts only 0, has no
  second state to cover. Last, the changed elements of a run's state
  restore into fresh machines in walk order, and in reverse and in a
  shuffled order (fixed seed) that each put the cycle count first, to
  the same state, while the plain reverse order has exactly the nonzero
  counts of clocked bundles refused (section 7.1).
- **Part state at rest** (section 7.8). A test part keeps a lazily
  applied event, so its canonical value changes only when its settle
  hook runs, and counts the hook's calls and the clocks they carry.
  After bundles in which it does not act, and after an idle repeat that
  `array-idle-skip` skips in constant time, the state digest, the
  engine comparison and the snapshot writer each see the settled value
  and match a run with the skip off; the hook receives every section's
  count of clocked bundles; a second reader at the same rest point finds
  nothing left to settle; a call during a step fails the array; the
  restore hook receives the restored counts; and the router, which has
  no settle hook, is handed out unchanged.
- **Written bits.** Restoring flag 0 on chip 0 only of a two-chip section
  leaves the plane unwritten, and a LOADA reading flag 0 records
  `power-up-zero`; after `init written plane flag0` it records nothing. A
  STORE to flag 0 with COND set in every processor of the section marks
  the plane written, also at 96 processors, whose last word is partial;
  with COND clear in a single processor, the first or the last of the
  section, so that on the parallel path it lies in the first or the last
  shard, or processor 63 at 96 processors, in the upper half of the full
  word before the partial last one, the plane stays unwritten and the
  LOADA records `power-up-zero`.
  With a test part resolving the cube wires, a latch under LATCHR marks
  cube-in written when every chip of the section latches with WDR 18, and
  not when one chip has WDR 0 or does not latch. A write of one half
  leaves its row unwritten, a STORE that writes both halves sets it, and
  a test part that writes one node at another row through a per-node
  address leaves the cycle's row unwritten. In an audit window, a
  STORE that covers a flag already written reports no change, and one
  that covers it first reports the written bit; when a step first
  covers several items, the bit reported is the first in item order,
  memory's row before a flag, B before COND, and a section-wide latch
  such as ALU-SUM when the others are written already (section 6.18).
- **Cycle-decided inferences** (section 6.18). Each inference
  `record_cycle_inferences()` records, among them
  `memory-address-alias`, `cube-chip-parity`, `request-write` and the
  selection's outcome of a READ and of a RUG read of register 21, is
  recorded once per bundle with its first cycle, with either engine, on
  the one-pass step and bus by bus, in a bundle of four agreeing
  sections and on the parallel path with eight shards, and not in a
  bundle a stop discards. In strict mode each stops naming the chip it
  names: `ARRAY_NO_CHIP`, or for a selection's outcome the selected
  chip, a READ at chip 0 and at the section's last chip among the
  cases; a chip's stop of the same bundle that the order of section 6.1
  puts first is the stop instead.
- **Decode memo** (section 6.18, invariant I19). With
  `array-decode-memo` on, against an array with it off: two records that
  differ only in MADDR, at a memory size where one of the addresses has
  lines above the size, reach each its own row, and only the reduced one
  records `memory-address-alias`; two sections whose fields agree under
  a send-only cube code, one in a latching group and one not, get two
  cycles, heard and unheard; a hit in a bundle whose sections group
  otherwise than at the entry's first use carries the issue cycle,
  group, row and selections of the bundle that hit; records chosen by
  `cm2_cycle_fields_hash()` to share a slot, issued alternately while
  earlier ones are still queued, replace the slot on every issue and
  execute as with the memo off; a warm memo across a restore that
  changes Parity-p, the flippers
  and the parts' state, a trace attach and detach, a stop that
  discards queued bundles, a `cm2_array_repeat()` and a quiet repeat
  gives the state, sense values, marks, stop and inference records of
  the array without it; a record with a MADDR wider than its width is
  refused before any lookup; an LLS stream of 3n bundles, whose three
  records the test picks, by their truth tables, so that the hash puts
  them in three slots, counts at least 3n - 3 `decode-hits`; creation
  charges the table to the budget, and fails with `CM2_ERR_NOMEM`, the
  budget unchanged, when the table cannot be allocated.
- **Frozen configuration** (invariant I19). A test part whose decode
  reads its configuration decodes as before after the caller changes
  that configuration following creation, with the memo on and off; a
  part whose ops declare a `config_size` of 0 receives NULL; creation
  charges the copies to the budget, and fails with `CM2_ERR_NOMEM`, the
  budget unchanged, when a copy cannot be allocated.
- **Fast paths in a decode** (section 7.2, decision D37). Over random
  records from the generator, every part's decode under each fast-path
  set the harness runs and under none gives the same `field_parts` in
  every section, and the same action wherever a part's slot acts other
  than by settling; every slot one set has and another lacks is
  `settle_only`, such as SPRINT's in every bundle with `sprint-lazy` off.
- **Fusion admission** (section 6.14). The owner test
  `array_cycle_chips_only()` against the owners of `bundle_fields.c`,
  read from the table: a cycle whose record sets one field to a value
  that acts, or an encoded field to one of its codes, fails exactly when
  that field's or code's owner is a built-in other than the chips and
  the memory port, or a part the step then calls, so LATCH-LED fails
  whatever the parts' states and CM-PARITY-ERROR passes; a test part
  installed in each slot of the part enumeration and acting in a cycle
  that sets no field it owns fails it; LOADA and STORE pass it with the
  router modeled and unmodeled, and a LOADA with BSEL and a flag 6 read
  fail it with the router modeled; a chip select
  that addresses a board fails it with the matrix board modeled and
  stops at decode with it unmodeled; each CUBE-CNTL code whose
  cube-table action names the cube-wire part fails it with the wires
  modeled; each IO-CNTL code from 1 to 6 fails it with the I/O system
  modeled, with or without a board, and a LOADA with IO-CNTL 0 passes it
  with the I/O system modeled and absent (`design-framebuffer.md`
  invariant F2). An LLS run with one such cycle runs that cycle's bundle
  unfused, which the fused-bundle counter shows.
- **One-pass admission** (section 6.12, invariant I20).
  - *Hook observation.* Spies wrap the rows, drive, resolve and value
    hooks of every modeled part that has them: the router, the cube
    wires, SPRINT, the matrix board, the I/O system with a board and
    without one, and a test part. A spy wraps only a
    hook that is not NULL, so the step sees the same set of hooks. With
    `array-chips-alone` off, the step bus by bus runs 10^5 bundles of
    the differential generator and every pinned case below. For each
    bundle whose `chips_alone` is set, the spies record no rows or
    drive call, and a resolve call or a value call made before the
    step's first receive only while the cube pins are the bus being
    resolved: the memory lanes and the instruction bus resolved and the
    cube pins not yet, in section 6.1's fixed order. The expectation is
    the calls the step makes, so a hook call behind a predicate the
    admission does not negate fails the test without the test restating
    the rule. The spies also wrap the
    receive hooks, and a test part acts in every cycle with an action
    that declares nothing the admission reads, so every step calls a
    receive. At the step's first receive call in an admitted bundle,
    the step holds no error code and no failure, and holds a stop or an
    inference record only in a bundle whose `cube_bus` is set: outside
    the cube bus the drive and resolve phase raised, recorded and
    failed nothing. The engine pairs compare the stops and records the
    cube bus makes on both steps.
  - *Pinned cases.* With the router and the cube wires modeled:
    - a LOADA under each CUBE-CNTL code, 0 to 7, in one section, and in
      two sections of one partition group of which one latches. Every
      code is admitted, 7 though no chip sends under it, and so are
      codes 1 and 4 in the section whose partner latches; `cube_bus` is
      set exactly where a section of the bundle latches. A LOADA under
      code 7 decoded into a bundle, then one under code 0 decoded into
      the same bundle, gives the second `cube_bus` clear: the decode
      reads no stale `latching`;
    - admitted, and run on both steps by the unit-scale pair below: a
      LOADB under code 2 and a STORE under code 3 with every chip at
      WDS 19 and WDR 18 and a router whose heart holds messages behind
      open valves, forward and backward, where a spy on the router's
      value hook confirms that some wire output is not 0; a NEWS
      STORE that loads Cube-Sel, at WDS and WDR 3, under codes 2 and 3;
      a cube swap's NOP at WDS 18 under codes 2 and 3; a LOADB under
      code 2 at WDS 18, whose sends take R from the stored word, over
      rows with a word written in ECC mode, a deviating word with a
      single-bit error that the check corrects, and a word written in
      parity mode; a LATCH-LED STORE under code 3; a RUG read of a
      router register under code 2;
    - admitted, with the same stop or record on both steps: a reserved
      WDS (20) on one sending chip; WDR 28 and a reserved WDR on one
      latching chip; codes 5 and 6 in two sections of one group, so
      that both ends of a wire drive and a latching chip stops on
      `cube-wire-conflict`; two groups, one latching, whose cut pins
      record `cube-group-cut`;
    - admitted, and run on both steps by the unit-scale pair below, at
      the edges of the cube bus: a LOADB under code 2 at WDS 18 on
      machines of 32 and 96 processors, 2 and 6 chips in part of one
      block, whose fill writes exactly the machine's chips; a RUG-NEWS
      under a send-only code in a section whose partition-group partner
      latches, so the send is heard, loads R and sets `lanes_read`; two
      partition groups in one bundle, one latching under code 2 and the
      other under a send-only code with no latching partner, whose
      unheard section declares nothing and sends nothing; the WDS-19
      LOADB in strict mode, whose `cube-pin-undriven` record stops it
      with the same `strict-inference`; the WDS-19 LOADB in section 0 of
      a two-section machine whose section 1 is not clocked, so no pin of
      section 0 is joined to section 1;
    - admitted, and stopped in the step with the same stop on both
      steps: a LOADB under code 2 at WDS 19 with the router unmodeled,
      whose sending chips' reads of the wire output stop as
      `part-unmodeled` on the reading chip (section 7.2; a machine
      without a router is refused at creation, so the router is never
      absent);
    - admitted: a STORE with LATCH-LED; a LOADA with BSEL, a flag 6
      read, and a RUG read, W-A write and W-C write of a router
      register; a RUG read of cube-out; a LOADI at a board with the
      matrix board modeled; SPRINT's LBL with SPRINT modeled; a
      WRITE-REG, a LOADA with each WRITE-BLOCK and a STORE with each
      READ-BLOCK, with a board and without one, and a READ-REG without
      a board, whose bus reads 0xFFFF through `settle_instr_bus()`;
    - admitted with `lanes_read` set, SPRINT modeled: an SOP whose
      MB transfer writes transposer A beside a NOP, a LOADA, a LOADB, a
      RUG-W-C of a chip register, RUG-NEWS, RUG-CUBE, a READ of a chip
      and a LOADI; an MB write of the sink and a SPRINT-RUG write with
      MB-ENABLE beside a NOP; an SOP whose MB transfer feeds the FPU
      beside a NOP on a machine with WTL3132 FPUs and on one with
      WTL3164 FPUs; in two sections whose records differ, MADDR naming
      a different row in each, a NOP with that SOP in one and a LOADA
      without SPRINT in the other;
    - kept bus by bus: a ROUTE; a ROUTE with a test part in the
      router's slot whose action declares no memory read, kept by the
      value condition alone; a READ at a board; a READ-REG with a board;
      a SPRINT SOP that stores; an ISOP; the transposer-A SOP beside a
      STORE and beside a RUG-R-A; in two sections whose records differ,
      MADDR naming a different row in each, a NOP with that SOP in one
      and a STORE without SPRINT in the other, kept by the bundle's
      lane condition though each section alone passes
      `array_chips_alone()`; a LOADB under code 2 in section 0 of a
      two-section machine whose section 1 runs a STORE under code 3,
      kept by the same condition, since section 0's send loads R and
      section 1's chips drive the lanes.

    Every bundle the owner test and the chips' conditions admit is
    admitted.
  - *Unit-scale engine pair.* Every pinned case and every test-part
    case runs on both steps, `array-chips-alone` on and off, from the
    same state, and the two runs agree on the canonical state, the
    step's outputs, the sense pipelines, the inference record and the
    stop or failure. The ROUTE with the test router part runs on the
    step bus by bus only, since the value condition refuses it. The
    admitted SPRINT memory-bus writes run from rows whose words are
    clean, carry a single-bit and a double-bit deviation, were written
    in parity mode, and lie in an uncommitted unit, with SPRINT's
    error enables cleared and with ERR-ON-SBE and ERR-ON-DBE set, so
    the load check's status bits, its part code at the error pin's
    latency and `sprint-load-check` agree on both steps.
  - *The cube send's lanes.* A test build whose
    `array_cube_send_reads_lanes()` answers false for a LOADB under a
    sending code takes such a bundle in one pass without the fill, and
    its first sending chip's drive fails the array with the lanes'
    "read before they resolved", naming the chip: a predicate that
    misses a lane read fails loudly instead of sending another R.
  - *Test parts.* A test part installed in each slot that accepts a
    model keeps the bundle bus by bus when its action declares
    `node_rows` or a bus in `drives` or `may_drive`, one member varied
    at a time, and when it declares a memory read beside a STORE, which
    drives and writes the lanes. A
    memory read beside a NOP or a LOADA, a `late_global`, a declared
    stop, a declared error and the node-local flag leave the admission
    as it is. Its receive runs before the chips' pass, and a part code
    it raises reaches the error pin at its latency on both steps. A
    test part that declares a memory read beside a NOP and reads every
    chip of its range through `array_step_lanes()` and
    `array_step_node_words()` gets the stored words on both steps.
  - *The lights on both steps.* The strobe tests of `design-panel.md`
    §11.2 run with `array-chips-alone` on and off, and the error marks
    and the inference record agree as the lights' items do.
  - *No fatal path.* `step_chips_alone()` calls no `cm2_fatal()`: a
    strobe there is an ordinary action, and the generator's LATCH-LED
    cycles, in every opcode, run through it under the default set.
- **Lane gate** (section 7.2, invariant I20).
  - *Lanes need a declared memory read.* A test part whose acting
    action declares no memory read and that calls `array_step_lanes()`,
    `array_step_node_words()` or `array_step_data_lanes()` from its
    receive, or from its value hook, fails the array with
    `CM2_ERR_INTERNAL`, and with the same failure text on both steps
    when that is the step's only failure. One that declares the read
    reads the resolved lanes: beside a STORE on the step bus by bus,
    beside a NOP on either step. The lights' caller is refused by all
    three.
  - *A part that reaches other sections.* A test part of reach
    `CM2_ARRAY_REACH_ANY_RECORDS` whose action declares a memory read
    in section 0 alone, in a bundle of two clocked sections whose
    chips drive and write no memory lane and whose MADDR names a
    different row in each, reads a chip of section 1 through
    `array_step_lanes()` and gets that chip's stored word at section
    1's row on both steps.
  - *The router's ROUTE.* The router's ROUTE action declares the memory
    read its receive makes.
  - *Path counters.* `array_step_read()` refuses each path counter to
    a part, and serves the cycle count, which is canonical.
  - *The light inputs.* `array_step_light_inputs()` refuses a part
    caller and the chips' caller, and serves the lights' receive.
  - *The cube pins.* `array_step_cube_pins()` called from a test part's
    receive fails the array on both steps.
- **Stored words** (section 6.12, invariant I20).
  - *Each chip's word.* In each engine, `stored_words()` over the chips
    `array_range_chips()` gives for a section gives every chip the data
    and check bits that the array's read of its memory element at the
    row gives (section 7.1), with the two high bits of every check
    entry clear. The rows hold random clean words, words with
    deviating check bits, words written in parity mode, and rows in a
    unit no write has committed. The same words restored into both
    engines give both the same entries.
  - *Shapes.* Machines of 32 and 96 processors, whose one section is
    part of a block, of 8,192 processors in one section and of 65,536
    in four. The output arrays hold exactly the machine's chips plus
    guard entries on both sides, filled with a pattern, and the guards
    must be unchanged after every call; the suite under
    AddressSanitizer also runs the 32- and 96-processor shapes through
    a step bus by bus, an admitted SPRINT memory-bus write and an
    admitted latching LOADB under code 2, where `step->data` and
    `step->check` hold exactly the machine's chips.
  - *Per-node rows.* With a test part that gives per-node rows, each
    chip's entry is its node's row's word, and a row view is looked up
    again at each change of row.
  - *The resolved bit.* A one-pass step whose `lanes_read` is set
    leaves `step->resolved` holding the memory lanes at the cube bus
    and the first receive, and one whose `lanes_read` is clear does
    not: an admitted SPRINT memory-bus write and a latching LOADB under
    code 2 set it, a STORE under code 3 does not.
  - *The funnel.* The whole suite and the engine pairs run with the
    step bus by bus reading its lanes through the fill, so a fault of
    the overlay in `resolve_memory()` shows on the reference engine's
    pinned tests and on the *Lanes* tests above: floating writes,
    conflicts, half writes and check lanes from another driver.
- **Receive order.** A node-local test part that keeps, through
  `array_step_read()`, R in a LOADB and the row's word in a STORE sees the
  values before the step on the serial path and on the parallel path at
  every shard count; a bundle in which it acts never joins a fused run.
  One that reads a chip of its section outside its range fails with
  `CM2_ERR_INTERNAL` at every shard count that puts the chip in another
  shard, and one that reads a written bit or a pipeline entry fails on
  both paths.
- **Precedence.** In strict mode, a LOADA with must-be-zero bits set at an
  aliased address stops with the `strict-inference` of whichever of the
  two inferences the registry lists first, naming no chip, in both
  engines, whichever detector runs first, in a machine of one section and
  in one of two.
- **Recording** (invariant I16). With three NOPs queued,
  `cm2_array_inferences()` stops through `cm2_fatal()`, which a child
  process checks through the harness's `test_child_aborts()`, whose
  child ends its expected abort without a core file or a crash report;
  an inference outside the registry is refused before the drain,
  leaving the NOPs queued; a recording then executes them first,
  leaving nothing queued, and writes its entry at cycle 3, which the
  record then holds. A LOADA with must-be-zero bits set, queued ahead
  of a recording of `instr-unused-bits-ignored`, leaves that inference
  at the LOADA's cycle. An entry the record holds at an earlier cycle
  stays. A bundle that stops, queued ahead of a recording, makes the
  drain fail the array with `CM2_ERR_INTERNAL`, with a sink and
  without; the failed array's record cannot be read, and its destroy
  calls no hook of the sink. On an array stopped at cycle 4 the entry
  is written at cycle 4, and the array stays stopped with its stop
  record; in strict mode a recording makes no stop; a view taken before
  a recording is stale after it, with a sink and without, though
  nothing was queued; reading the record leaves a view taken just
  before it valid.
- **Traces.** A trace attached after `init` statements, restores and
  bundles starts with the header, the machine line and the `init` lines of
  the state, and replays to the same state, stops and sense outputs; a
  trace attached at power-up has no `init` lines. With a sink attached,
  an entry `cm2_array_record_inference()` writes with bundles queued
  follows them, and the trace equals the one the same calls write with
  an observe after every issue; one written on a stopped array after a
  strict stop, as the FEBI's disconnected-image policy writes it,
  follows the stop record and
  replays to the same stop and record, through an `init inference` line
  after `expect stop`. An error-line sample is written as an `expect
  sense` line and replays to the same value and record, both after
  three bundles that asserted nothing, where it records nothing, and
  after one that asserted a line, where it records `error-sense-path`.
  A skipped period of three idle bundles that clock only section 1 of a
  two-section machine is written as `repeat N period=3` and its three
  bundle lines, each with `clocked=2`, and
  replays to the same state and the same count for each section; the
  parser refuses a period whose bundles differ in their masks and a line
  other than a bundle inside a period. On a four-section machine with the
  router and the cube wires modeled, cube transfers issued with sections
  0 and 1 in one group and 2 and 3 in another are written with
  `group.2=2 group.3=2` and replay to the same state, the wires cut
  between the groups included. The parser refuses a `group.s=g` whose s
  is outside the mask; whose g is above s, is outside the mask, has a
  group other than g, or is at or above the machine's section count
  (256 + n included, which must not wrap to n); and a line that gives
  one section's group twice.
- **Detach** (invariant I17). Each case that writes a trace runs twice,
  once letting bundles queue and once observing after every issue, and
  the two traces must be equal byte for byte. A LOADA that cannot stop,
  from a row no bundle has written, issued with a text trace attached
  and detached before any observe, appears in the trace as a bundle line,
  and the trace replays to a record holding `power-up-zero` at the
  LOADA's cycle. With three NOPs queued and a sink attached, the detach
  returns `CM2_OK`, the trace holds the three bundle lines,
  `cm2_array_has_queued()` is false after it, and a view taken before
  it is stale; with no sink attached it drains the same way, and a view
  of the next bundle to execute, taken after the issues, is stale after
  it. A bundle
  that stops, queued under a sink, reaches the trace with its `expect
  stop` at the detach, which returns `CM2_OK` and leaves the array
  stopped. A queued bundle whose test part drives a lane outside its
  declaration makes the detach's drain fail: the detach returns
  `CM2_ERR_INTERNAL`, the array is failed and the sink removed, a
  second detach returns `CM2_ERR_INVALID`, and the destroy that follows
  calls no hook. An array destroyed with a sink
  attached and three NOPs queued writes their bundle lines before it is
  freed. An attachment while a sink is attached fails with
  `CM2_ERR_INVALID`, executes nothing, and leaves the first sink to
  receive the bundles issued after it. A sink attached with three NOPs
  queued receives none of their bundle lines, and its `init` lines show
  the cycle count after them.
- **Padding.** After random bundles at 32 and 96 processors, the bits
  beyond the processor count read zero directly (invariant I12).

### 11.3 Pinned tests

Each pins behavior taken from a historical source and cites it, as test
programs under `tests/array/` with a `cite` line:

| Test | Source |
|---|---|
| bit-serial add, 32 bits, carry in flag 0 (section 6.16) | CMIS p. 16; TS90 p. 91; BETA pp. 4-5, 11 |
| unsigned subtract and comparison with the 1991 tables, unconditionally, first bit's carry-in from its own tables, results against integer arithmetic | ARC61 tape 2 `paris/hardware/integer/f6101/integer-add-subtract.lisp` (ocm:u-), `integer-comparison-uc.lisp` (ocm:u>) (manual §4.4); BETA pp. 4-5, 11 |
| conditional two-address and three-address forms; RUG-W-A to the sink; a clear context flag changes neither destination nor flag | CMIS pp. 8, 14, 17-18; BETA p. 11; HA88 p. 15 |
| constant operand, LOADA LOADI LOADB STORE | BETA p. 12; CMIS p. 19 |
| direct write to one chip; write to all chips; copy and flip memory | BETA pp. 11-12 |
| RUG-W and RUG-R pipelines, N registers in N+1 cycles | BETA pp. 11-12 |
| flipper permutations of both tables | BETA pp. 19-20; ARC61 tape 2 `defs/beta/f6101/chip-specification.sbin4` |
| ECC word 73 across modes; 205 valid in both | BETA pp. 21-22; ARC61 tape 2 `defs/beta/f6101/ecc.lisp` |
| global term includes COND | BETA p. 16; ARC61 tape 2 `diagnostics/chip/f6102/global-tester.sbin4` |
| error recording and suppression | BETA pp. 14, 21, 29 |
| read data two and three words after a READ: both patterns get their words, and only the first records `read-data-timing`; 0xFFFF in other sections | ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, `paris/hardware/common/f6101/common-ucode-uc.lisp` |
| chip-select loaded in the word of the READ it applies to, with a physical chip offset | ARC61 tape 2 `paris/hardware/common/f6101/common-ucode-uc.lisp`, `cmis/uc/f6101/mi-read-write.lisp` |
| each section reading and writing its own chip in the same word, its value its sequencer's chip offset plus the chip's index, in a 4-section machine | ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, `paris/hardware/common/f6101/time-sharing-uc.lisp`, `defs/beta/f6101/scratch-ram-defs.lisp` |
| the scratch-RAM copy for time sharing: each section's chip select at its own offset, and LOADIs whose INSTR comes from each sequencer's own scratch RAM, stored into each section's own chips | ARC61 tape 2 `paris/hardware/common/f6101/time-sharing-uc.lisp`, copy-sram-to-memory |
| the chip-offset probe: READs a board apart from 4064 down to 0 after zeroing a scratch word, finding `first_chip` in a one-section machine and, in a 4-section machine, a zero word only in the section that holds the chip each value names | ARC61 tape 2 `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp` |
| the matrix boards' bus-parity clear and status read, as cold boot issues them | ARC61 tape 2 `boot/beta/f6101/boot.lisp`, `paris/hardware/common/f6101/common-ucode-interface.lisp` |
| the last probe of the search for the highest chip on a machine of 128 boards: EXECUTE-WRITE's LOADI and STORE at chip select 0x1000, then a read of board 0's status register in a 4-section machine | ARC611 `etc.sun4/coldboot-paris`, `__CMI_find_high_chip_address` (static analysis); ARC61 tape 2 `paris/hardware/common/f6101/common-ucode-uc.lisp`, EXECUTE-WRITE |
| SAVE-GLOBAL two words after a STORE | ARC61 tape 2 `paris/hardware/common/f6101/execute-nano-instr.lisp` |

The tests state the facts in cm2's own format; no Thinking Machines text
or code is copied into them.

### 11.4 Differential and property tests

- **Engines.** A seeded generator produces machines of 32m processors,
  with m drawn log-uniformly from 1 to 256 (32 to 8,192 processors, a mean
  of about 1,500), one to four sections, of whole 1,024-processor blocks
  when there are two or more, a random first chip that is a multiple of
  32, and 64 to 4,096 bits of memory per processor, small so that reads
  often find written rows. One machine in 32 has instead one or two full
  sections of 16,384 processors, whose chips of half 1 drive their own
  global line, with 64 to 256 bits of memory and streams of at most 384
  bundles. It fills memory at random with occasional deviating check bits
  and restores the writable per-chip registers of a random quarter of the
  chips to random values (pin-test-p 0), so registers, Parity-p and the
  flippers among them, differ between the chips of one word. It emits
  bundle streams that mix every opcode, every field value (illegal ones
  rarely, so stops are covered), chip-select values naming a chip or board
  of the section, of another section, or nothing, RUG writes of random
  values to every register (pin-test-p rarely), RUG-W-A and RUG-W-C writes
  of the status register from a row prepared with each chip's own word and
  bit 1 clear, so the chips' Parity-p change independently during a
  stream, WE-CNTL codes, forced parity errors and PMODE, with LATCH-LED in
  `enc_a` and Led-Enable set often enough that most streams strobe enabled
  chips (`design-panel.md` §11.4). In machines of several sections most
  bundles give every section the same cycle fields; about one in eight
  gives each section a chip select of its own, kept for the following
  bundles until the next redraw, as the 1991 routines leave the register;
  and in about one in sixteen each cycle field is redrawn per section with
  even odds, so records differ in any field, INSTR the most often. After
  three bundles in four, chosen at random, and before any bundle whose
  rows might not fit the set of rows awaiting comparison, it drains the
  queue and compares: the canonical state without memory (the walk of
  section 7.8 with `ARRAY_STATE_NO_MEMORY`), the rows the bundles since
  the last comparison addressed, the stop records, the inference
  records and every section's activity histogram (section 9.3) must be
  equal in the reference and packed engines, and the whole
  canonical state at every stop and at the end of each stream. One step in
  32 repeats a period of 1 to `CM2_ARRAY_PERIOD_MAX` bundles through
  `cm2_array_repeat()` on both engines, its copies counting toward the
  stream, half the time idle NOPs that the array may skip and otherwise
  bundles of the stream; a RUG write the stream owes forms a period of its
  own, since a later copy of a longer period would part it from the LOADI
  that set it up. One step in 64 audits a period of 1 to
  `CM2_ARRAY_PERIOD_MAX` bundles of the stream on both engines, and
  checks the verdict against the canonical walk without memory and the
  rows the window addressed, taken before the window and after each of
  its bundles: a quiet window must leave every walk equal to the first
  but for the counters and the pipelines, and the last walk's pipeline
  forms equal to the first's, each section's form computed by
  `cm2_array_pipeline_form()` from that walk's PIPELINE values, the
  function the audit itself uses; a window refused as `changed: <kind>`
  must have a bundle after which the walk differs from the walk before
  it in an element of that kind, and a window refused as `pipeline` a
  last walk whose pipeline forms differ from the first's, so that
  neither a missed change nor a false refusal passes. Half of these
  periods are drawn to be quiet, reloading what the state holds; when a
  window is quiet, the next step repeats it 1 to 1,000 times through
  `cm2_array_quiet_repeat()`, each copy's records taking lines that the
  row match matches among rows the generator filled alike; the
  reference engine runs that call with `array-quiet-repeat` off,
  issuing and auditing every copy, and the engines must agree after it.
  On one seed in two the machines model SPRINT, version 2: of those,
  one in three has no FPU, one WTL3132 FPUs and one WTL3164 FPUs. On
  such a machine one legal record in four also draws SPRINT's fields:
  - `sprint_op` uniformly among SOP, SPRINT-RUG, LBL and LBH, and on a
    machine with FPUs the FPU fields;
  - INSTR, which SPRINT shares with the chips' opcode
    (`design-sprint-fpu.md` §7.3), stays the word `gen_instr()` drew
    for any opcode whose INSTR row reads a bit, so the opcode's
    constraints on it hold and SPRINT reads that word as its fields;
    beside a NOP, which reads no INSTR bit, the draw takes INSTR from
    the SPRINT operation's layout (`design-sprint-fpu.md` §5.2), an SOP
    there moving the memory bus toward SPRINT one time in two;
  - a word SPRINT's decode would stop on is not drawn: the draw asks
    the predicate SPRINT's decode stops by (`design-sprint-fpu.md`
    §6.1), which the part exports for it, and leaves the record
    without SPRINT when it holds, so the generator keeps no list of
    SPRINT's rules.

  Those words then sit beside every opcode the generator draws, from
  rows the fill gave deviating check bits and rows the chips wrote in
  parity mode, and in machines of several sections beside records that
  differ, MADDR included. The draw is sized for the floors below: SPRINT
  machines carry about half of the default set's 10^6 bundles, one
  record in four of them draws SPRINT, about a sixth of those are
  memory-bus writes, and about half sit beside a NOP, a LOADA, a LOADB,
  a READ, a LOADI or a RUG write, so about 10,000 such writes issue
  and the floor of 100 holds while one in 100 of them is issued alone
  and counted (estimates); the words that move no lanes come about
  three times as often.

  Every stream latches on the cube wires, the engine pairs' streams
  among them. The cube controls belong to the first stage of the
  generator, which draws each record legal in every stream before a
  stream that is not legal takes its injected values, so the counted
  run of the default set, whose streams inject, draws them too. They
  hold by construction, not by a repair:
  - *Legal Which-Dims values from the start.* The initial state gives
    every chip's cube-control register (register 22) a legal value:
    Which-Dims-Send among 0 to 11, 18, 19 and 31, 19 one time in two,
    Which-Dims-Receive among 0 to 11, 18, 29, 30 and 31, any
    cube-sel-xor and any value of the unused bits 15:14.
  - *One writer of register 22.* In the first stage register 22 has one
    writer, the RUG write a LOADI sets up, which is drawn for register
    22 about one record in 210: the LOADI loads a value drawn the same
    way, and the RUG-W-A that follows it in the same sections writes
    it. The pair's two records keep the fields they were drawn with: no
    cube draw changes either, and a bundle whose sections mix two
    records sets up no write. Every other RUG write of register 22 goes
    to the sink register: a drawn RUG write, and in
    `array_gen_make_legal()` a record the per-section mixing paired with
    another's INSTR or a cube draw redrew, whatever made it a write. Reads of register 22 stay among the draws. So register
    22 holds a legal value in every legal stream by construction, with
    no flag to keep; the differential suite reads every chip's WDS and
    WDR after each bundle of a legal stream that writes it, on machines
    of four sections. A stream that is not legal keeps the LOADI's
    random value one time in 64, and its injected values can write
    register 22 too; a sending or latching draw may then stop the
    machine on a reserved value, as any injected stop does.
  - *One send group per partition group.* Every cube wire joins an even
    chip and an odd one (section 6.9), so a wire has two drivers only
    where both groups send. One record in ten draws a CUBE-CNTL code
    from 1 to 7 for the first clocked section of a partition group and
    an opcode among LOADA, LOADB, STORE and NOP; the group's other
    clocked sections take a code that sends from the same group or from
    none, 0 or 7 among them. One such draw in eight instead gives a
    section RUG-NEWS under the send-only code of its group's send
    group, on a machine of several sections whose partner section
    latches, so the send is heard.
  - *No latch in a cycle that loads cube-in.* A cycle that loads cube-in
    itself stops under a latching code at decode (section 6.9). A
    finished record whose cycle loads cube-in, by decode's own
    predicate, takes the send-only code of its latching code's send
    group, or 0 under code 7.

  The code's groups and the predicate come from decode's one table of
  codes and its own test of the cycle, which `decode.c` exports for the
  generator, so the generator keeps no list of codes or cycles. The
  stops the rules leave out, `cube-wire-conflict`, `latchr-conflict`,
  `reserved-cube-select` and `ecc5-latch`, stay covered by the injected
  cube codes, which keep whatever Which-Dims values the registers hold,
  by the register-22 values of streams that are not legal and by the
  pinned cases of section 11.2. About 10^5 cube draws
  execute among the 10^6 bundles (estimates, from the draw's shares):
  about 71,000 latch, about 12,500 of them under code 7, and about
  12,000 send R loaded in the same cycle, mostly LOADBs under codes 2,
  3, 5 and 6, beside about 25,000 latching sends under WDS 19 and as
  many under another WDS. With one in 100 issued alone and counted,
  each latching floor below gets about 120 or more; a floor that fails
  is the check on the estimate.

  The WDS behaviors come from a spy on the packed machine's router
  value hook, as the hook-observation test of section 11.2 installs
  one. It calls the hook, returns its value and keeps, for the bundle,
  whether a `WIRE_OUT` read came before the step's first receive and
  whether one returned a nonzero output; it changes no state and issues
  no guest operation. Before the first receive only a sending chip
  under WDS 19 reads `WIRE_OUT`, so a sending bundle counts as WDS 19
  when the spy saw a nonzero output, and as another WDS when it saw no
  read. Whether the router's valves open often enough for the WDS-19
  floor is unmeasured; that floor is its check.
  The streams' strobes, the router's value reads and register writes,
  the bundles that latch, the LOADIs at a board and SPRINT's words that
  drive no lane are bundles the packed engine takes in one
  pass under the default set and bus by bus without `array-chips-alone`,
  while the reference engine always takes them bus by bus, so the pairs
  compare the two steps on the bundles the one-pass rule admits beyond
  the owner test (invariant I20). The run counts those bundles, the
  ones `array_chips_alone()` admits and the owner test refuses, when
  the packed engine executes them on the one-pass step, not when they
  issue: of the bundles issued one at a time, with both machines
  drained around each, it counts those after which the packed engine's
  `chips-alone-bundles` counter has grown by one. It counts them per
  behavior the rule claims: strobes, the router's value reads (a LOADA
  with BSEL, a read of flag 6, a RUG read of a router register or of
  cube-out), the router's register writes, LOADIs at a board, SPRINT's
  words that move no lanes, SPRINT's memory-bus writes, the bundles in
  which a part reads the lanes, as one behavior, and, of the bundles
  that latch, those in which a sending chip under WDS 19 drives a
  nonzero wire output, those whose sends read no wire output, those
  whose code sends from no chip (7), and those the fill serves, whose
  send loads R, read from the records. A bundle counts once in each
  behavior it
  shows. The run requires at least 100 of each among the default set's
  10^6 bundles, so a generator change that stops issuing one behavior
  fails loudly though the others still reach a total. A divergence
  report says whether the diverging bundle was one of them, and
  whether its `lanes_read` and `cube_bus` were set, so a fault of the
  widened admission, of the fill or of the cube bus is told from one of
  the one-pass step itself.
  At least 10^6 bundles run under the default fast-path set, and 10^5
  under each other set. The reference machine runs with
  `array-decode-memo` off under every set, so each stream under a set
  that has the memo compares it with decoding every record (invariant
  I19). On a seed that models SPRINT the reference keeps the main
  machine's `sprint-lazy` and `sprint-narrow-marks` and leaves out its
  other fast paths. The two decide marks, run states and audit
  verdicts, which are scheduling outputs, not machine state: with
  `sprint-lazy` off every bundle carries SPRINT's settle action and is
  never idle, so an audit refuses a window the main machine finds
  quiet, and a mark only steers where work runs
  (`design-sprint-fpu.md` §6.11). The comparisons above are exact, and
  they could not hold across those two fast paths; SPRINT's own suite
  compares eager against lazy with marks that must nest
  (`design-sprint-fpu.md` §11.4). A stopped machine restarts from a
  fresh random state.
- **Sections as machines** (invariant I14). A machine of two or four
  sections of N chips each, with the chips and a test part of reach
  `CM2_ARRAY_REACH_OWN_SECTION` that drives data lanes and keeps state
  from its section's cycle and selection, runs streams whose records
  differ between sections, in chip select alone and in cycle fields, and
  that use no cube-wire or router transfer. Beside it runs one machine of
  one section per section s, with `first_chip` advanced by s·N and section
  s's records; chip i of machine s is chip s·N + i of the machine of
  several sections. Each section's state and sense outputs must equal its
  machine's, and the inference record must equal the union of theirs,
  earliest cycle first. The machine of several sections stops at the first
  bundle at which one of the others stops, with the stop that the
  precedence of section 6.1 picks among theirs: the decode-time stop of
  the lowest section that has one, if any, and otherwise the first step
  stop with chip i of machine s counted as chip s·N + i and
  `ARRAY_NO_CHIP` after every chip. The comparison ends there. 10^4
  bundles per machine shape, in both engines.
- **Shards.** Streams from the same generator at 8,192 processors in one
  section and at 65,536 in four, with 64 to 256 bits of memory per
  processor, 10^4 bundles at every shard count allowed up to 16, against
  one shard: sense values and stop and inference records after every
  bundle, and the whole canonical state and the activity histograms
  every 256 bundles and at the end.
- **Fusion.** Streams built from LLS and LILS runs with random strides,
  tables, flags and data, and then perturbed by the engine generator: each
  bundle of a run has a small chance of having any field replaced by a
  random value, and the starting state any element replaced, so a
  perturbation reaches every field and state the generator knows rather
  than a list of admission conditions. Fused runs against unfused,
  compared as the shard streams are, the front-panel lights' items
  included, with a check that at least half of the runs were fused.
  Perturbation reaches ENC-FLD-A, so some runs carry LATCH-LED; the
  comparison then fails if such a run was fused.
- **Drain independence** (invariant I9). One stream executed draining
  after every bundle, draining only at its end and draining at random
  points, with the sense values for every cycle collected through the
  pipelines, must agree, and so must the activity histograms at its end.
- **Recording and traces** (invariants I16, I17). Two arrays of the
  engine generator's machines take the same seeded sequence of
  operations: issues of the generator's bundles, recordings of random
  registry entries, observes at the next cycle to issue with samples,
  restores of elements and of record entries, bundles that stop, and
  attachments and detachments of a text trace at random points, so that
  recordings fall both with a sink attached and without, and
  detachments both with bundles queued and without. The first array
  lets bundles queue, as run-ahead does. The second, the reference, is
  lockstep: it is observed at `CM2_ARRAY_NOW` after every issue, so no
  operation ever finds a bundle queued in it. As the sequencer's bound
  guarantees, a bundle marked `may_stop` is observed at once after its
  issue in the first array too, so no recording finds one queued. After
  every observe, and at the end after a last observe of both, the two
  records, read through `cm2_array_inferences()`, must be equal, and so
  must the stop records; each stretch of trace from an attachment to
  its detachment must be equal byte for byte between the arrays. One
  seed in four instead ends by destroying both arrays with a sink
  attached and bundles queued in the first, and the two traces must
  still be equal. The detachments with bundles queued cover the
  detach's drain through its sink, and the destructions with a sink
  attached the destroy's detach. The machines drawn have at most 2,048
  processors of 4,096 bits, since an attachment writes the changed state
  as `init` lines. 10^4 operations for each of 16 seeds under the
  default fast-path set, in both engines, and one seed under each other
  set.
- **Marks** (section 7.3). Every run checks that no bundle stops or raises
  an error without its mark, which the raise functions do on every path.
- **Time.** About 2 s for the 10^6 bundles of the default set (a mean of
  about 1,500 processors at the reference engine's measured 1.07 ns per
  processor and bundle, section 12.2, plus the packed engine and the
  comparisons), about 0.25 s for the 10^5 bundles of each other set (all
  off, and one for each fast path of the registry off, so each fast path
  registered, `array-decode-memo` among them, adds one), under a
  second for the shard, fusion and section streams, and several seconds
  for the recording and traces property, whose text traces, formatted
  line by line, take most of its time: about 12 s, within N8's 60 s
  (estimated).

### 11.5 Fuzzing

- `tests/fuzz/fuzz_testprog.c`: arbitrary bytes into the parser, then a
  bounded run (2^22 processor-bundles, at least one bundle) of what
  parses, differentially, with a text trace that must replay to the same
  bundles, state and inference record. Its seed corpus,
  `tests/fuzz/corpus/testprog/`, holds bundle lines with `group.s=`
  names: split groups that replay, and lines the parser refuses.
- `tests/fuzz/fuzz_bundles.c`: the input's first eight bytes seed the
  differential generator, which chooses the machine (size, sections,
  first chip, memory) and its initial state; the rest chooses, command
  by command, the generator's bundles, raw bundles read from the input,
  repeats of the last bundle and the points at which to drain and
  compare. Both engines run it and must agree, with the mark checks on as
  always and the reference engine decoding every record, as in the
  differential suite. Under ASan and UBSan this is the test of the index
  rule for the array (design §2.4, §12.4).

### 11.6 Sanitizers

`make check-asan` and `make check-ubsan` run the whole suite, including
the differential suite and both fuzz corpora; the array's kernels are
bit-level code, so both are required for every change to them
(`CLAUDE.md`). `make check-tsan` runs the sharded suite. Allocation
failures are injected at creation and at page commit, so the failure
rows of section 9.1 are exercised: the platform layer's test hook
`cm2_vm_inject_failure()` makes a chosen reservation or commit fail, and
the heap allocations of creation fail likewise.

## 12. Performance

### 12.1 Cost model

The real machine issues one bundle per microcycle. An ALU triple, LOADA,
LOADB and STORE, takes 4 + 4 + 8 ticks at 4 ticks per CM clock (manual
§9; companion §3.8), four clocks at 7 MHz: 571 ns, or about 190 ns and
5.25 million bundles per second on average (estimated from those cited
tick counts).

In the packed engine a bundle costs a fixed part, a part for each
section and its plane and row traffic. Measured on one thread (host
measurements §21), a bundle of the triple takes about 212 ns, plus
about 130 ns for each section after the first, plus about 1.1 ns per
64-bit word of a plane up to 16,384 processors and about 1.3 ns at
65,536. The fixed part is decode at issue and the step's bookkeeping
and tracking, of which an idle NOP's 178 to 188 ns is nearly all; the
per-section part is the selection, marks and acceptance at issue and
the step's setup, commit and tracking, which repeat for each section.
At 8,192 processors the traffic is therefore under 40% of a bundle, and
per-bundle work, not traffic, bounds the engine; at 65,536 it is about
two thirds.

With P processors a plane or row is P/8 bytes, and the least traffic of
each bundle is:

| Bundle | Reads | Writes | Bytes moved |
|---|---|---|---|
| LOADA | row, one flag | A, C, F | 5 × P/8 |
| LOADB | row, one flag | B, R, COND | 5 × P/8 |
| STORE | A, B, F, C, COND, one flag | row, one flag | 8 × P/8, plus the flipper unless skipped |
| fused LLS, per bit | two rows | one row | 3 × P/8 |

The engine moves more than the table counts. LOADA moves 8 planes and
LOADB 6 (host measurements §21), and the one-pass STORE 14 (section
6.18), so a triple moves 28 planes where the table counts 18. The build
that host measurements §21 profiles, whose STORE makes ten passes over
its range, reading A, B and F three times each and COND four times,
moves 34 for the STORE and 48 for a triple: 48 KiB at 8,192 processors
and 384 KiB at 65,536, from working sets the second-level cache holds.
At real time the table's 18 planes at 65,536 processors
are about 250 GB/s on one core, or about 32 GB/s per core over eight
shards (estimated from the table; design §13 uses these figures), the
profiled build's 48 planes 2.7 times that, and the one-pass STORE's
triple about 1.6 times (estimate). A check-bit computation costs
0.3 ns per chip (section 12.2), 146 ns per row write at 8,192
processors, so an engine that computed check bits on every write would
add about 14% to a triple's 3 × 345 ns, whose STORE writes one row; the
deviation store (section 5.5) removes that cost from clean writes and
reads.

Sharding costs one release and one barrier per run: about 1 µs with eight
spinning workers, and more than 30 µs when the workers sleep between runs
(section 12.2). Only the traffic divides among the shards. The
projections below are estimates that assume the rest of the profile of
host measurements §21 stays serial: decode at issue, on the issuing
thread, and the step's bookkeeping and tracking, on the driver's thread
after the barrier (section 6.13), about 210 ns a bundle on one section
and about 600 ns on four. The assumption overstates the serial part:
at 65,536 processors the bookkeeping includes 107 ns of step setup and
section plumbing, such as `section_begin()` and `packed_step_alone()`,
part of which the workers would do, and the parallel path's in-place
writes change the engine's commit (32 ns); a smaller serial part lowers
every projection here.

Workers spin for 100 µs after a run (section 6.13). Between the runs of
one drain they wait while the driver does its bookkeeping after a
barrier, about 82 ns × 256 ≈ 21 µs on one section and about 327 ns ×
256 ≈ 84 µs on four, inside that bound. Between drains they wait while
the driver issues the next 4,096 bundles, about 128 ns × 4,096 ≈ 0.52 ms
on one section and 287 ns × 4,096 ≈ 1.18 ms on four, past it, so the
first run of every drain wakes sleeping workers, 36-39 µs or about 9 ns
a bundle over a full queue (estimated from the same profile).

With eight shards at 65,536 processors, a run of n bundles costs about
2,000n ns on one thread and, projected, about (600 + 170)n + 1,000 ns
across spinning shards, 170 ns being an eighth of the traffic measured
on one thread there (a shard whose working set its own core's caches
hold may come nearer the 130 ns of a single 8,192-processor machine).
With spinning workers the two break even near n = 1. A run that must
wake the workers costs about (600 + 170)n + 38,000 ns instead and breaks
even only near n = 31, so for such a cold run the threshold of 16
bundles (section 6.13) is not conservative: it trades runs shorter than
16 bundles, which spinning workers would speed up, against cold runs of
16 to 30, which one thread would finish sooner. By the projection, eight
shards take a long run's bundle from about 2 µs to about 0.8 µs, and the
serial part bounds what more shards gain.

The cuts of section 6.18 shrink the fixed part and the STORE. Estimated
from the profile of host measurements §21 (`array-context`, one thread),
or measured where the basis says so, each saves about:

| Cut | 8,192 processors | 65,536, four sections | Basis |
|---|---|---|---|
| the flipper identity flags | 20 ns | 144 ns | the scan's share, measured |
| the one-pass STORE | 28 ns | 333 ns | measured on the source as built, the medians of five passes (host measurements §23.1; §23, on an earlier form of the source, 26 to 39 and 194 to 307 ns), against an estimate of 35 to 50 and 350 to 450 ns from its passes, 80 and 784 ns (derived from the profile's STORE categories) |
| bookkeeping by masks | 22 to 30 ns | 90 to 123 ns | measured, the medians of four passes (host measurements §24; its confirmation passes on the committed source, 33 and 62 to 119 ns), against an estimate of 20 to 30 and 100 to 150 ns from part of the two commits and the tracking, 56 and 198 ns measured |
| class facts per bundle | 5 to 10 ns | 90 to 120 ns | on one section, the second evaluation of the lane rules and the second walk over the actions; on four, most of the 159 ns that three further sections add at issue |
| cycle-decided inferences in the driver | 0 | 0 | the same conditions, evaluated once per section by one function |
| the decode memo | 30 to 45 ns | 30 to 45 ns | `decode_cycle()` with the cycle's clear, which the profile charges to it, 55 to 60 ns measured, for a hit of about 15 to 25 ns (estimate) |
| together | 105 to 133 ns | 687 to 765 ns | |

A bundle then takes about 210 to 240 ns at 8,192 processors, which
misses N3's 190 even if every cut gains the top of its range, and
about 1.21 to 1.29 µs at 65,536 on one thread. The serial part, issue
with the step's bookkeeping and tracking, 210 ns on one section and 614
ns on four in the profile (128 + 66 + 16 and 287 + 244 + 83, host
measurements §21), falls by the serial cuts, the bookkeeping by masks,
the class facts and the memo, to about 125 to 155 ns and 325 to 405 ns,
so eight shards would take a long run's bundle at 65,536 processors to
about 0.4 to 0.5 µs: the serial part plus an eighth of the about 890 ns
of kernels that remain. All of these but the measured rows are estimates
from one profile, taken at load averages of 5 to 13, whose categories
the cuts only partly match; each cut is measured with the workloads of
section 12.4 on the build before it and the build with it.

Sections add work at issue and in bundles whose sections differ. Issue
compares up to three further sets of cycle fields, about 20 bytes each,
with the first, and reduces each section's chip select through
`selected_chip()`; with the marks, the acceptance and the step's work
per section, each further section costs about 130 ns a bundle as
measured (above). The bookkeeping by masks takes 19 to 23 ns of it at
8,192 processors (derived from host measurements §24), and the class facts
about 30 to 40 ns more (section 6.18, estimate).
A chip select that differs between sections costs nothing
more, so the routines that leave each section's own offset in the
register, among them the backward pass's whole petit-cycle loop
(section 5.1), take the paths they would take on one section. A bundle
whose clocked sections differ is decoded once per group of agreeing
records and still shards, each shard running each section's blocks on
that section's cycle (section 6.13), so it costs the extra decodings,
not a single-thread step. Among the routines section 5.1 cites, only the
time-sharing copy's LOADIs of scratch-RAM words that differ between
sequencers are such bundles in a gang; independent partitions issue them
whenever their words differ, and shard with one decoding per distinct
record (`design-partitions.md` §6.11). An unclocked section costs
nothing: no decoding, and no worker touches its blocks. The queue holds
room for one decoded cycle per section in each of its 4,096 entries.

A recording drains the queue before it writes (section 7.1). On one
shard that costs little beyond the bundles themselves. With shards, it
cuts short the run of up to 256 bundles that the step driver would
otherwise batch across them (section 6.13): a drain that executes fewer
than 16 bundles runs them on one thread, about 1.7 µs a bundle at
65,536 processors, the execution share of the profile (1,671 ns; host
measurements §21), since its bundles were decoded at issue, against a
projected 0.5 µs across eight shards in a run of 256 (the estimate
above, without issue), and a drain more than 100 µs after the last run
wakes the sleeping workers, 36-39 µs with eight of them (section 12.2).
Host work records at every host turn on a gang, whose answered pops
record `nexus-gang-read`, and on any machine whose host reads HSTAT or
has enabled an interrupt source (`design-febi.md` §16.1;
`design-sequencer.md` §6.13). In the booted machine's copy loop the
recorder therefore drains once per host turn, 675 bundles a drain, on a
gang of two and on one sequencer whose host reads HSTAT once a turn or
has enabled an interrupt source, where one sequencer whose host does
neither drains only when the queue fills, every 4,096 (host
measurements §§16, 16.1, measured). Section 15 says why the recorder
drains all the same.

The drain that ends a trace, at a detach or at a destroy with the sink
attached, executes what is queued, at most the queue's 4,096 bundles,
once per attachment.

A UCSR0 read drains for a reason of its own. When a member of the
read's group sends its section's global lines, the read's bit 26 is
those lines at the read's cut, which `cm2_seq_sample()` takes by
observing the array at the next cycle to issue
(`design-partitions.md` §6.6). The read needs every bundle issued before
it to have executed, so the drain is the access's own, whatever the
recorder does (host measurements §16.1, measured).

An audit costs its window on the serial path, about one stepped period
for the blinking display's scan; a row match compares two rows; a quiet
repeat costs constant time per section (section 6.17). The sequencer's
`fe-idle-scan` measures them together (`design-sequencer.md` §12).
Outside a window each installer pays one test of a flag per commit;
`array-lls` and `array-sections`, before and after, show that cost on
the step's hot path.

**Bundles off the one-pass step.** A bundle the one-pass step does not
take pays the step bus by bus, whose per-chip drive slots and resolution
cost tens of microseconds a bundle at 8,192 processors and hundreds at
65,536 (host measurements §6, §25). Host measurements §25 measured
what the rule of section 6.12 moves, before and after it (Apple M3 Max,
Apple clang 21.0.0, `-O2 -g`, default fast paths, one shard, median of
5, load averages 8 to 15). Those measurements precede the lanes' fill,
which takes about 30% off the step bus by bus of a bundle whose chips
drive no lane and leaves that of a strobing STORE, whose chips drive
every lane, where it was (host measurements §§28, 28.1): a strobe's
saving stands, and the savings of the LOADA with BSEL and of SPRINT's
LBL and LBH over that step are smaller with the fill:

- *A strobe.* `cm2-bench lights-strobe`, a strobing STORE every 2
  bundles against the same mix without LATCH-LED: about 17 µs a strobe
  at 8,192 processors and 137 to 141 µs at 65,536 bus by bus; 190 to
  204 ns and 1.5 µs on the one-pass step, within the lights' budget of
  2 µs at 4,096 lights (`design-panel.md` N3). The lights' receive, the
  light inputs the one-pass STORE gathers and their clearing cost about
  as much as the scratch kernel of the fold alone, 1.55 µs (host
  measurements §5).
- *The router's llsr.* `router-llsr` takes about 10% less at both
  sizes, 48.6 to 48.7 µs against 43.8 to 44.0 µs a bundle at 8,192
  processors and 395 to 402 µs against 355 to 361 µs at 65,536: its
  LOADA with BSEL, one bundle of four, saves about 19 µs and 160 µs.
- *SPRINT's constants.* `sprint-constant` takes about two thirds less,
  19.8 to 20.6 µs against 7.0 µs a bundle at 8,192 processors and 160
  to 164 µs against 53.4 to 53.5 µs at 65,536: its LBL and LBH, two
  bundles of three, cost little beside the SOP that stores, which keeps
  its step. `sprint-transpose`, whose SOPs move lanes, is unchanged.
  With the lanes' fill, `sprint-constant` takes 13.4 to 14.5 µs and
  112 to 114 µs with `array-chips-alone` off (host measurements §28).
- *The admission.* It runs at issue, once per clocked section until a
  section refuses the bundle. In `array-lls`, whose bundles no part
  takes part in, it costs 1 to 4 ns a bundle at 8,192 processors, 0.4
  to 1.3%, and at 65,536 in four sections lies within the spread of
  the measurement, -1.1 to +3.6% (host measurements §25.1, load
  averages 7 to 9).

What the rule saves follows how often such bundles come:

| Workload | Bundles the rule moves | Host time saved |
|---|---|---|
| the idle blinking display | one strobing STORE per plane shown, about every 360,000 cycles, and none while the scan passes over rows of zeros (`design-panel.md` §12.2; research survey §65, finding 2) | about 0.3 ms a modeled second at 8,192 processors and 2.7 ms at 65,536: under 0.1% and 0.2% of the scan's 382 and 1,371 ms with active skipping (host measurements §20.2) |
| blink-sync, chosen by the user | one strobe about every 24,000 cycles, about 290 a modeled second at 7 MHz | about 5 ms a modeled second at 8,192 processors and 40 ms at 65,536: about 1.3% and 2.9% of the same scan's 382 and 1,371 ms |
| the router's llsr | its LOADA with BSEL, one bundle of four; its LOADB and STORE, which latch from the cube wires and pay the cube bus beside a one-pass step; the ROUTE's opcode entry drives the lanes and reads the router's values, and keeps the step bus by bus | about 10% of `router-llsr`'s host time at both sizes for the LOADA (host measurements §25); 23.9 to 24.2 µs of an llsr's 162 µs for the LOADB and the STORE together at 8,192 processors and 181 to 190 µs of 1.28 to 1.31 ms at 65,536, 14.2 to 15.0% of the llsr's host time (measured, host measurements §29) |
| NEWS, cube swaps and the router's wire sends | every bundle that latches on the cube wires and that the rule takes otherwise | the step bus by bus less the one pass, measured: 15.2 µs a NEWS STORE, 8.7 to 9.0 µs a cube swap's NOP and 7.8 to 8.7 µs a send under WDS 19 at 8,192 processors, 121 to 124 µs, 63 to 69 µs and 63 to 64 µs at 65,536; 11.6 to 17.5% of the replay time of the four recorded sessions replayed at 8,192 processors (below; host measurements §29; `design-router.md` §12.1) |
| SPRINT's constants (`sprint-constant`) | LBL and LBH, two bundles of three, which SPRINT's declarations admit; the SOP that stores drives the lanes | about two thirds of `sprint-constant`'s host time at both sizes against the step bus by bus without the lanes' fill, and about half against it with the fill (host measurements §28) |
| SPRINT's loads from memory in recorded sessions | its memory-bus writes beside chips that drive and write no lane, all beside NOPs in the sessions replayed (host measurements §28) | measured at 8,192 processors, with the fill, one replay each: about half of session D's host time, a third of F's and a seventh of B5's, of which the one pass about 36%, 22% and 7% after the fill; estimate over ten recorded sessions: the one pass 3.2 to 3.8% after the fill, the fill 6.4 to 10.8% (below) |
| SPRINT's transpose (`sprint-transpose`) | its 32 MB writes of every 64 bundles; its 32 MB reads drive the lanes and keep their step | measured, with the fill: 38.4 to 39.4% at 8,192 processors, 24.6 to 25.1 µs a bundle falling to 14.9 to 15.4 µs, and 38.0 to 38.9% at 65,536; 10.1 to 10.4 µs and 70.8 to 81.6 µs for each MB write over the fill alone (host measurements §28) |
| the eager SPRINT path (`sprint-lazy` off) | every bundle whose other actions move no lanes, which the settle-only action otherwise keeps bus by bus | most of a stream's host time in that configuration, unmeasured |
| the I/O system's transfers | the strobing STOREs, the block commands and the register writes of TMC's transfer loops, and its register reads on a machine without a board | a strobe's step bus by bus less its one pass, about 17 µs at 8,192 processors and 137 to 141 µs at 65,536 (host measurements §25), for each bundle of the write loop: about 1.4 s and 11.3 to 11.5 s for the 81,920 bundles of a full 8-bit frame (estimate); the board's per-chip calls remain, a cost `design-framebuffer.md` §12.1 owns, and so do the library's backplane swaps on a machine of more than one backplane, about half of whose words latch on the cube wires and pay the cube bus beside a one-pass step (section 6.12; `design-framebuffer.md` §12.1) |

The first two rows multiply the cited strobe rates by the measured
strobe cost, against the measured scan; the rows of the router's llsr
and SPRINT's constants are measured on their workloads; the rows on
SPRINT's loads and its transpose are measured on their workloads and
replays (host measurements §28), the ten sessions' figure an estimate
from three of them (below); and the row on the bundles that latch is
measured on its workloads and on four replays (host measurements §29).
In a replay of a recorded
C* session on 8,192 processors, cold boot and two small programs (host
measurements §25), the one-pass step took 89.2% of the serially
stepped bundles against 88.5% under the owner test: the rule moved
0.7% of them, 185,044 of 25,910,667. With SPRINT's loads from memory
on the one pass it takes 99.7% (host measurements §28). The transfers'
strobes, 386 of the 405 strobing words of the 6.1.04 images (research
survey §25, finding 12), run only on a machine with a framebuffer
(decision D33). On a machine without one the
default display's strobes therefore save under 0.2% of an idle machine's
host time, and blink-sync's about 1.3% at 8,192 processors and 2.9% at
65,536; the parts' bundles carry the rest of the gain.

**SPRINT's loads from memory.** A bundle in which SPRINT latches the
lanes beside chips that drive and write none takes the one pass at the
cost of the one pass, the fill and SPRINT's own hooks, which run on
both steps. The step bus by bus costs the same hooks plus its frame:
the drive slots and their checks, the resolution bus by bus and the
chips' receive. So the one pass saves the frame less the one pass and
the fill, whatever the hooks cost. At 8,192 processors in one section,
512 chips and 256 nodes:

| Term | 8,192 processors | Basis |
|---|---|---|
| the frame of a bundle no part takes part in | 13.1 to 13.4 µs; 19.0 to 19.1 µs without the fill | measured: `array-lls`'s step bus by bus less its one pass (host measurements §28) |
| the step bus by bus of a SPRINT word that moves lanes | 20.1 to 20.7 µs averaged over `sprint-transpose`'s MB writes and reads: SPRINT's hooks about 4.8 µs, the fill about 0.7 µs, the rest of the step about 13.1 µs | measured with `array-chips-alone` off; the split from one profile (host measurements §28) |
| an MB write on the one pass | about 5.8 µs: SPRINT's hooks with the accessors they call about 5.1 µs, the fill over 512 chips about 0.6 µs, the chips' pass of a NOP under 0.1 µs, before SPRINT's commit | measured: one profile of `sprint-transpose` (host measurements §28) |
| what an MB write saves | 10.1 to 10.4 µs, about two thirds of its own step bus by bus, about 16 µs | measured: twice `sprint-transpose`'s cut in the mean from the fill alone to the one pass of MB writes, under the default set (host measurements §28) |
| `array_lanes_undriven()` at issue, per clocked section | under 0.05 µs | estimated: one pass over the drivers' declarations, only in a bundle whose parts or cube sends may read the lanes; other bundles pay nothing more, since `array_parts_read_lanes()` is the loop `chips_pass_computes()` would make otherwise |

The fill also cuts the step bus by bus of a bundle whose chips drive
no lane, since one engine call per section replaces up to three per
chip: with `array-chips-alone` off it takes 18 to 21% off
`sprint-transpose` and 29 to 35% off `sprint-constant`, `array-lls` and
`array-context` at both sizes, 5.8 to 5.9 µs a bundle of `array-lls`
at 8,192 processors and 49 µs at 65,536 (host measurements §28). A
bundle whose chips drive every lane, a strobing STORE among them, reads
its rows for the fill and gains nothing per chip, and its step bus by
bus stays where it was within the measurement's spread (host
measurements §28.1).

In replays of three of the ten recorded sessions of host measurements
§27 every bundle of that record's class "part reads the lanes" takes
the one pass, each a NOP cycle; the lane-reading bundles that keep the
step bus by bus latch on the cube wires (STOREs and NOPs), are the
router's ROUTEs, whose chips drive the lanes, or are refused for
another reason, 77,772 NOPs in B5 (host measurements §28). The wall
clocks fall as follows, each replay run once per build:

| Session | Bundles of the class | Their host time before the fill (s, % of replay; host measurements §27) | The fill | The one pass of MB writes, after the fill | Both |
|---|---|---|---|---|---|
| D | 2,704,700 | 68.52 (69.2%) | 23.6% | 35.6% | 50.8% |
| F (WTL3132) | 4,858,199 | 147.13 (56.4%) | 15.7% | 22.0% | 34.2% |
| B5 | 1,818,829 | 45.32 (17.7%) | 8.3% | 6.6% | 14.3% |

The one pass saves 8.2 to 9.8 µs for each bundle it takes over in
those replays, and the fill 4.9 to 8.2 µs for each bundle the step bus
by bus took before it. Over all ten replays, whose 2,922.3 s held
11,282,179 bundles of the class and 38.3 million bundles stepped bus by
bus, that puts the one pass at 3.2 to 3.8% of their time on top of the
fill, and the fill at 6.4 to 10.8% (estimates: the other seven
sessions were not replayed, and their steps bus by bus are mostly
latching bundles and ROUTEs, whose saving from the fill is not
measured apart).

No recording of 65,536 processors replays (host measurements §27), so
the figures at that size stay estimates, which no replay can check.
There an MB write saves 70.8 to 81.6 µs in `sprint-transpose` over the
fill alone, and the fill and the one pass together take 38.0 to 38.9%
off it, as much as at 8,192 processors (host measurements §28). Since
§27's model of that size puts a larger share of each replay in
SPRINT's classes, each replay's gain at 65,536 processors is taken to
be at least its gain at 8,192 (estimate).

**Bundles that latch.** On the step bus by bus a bundle that latches
costs the step's *frame*, the drives, slots, checks and resolutions of
the memory lanes, the instruction bus and the global lines and the
gathering of the resolved lanes in the chips' receive, plus its *cube
bus*, the chips' cube drive, the cube-wire resolution and the chips'
latch. The one pass replaces the frame with a one-pass step, and adds
the fill where a send loads R; the cube bus is the same code on both
steps and costs the same. So the saving per bundle is the frame less
the one-pass step and the fill.

Host measurements §29 measured both steps on the workloads of
`design-router.md` §12.4 (`cm2-bench -r 5`, medians of five, two
passes; Apple M3 Max, Apple clang 21.0.0, `-O2 -g`, one shard, load
averages 9.5 to 19.4), the step bus by bus at master `f55f067`, with
the lanes' fill, and the one pass on it. Per latching bundle, the
workloads' LOADBs taken out:

| Bundle | Step bus by bus, 8,192 / 65,536 (µs) | One pass (µs) | Saving (µs) | Cube bus on the one pass, 8,192 (µs, profile) |
|---|---|---|---|---|
| a NEWS STORE (`news-shift`) | 24.9 / 218 to 219 | 9.7 / 95 to 98 | 15.2 / 121 to 124 | 9.05 |
| a cube swap's NOP, WDS 18 (`cube-swap`) | 18.2 to 18.8 / 152 to 156 | 9.5 to 9.8 / 87 to 89 | 8.7 to 9.0 / 63 to 69 | not profiled |
| a LOADB under WDS 19 (`router-wires`) | 27.3 to 28.2 / 230 to 234 | 19.5 / 166 to 171 | 7.8 to 8.7 / 63 to 64 | 19.1 |

The cube bus is 95% of the one pass in both profiles. Of the WDS-19
LOADB's 19.1 µs, the chips' send takes 5.75 µs, the wire outputs 5.0
µs (`forward_wires()` 3.55 µs, the value hook's checks and records
1.46 µs), the latch 3.69 µs, the resolution 3.21 µs and the cube pins'
driver check 1.34 µs, with the fill 0.72 µs beside it; of the NEWS
STORE's 9.05 µs, the latch 3.13 µs, the resolution 2.84 µs, the chips'
send 1.70 µs and the driver check 1.06 µs. What the one pass saves is
mostly the step bus by bus's driver checks of the other buses, 8.05
and 12.18 µs of those bundles there.

`news-shift` takes about 61% less at 8,192 processors and 55 to 57% at 65,536,
`cube-swap` about 47% and 42 to 44%, `router-wires` 29 to 31% and 27
to 28%. `router-llsr` takes 14 to 15% less at both sizes: its LOADB
and STORE save 23.9 to 24.2 µs of its 162 µs an llsr at 8,192
processors and 181 to 190 µs of 1.28 to 1.31 ms at 65,536, its LOADA
having taken the one pass already and its ROUTE keeping its step. With
`array-chips-alone` off the four workloads change by -2.3 to +1.4%.
The bundles no part takes part in cost a little more under the default
set in most rounds, `array-context` 0.3 to 3.5% and `array-nop` 0.1 to
8.7%, a few nanoseconds at 8,192 processors and up to 40 ns at 65,536;
the decode's added test is not the cause, which was not found.

Replays of four of the ten recorded sessions of host measurements §27
at 8,192 processors, once on each build, measured what the one pass
saves where the bundles come from TMC's software: F 17.5% of its
replay time, X5 13.3%, B 11.6% and Y 14.8%, 12.6 to 16.1 µs for each
bundle moved, every bundle §27 counted as latching with no other
refusal taking the one pass (host measurements §29; `design-router.md`
§12.1 gives the sessions one by one). The other six were not replayed.
No recording of 65,536 processors replays, so at that size the
benchmarks' savings above are the measure.

### 12.2 Numbers

The cost model's measured inputs come from scratch kernels run on the
primary host (Apple M3 Max; Apple clang 21.0.0, `-std=c17 -O2`; one
thread; inputs resident in the first- or second-level cache). Host
measurements §1 records their sources, workloads, runs and conditions,
and §2 a re-check. The figures this document uses are the first
measurement's:

- an unfused LOADB, LOADA and STORE triple: 27-30 ns per bundle at 8,192
  processors and 211-215 ns at 65,536;
- the check bits of one row, table-driven: 146 ns at 8,192 processors,
  about 0.3 ns per chip, more than the scratch triple;
- a scan of one row of the deviation store: 10 ns at 8,192 processors
  and 29-32 ns at 65,536;
- the flipper's four delta swaps: 131 ns per row at 8,192 processors,
  several times the scratch triple;
- a scalar loop, one processor at a time, with the flipper and check
  bits: 1.07 ns per processor and bundle at 8,192 processors;
- one release and one barrier of shard workers: 0.65-2.0 µs with eight
  spinning workers and 36-39 µs with eight sleeping ones.

The kernels omit write-enable masks, deviation checks, the global fold
and sense outputs. The re-check measured every kernel within or below
these ranges after a slower first run, and cheaper barriers. The
`cm2-bench` workloads of section 12.4 measure the engines themselves.
On them cm2's kernels take 4.4 to 4.9 times the scratch triple at 8,192
processors (132 ns a bundle against 27 to 30) and 6.3 to 6.4 times at
65,536 (1,352 ns against 211 to 215), in part because they move 48
planes a triple to its 18 (section 12.1), and a whole bundle, with
decode at issue and the step's bookkeeping, takes 11 to 14 times and 9
to 10 times the scratch triple. `array-lls` over 1,024 address pairs,
which walks every row, and the cache-resident `array-context` differ by
at most 4.2% (host measurements §21, measured); their STOREs differ too,
unconditional and conditional, so the pair does not isolate what rows
streamed from DRAM cost.

### 12.3 Budgets

| # | Budget | Basis |
|---|---|---|
| B1 | packed engine, one thread, 8,192 processors, `array-lls` unfused: at most 60 ns per bundle | twice the measured scratch kernel; N3 needs at most 190 ns |
| B2 | packed engine, 65,536 processors, default shards: at most 190 ns per bundle | real time (section 12.1) |
| B3 | fused LLS, one thread, 65,536 processors: at most 100 ns per bundle | half the measured unfused scratch kernel; fused traffic is a sixth of unfused (section 12.1) |
| B4 | reference engine, 8,192 processors: at most 20 µs per bundle | twice the scratch scalar loop |
| B5 | address space: rows at their power-of-two stride plus half as much for the deviation store, plus bitmaps; physical memory only for committed units | section 5.5 |
| B6 | `cm2_array_create` at 65,536 processors and 1 Mbit: at most 10 ms, touching no row page | reservation only |
| B7 | the array's suites in `make check`: at most 60 s | N8 |
| B8 | the activity count: at most 2% of `array-nop`, `array-lls` and `array-context`, at 8,192 and 65,536 processors, against the same tree without it | the project owner accepted 1 to 2% for the front panel's Activity tab; a miss leaves the histogram out (`design-panel-page.md` §12.3) |

B1, B2 and B3 lie below the fixed per-bundle cost, about 212 ns on one
thread for decode at issue and the step's bookkeeping, and B2 and B3
also below the serial work projected for four sections, about 600 ns,
which no shard count divides (section 12.1, estimate; host measurements
§21). No kernel
change, fusion or shard count included, reaches them while that cost
dominates: one thread takes about 265 to 270 ns an `array-lls` bundle
at 8,192 processors against B1's 60 (host measurements §24).
Section 6.18's cuts project the bundle at about 210 to 240 ns on one
thread at 8,192 processors, which misses N3's 190 even if every cut
gains the top of its range, and at about 0.4 to 0.5 µs with eight
shards at 65,536 (section 12.1, estimates but for the measured rows);
B1, B2 and B3
stay below the serial part the cuts leave, about 125 to 155 ns on one
section and 325 to 405 ns on four, which fusion does not cut and shards
do not divide.

A budget that a measurement misses is a design question, not a test
failure: the engine's representation or its kernels change, and this
section changes with them.

### 12.4 Benchmarks

`cm2-bench` runs these workloads, each at 8,192 and 65,536 processors:

| Workload | Bundles | Measures |
|---|---|---|
| `array-lls` | 32-bit adds over 1,024 address pairs, unconditional, flippers at the identity | the common path; fusion |
| `array-lils` | the same with constant operands | LOADI and the second fused pattern |
| `array-random` | the differential generator's stream without illegal values, its cube draws (section 11.4) among them; the stream is the generator's, so its figures compare only between builds of one generator (host measurements §29.1) | the general path and the serial path's share |
| `array-flip` | STOREs with random flip registers | the flipper |
| `array-parity` | PMODE reads and writes, half writes | the deviation paths |
| `array-clear` | LOADI then RUG-R-C over every row, twice | page commits, then steady writes |
| `array-sections` | in four sections, `array-lls` runs with each section's chip select at its own offset throughout, as the backward pass leaves it, interleaved with the time-sharing copy's pattern, a LOADI and a STORE per word with each section's own INSTR | that a chip select that differs costs only issue; bundles whose sections differ; the return to the parallel path after them |
| `array-nop` | idle NOPs over successive rows, issued one at a time | the cost of issuing a bundle that executes nothing: the idle mark and idle issue (section 6.15) |
| `array-context` | `array-lls` over 4 address pairs, whose 256 rows stay in the caches, with each LOADB's COND from flag 1, a context of one random 16-bit word, the same in every chip and neither all zeros nor all ones | the common path without DRAM traffic; the conditional STORE |

Each workload runs under the default fast-path set, with no fast paths
(the reference engine, the baseline for the packed engine), and with each
array fast path off in turn (the baseline for that fast path), at one
shard and at the default count. The report states host, OS, compiler and
version, flags, workload, fast-path set, shard count, bundles per second
and nanoseconds per bundle, the median of five runs, with the
`decode-hits` counter per bundle issued where the decode memo is on.
Changes to the kernels come with before-and-after numbers from these
workloads (`CLAUDE.md`); a cut of section 6.18 is judged by
`array-context`, `array-lls`, `array-flip`, `array-sections` and
`array-nop` at both sizes on one shard, against the cost its row of
section 12.1 estimates. The one-pass rule of section 6.12 is judged by
`lights-strobe` at N = 2 and 24,000 (`design-panel.md` §12.4),
`router-llsr` (`design-router.md` §12.4), and `sprint-constant`, whose
storing SOP drives the lanes and keeps its step
(`design-sprint-fpu.md` §12.3), at both sizes on one shard, before and
after, with `array-lls` to show that the bundles the owner test already
admitted cost no more, and by the `chips-alone-bundles` counter's share
of `serial-bundles` in a replay of a recorded session. The results go
into host measurements §25 with host, compiler, flags, workload and
baseline, and section 12.1's estimates are restated from them. The
fill and the admission of SPRINT's loads from memory are judged by:

- `sprint-transpose`, whose 32 MB writes take the one pass and whose
  32 MB reads keep their step, at 8,192 processors in one section and
  65,536 in four, on one shard, in three builds: the base, the fill
  alone and the admission, each under the default set and with
  `array-chips-alone` off. Twice the cut in the mean from the fill
  alone to the admission, under the default set, is one MB write's
  saving from the admission; the cut from the base to the admission is
  the combined gain, which also holds the fill's effect on the MB
  reads; the fill alone against the base, with `array-chips-alone`
  off, is what the fill does to the step bus by bus;
- profiles of the same workload: under the default set, splitting the
  one pass, the fill and SPRINT's hooks, and with `array-chips-alone`
  off, splitting SPRINT's hooks from the rest of the step bus by bus;
- `array-lls`, `array-context`, `sprint-constant` and `lights-strobe`
  at both sizes, before and after, under the default set and with
  `array-chips-alone` off, to show that no other bundle costs more on
  either step, a strobing STORE, whose chips drive every lane, among
  them;
- replays of sessions D, F and B5 of host measurements §27 before and
  after, with the share of SPRINT's lane-reading bundles that take the
  one pass and the CM opcodes of those that do not, classified as §27
  classified its bundles, by a patch kept in no tree.

Before each build, benchmark and replay the measuring script checks
that no test runner, `cm2-bench`, `cm2-emu replay` or `qemu-system` of
another session runs, with `pgrep -f` patterns anchored at the start
of the command line, as host measurements §27 did, and waits while one
does. The results go into host measurements §§28 and 28.1. At 65,536
processors the benchmarks are measured, and the replays' gains of
section 12.1 stay estimates: no recording of that size replays (host
measurements §27).

The one pass for bundles that latch is judged by:

- `news-shift`, `cube-swap`, `router-wires` and `router-llsr`
  (`design-router.md` §12.4) at both sizes on one shard, under the
  default set and with `array-chips-alone` off, two passes alternating,
  before and after, against the budgets of `design-router.md` §12.3;
- profiles of `router-wires` and `news-shift`
  (`research/arrayprof/xprofile.sh`), before and after, splitting the
  one-pass step, the fill, the cube pins' slot clearing and driver
  check, the chips' sends, within them the router's value hook's checks
  and records apart from `forward_wires()`, the resolution and the
  latch;
- `array-lls` and `array-context` at both sizes, before and after, to
  show that no other bundle costs more;
- replays of sessions F, X5, B and Y of host measurements §27 before
  and after, with the `chips-alone-bundles` counter. F tests the sends
  along a dimension and the frame taken from a STORE; X5, B and Y test
  the router's wire sends. Each replay must save at least half the low
  end of its estimate in `design-router.md` §12.1, F 6% and X5, B and Y
  7% of its replay time; a replay that saves less holds the change
  until the profile explains it.

The same check for other sessions' processes runs before each. The
results go into host measurements §29.

## 13. Portability

The array is C17 and reaches the host only through the platform layer
(`src/platform/platform.h`):

- **Virtual memory.** Rows, the deviation store and their bitmaps use
  `cm2_vm_reserve()` and `cm2_vm_commit()`. The page size comes from
  `cm2_vm_page_size()` (16 KiB on Apple Silicon macOS, 4 KiB on
  Linux/x86-64), so bitmaps are sized at creation.
- **Threads.** Shard workers use `cm2_thread_start()`, mutexes and
  condition variables, and C11 `<stdatomic.h>` for the run counter.
  The default shard count needs the number of performance cores; the
  platform layer provides `cm2_cpu_performance_count()` (macOS:
  `hw.perflevel0.physicalcpu`; elsewhere the CPU count) and
  `cm2_cpu_relax()`, the spin-wait hint (`yield` on arm64, `pause` on
  x86-64).
- **SIMD.** `src/platform/simd.h` gives a 128-bit vector type and the
  bitwise operations, constant shifts, loads and stores the kernels need,
  with NEON on arm64. A host without them reports `array-simd128`
  unavailable, and the 64-bit kernels run; the x86-64 port needs no change
  outside this header, and may add SSE2 there.
- **Random bytes.** `cm2-nano` names its staging directory (section
  7.6) with `cm2_host_random()`: `arc4random_buf()` on macOS and the
  BSDs, `getentropy()` in pieces of at most 256 bytes on Linux, whose
  failure the tool reports as a diagnostic.
- **Cache lines.** Shard blocks of 1,024 processors are 128 bytes of a
  plane, a multiple of both the primary host's 128-byte lines and
  x86-64's 64-byte lines.
- **Byte order.** Rows and planes are accessed only as 64-bit words with
  shifts; a node's 32-bit word is extracted by shift and mask, never by
  reinterpreting bytes, so the layout is independent of host byte order.

## 14. Dependencies

No new dependencies: the array uses the C standard library, C11 atomics
and the platform layer's threads and virtual memory.

## 15. Alternatives considered

**Each part a separately clocked component.** Design §3's rule could be
read as making the chips, the memory, SPRINT and the router separate
clocked components that exchange values only through sense-like outputs
with a latency of at least one cycle. The memory lanes are shared within a
cycle: a STORE's lanes, SPRINT's stores and ROUTE's half writes meet
on the same pins in the same cycle, and an error or conflict depends on
all of them at once. Separate components would need a latency the
hardware does not have, or a list of cross-component cases. One component
with internal phases is exact and keeps design §3's rule at its boundary
(decision D22).

**Store check bits as they are.** The packed engine would store K and
compute E on every write: 146 ns per row write at 8,192 processors,
about 14% of a triple's 3 × 345 ns (sections 12.1, 12.2). The deviation
form costs nothing on clean writes and gives the ECC-mode syndrome
directly.

**No check bits.** Assume memory is always clean and model memory errors
only when forced. Parity-mode router buffers, mode changes, half writes
and the diagnostics that test the ECC (`cmverify`, manual §18) would all
behave wrongly, and silently.

**Per-word tags instead of deviations.** Tag each word clean or explicit
and store K only for explicit words. It costs the same as the deviation
store and keeps two representations where one suffices.

**One engine.** Only the packed engine, tested by hand-written cases. It
would have no definition to differ from, against `CLAUDE.md`'s rule that
every fast path has a reference; the packed engine is itself a fast path
here.

**Stop on bits BETA marks must-be-zero.** Follows the specification to the
letter, and stops the 1991 microcode, which sets those bits in SPRINT
words (section 16.2). Ignoring them with a recorded inference keeps the
microcode running and visible.

**Sense outputs computed by the sequencer from array events.** The array
would report raw per-cycle events and the sequencer would apply
latencies. Design §4.2 places the latencies inside the array so the
sequencer depends only on sampled values; splitting them would spread the
array's timing over two documents.

**A read-data latency of 3, RDATA reloaded every cycle.** The
sequencer's read-data register would reload every cycle from the bus as
it stood three cycles before. This fits the May 1991 comments that the
data is latched on the third cycle after the read and the routines that
sample three words after their READ, and it explains EXECUTE-READ's
repeated READ, which a register that kept its word would not need. It
gives CMIS-READ-PROC-INTERNAL, which samples two words after each of its
READs, whatever the bus carried in a cycle that was not one of its READs,
which no chip drove, so that routine would read the wrong words
(section 6.10).

**A barrier for every bundle.** Run every bundle the decoder proves
node-local across the shards with a barrier of its own, and every other
bundle alone. Even a spinning barrier costs about 1 µs with eight
workers, against about 130 ns of traffic for a bundle at 8,192
processors per shard (section 12.1), so synchronization would dominate.
The eligibility rules keep the structure (unproven bundles run alone)
and amortize the barrier over runs of up to 256 eligible bundles.

**Parallel kernels that may stop.** Compute every parallel cycle into
scratch, reduce stops, then commit. It doubles the memory traffic of every
bundle for a rare event; the serial path gives the same semantics only
where it is needed.

**Scratch for every receive on every path.** The parallel path would
compute next state into scratch, as the serial path does, and copy it
into place once every receive of the range had run. Reads of the state
before the step would then hold in any order of receives, but every
parallel bundle would pay a second write of everything it writes, in
kernels whose time grows with the planes they pass over (section 12.1),
to protect reads that only an acting part makes. The parts already keep
their next state apart, so only the chips' writes need ordering, and
running the chips' receive last in its range gives the same guarantee at no cost
(section 6.1).

**Pre-images served by the accessor.** `array_step_read()` would serve
the items the chips write in the cycle from copies taken before the
chips' receive, for the items the acting parts declare they read. Any
order of receives would do, but the design would gain a declared read
set, its enforcement and a copy, a mechanism that the order of the step
driver's one loop makes unnecessary.

**A hand-written list of the stops a bundle can raise.** The marks
would come from a list kept beside the receives: a RUG write to register
21, BSEL while the router is unmodeled, cube controls, and so on. Such a
list is right only while it names every way a cycle can stop, nothing
checks that it does, and a missing entry on the parallel path is a stop
that silently does not happen. Deriving the marks from the
same action entries that the raise functions check makes the list
unnecessary (sections 6.1, 7.3; invariant I13).

**Fused kernels with admission conditions.** A fused kernel with code of
its own computes only what its pattern needs, so admission must exclude
everything else: errors, parity mode, flippers, unwritten state, each
inference, each latch the pattern does not write. Every behavior the
kernel's own code leaves out needs an entry, and a missing one makes a
fused run differ from the unfused run in exactly the cases no test
pattern covers. Running the parallel path's step functions
in interchanged loops computes everything the unfused path does, and
admission shrinks to eligibility and the pattern (section 6.14).

**An issue-time summary in canonical state.** Keeping the error mark's
summary in snapshots makes snapshots depend on when the queue was
drained, which differs between run-ahead and lockstep. The summary is
derived instead, from committed state and the bundles still queued, and
is rebuilt on restore (section 7.3).

**Per-chip written bits.** Restore would set a written bit per chip and
item, and the section's bit would be derived once every chip's is set,
so a program that initializes every chip one at a time would count the
item written without saying so. Memory rows would need a bit per chip and
row, 512 MiB at 65,536 processors with 1 Mbit, charged to the budget,
and a summary per section to keep reads cheap. A restore that sets no bit
costs nothing, and its only error is a `power-up-zero` record for an
item a restorer covered on every chip without saying so, which
`init written` states (section 6.4); a missed record, the error that
matters, cannot happen.

**Written bits from the declarations alone.** A step would set the bit of
every item its actions declare in `writes`. A declaration is a fact of
the cycle, while a load's extent can depend on the state, as a STORE's
flag write depends on COND, so the bit would hide the power-up value of
every processor the load skipped, and a later read would miss its
record.

**A reduction of COND alone.** Each step would report per section
whether every processor's COND was set, and the driver would set a
STORE's flag bit only then. That repairs the flag, but a latch under
LATCHR, a write of one half and a part's per-node rows would each need a
rule of their own; coverage serves every extent through the one store
that applies it (section 6.4).

**The chip-select register as drawn.** Model the sequencer's side of
chip selection as sheet 33 draws it, bits 11:8 through a PAL with CM
DRW, the UC ID and the board configuration, and 16 board selects decoded
from bits 8:5 [SEQSCH sheet 33; manual §5.8], with the boards' decode as
a second inference. The PAL's equations are not on the drawings, so this
adds an inference and changes no value the 1991 software uses; the flat
function of section 6.8 has one inference behind one accessor
(section 6.8).

**One design for the whole matrix board.** A `design-matrix-board.md`
would cover every board register, the configuration EEPROM, forced board
parity errors and the direct path, written ahead of plan Stage 5, with
`board.c` its first part. Cold boot needs only the status register and
the bus-parity clear, and the rest has no user before `cmverify`. The
part's hooks are the boundary either way, so the larger design would
change nothing in this document and would come before its evidence is
needed (section 7.2).

**A default chip kind.** The `chip` key would default to the Beta, the
kind whose buffer counts the 1991 constants give. A machine's chip kind
is guest-visible: the router initialization reads the serial number, and
the router registers' widths follow the kind (section 5.4). A default
would let a configuration describe a machine its author never chose, so
the key is required (section 7.7).

**One record for every section, chip select excepted.** The bundle would
carry one value of every field but chip select, and the producer would
stop when the sections' values of another field differ. The 1991
time-sharing copy gives the sections different INSTR words in the same
LOADI [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/time-sharing-uc.lisp`, copy-sram-to-memory],
so it would stop on every ganged partition, and each routine found to
form another field from per-section data would add an exception: a list
that grows with each reading of the microcode.

**Fields classified by their source.** The field table would mark each
array-facing field as taken from the microword or formed from the
sequencer's datapath, and the generated bundle would carry one value per
section only for the second kind: chip select, MADDR, INSTR under
ARG-INSTR and the FPU instruction under FPARG-INSTR. The classification
would be generated rather than kept by hand, but the array would still
depend on it: a field formed from data that the table marked as literal
would take one value without a diagnostic. Nor would it cover sequencers
on different paths, whose literal fields differ too. A record per section
needs no classification by source, follows the wiring, in which every
sequencer drives its own section, and costs a comparison at issue
(section 12.1). The one division it makes, chip select apart from the
cycle fields, follows what a field means rather than where it comes
from, and a field put on the wrong side fails where the decode is
written: a decoder that receives no section cannot give a field a
meaning that depends on one (section 5.1).

**Records compared with chip select excluded.** Keep one record type,
and give the grouping an equality that skips chip select, so that
sections whose chip selects alone differ share a cycle, as the backward
pass needs (section 5.1). The decode would still receive the whole
record and could read chip select, and a cycle that did would carry the
first section's value into every section that shares it; only review
would catch it. Splitting the record gives the decode an argument type
without chip select, so the shared cycle cannot depend on it, by
construction.

**Per-section INSTR only where a cycle uses it as data.** The bundle
would carry INSTR per section for LOADI's data alone, which the
time-sharing copy needs, and the producer would stop on any other
difference. It is the smallest change that runs the routines section
5.1 cites, and it is the same list with one more entry (section 5.1).

**Ganged time sharing out of scope.** Keep one record for every section
but chip select, and state that the time-sharing copies stop on ganged
partitions. It costs nothing in the array and gives up a function of the
1991 software on every ganged partition (section 5.1).

**Charging pages as they are committed.** The array would charge each
host page to the budget when a write first commits it, so that a machine
holds only the memory its guest touches. Budget exhaustion would then be
a run-time event at a data-dependent cycle, with a failure path in the
write funnel of both engines and every path, and a run could fail
partway for memory. Charging in full at creation fails a machine that
cannot fit before it runs (section 5.5); the address space is reserved
either way, and host memory still follows the commits.

**A sparse deviation store.** A hash map of deviating words would use less
address space, but it grows with guest behavior, which needs run-time
budget charges and failure paths; the dense store's cost is address space
only.

**Measurements kept in this document.** The scratch-kernel numbers and
the RDATA count would stay in sections 12.2 and 16.2 as dated
measurements. A design document describes the target design and changes
when the design does, while a measurement is a point-in-time record that
is re-measured rather than edited (`CLAUDE.md`); one document holding
both mixes the two. The measurements live in the research record
[host-measurements.md](host-measurements.md), which sections 12.2 and
16.2 cite.

**An array-owned view.** `cm2_array_observe()` would return a pointer to
a view kept inside the array, valid until the next call that issues,
observes or restores. When the array refills that storage, a pointer
kept from an earlier observe equals the current one, so the array cannot
tell a stale view from a fresh one. A handle the caller holds, carrying
the number of its observe, makes staleness one comparison (section 7.1).

**Snapshot references in text traces.** A trace that starts after
power-up would name a snapshot by SHA-256 instead of carrying the state
as `init` lines. The snapshot would hold every part's state, but a text
trace would need a second file and the snapshot format to replay. The
binary trace format of `design-snapshot.md` works that way, and text
traces stay self-contained (section 5.9).

**Test programs as C.** Unit tests in C can drive the array, but traces
could not replay as tests, design §4.3 calls for a text format, and
pinned historical behavior is easier to review as a short program with a
`cite` line.

**Each part records the provenance's inferences it exercises.** A part
that reads MADDR or INSTR would call `array_record()` where its result
uses a marked value, as precisely as its model allows. Every part's
design would have to carry the rule, and a part that forgot it would
drop records silently; the parts' decodes take the whole cycle fields,
so nothing would show which parts read what. Recording in the step
driver from `bundle_fields.c`'s reader lists, which the decode's copy
enforces, costs the over-records section 5.2 lists.

**Per-cycle use declarations for parts.** Each part's action would
declare, per cycle, the marked values its result uses, as it declares
its stops and buses, and the driver would record from that. It would
remove the last two of section 5.2's over-records, but the declaration
would be one more thing each part must keep right in every cycle, with
no check: a stop or a bus outside a declaration fails the array when it
happens, while an undeclared use of a field happens silently. The
static list is enforced by construction, since a field outside it never
reaches the part.

**The inference masks among the cycle fields.** Keep `provenance` and
`inferred` in `cm2_cycle_fields_t`, decode them with the rest and record
from the shared cycle. Sections whose words drive identical values but
mark differently, as when one word reloads the MADDR value it already
holds, would stop sharing a decoded cycle, though they differ in nothing
the hardware drives. Every part's decode
would also receive the masks, which are no hardware value. Keeping them
beside the chip select, per section, outside the cycle fields, makes the
grouping depend on the hardware values alone, by construction.

**A recording accessor for the row.** Take `row` and `row_aliased` out
of the decoded cycle parts read, and give parts `array_step_row(step)`,
which returns the row and records the use of MADDR. It would record
exactly where a part reads the row, but it adds a second way of
recording MADDR's use beside the declarations, and the chips' step
functions would need the row by another path. Leaving the row idle in a
cycle whose declarations touch no memory gives the same guarantee, that
a part reads MADDR's row only where the step driver records the use,
with no accessor, as the decode copy leaves unlisted fields idle
(section 5.2).

**Recording without draining.** The recorder would write the entry at
once, at the next cycle to issue, leave the queued bundles queued, and
drain only for an attached trace, whose lines are ordered. The record
keeps each inference's earliest cycle, so the order of its writes would
not change it, and the one reader's refusal while a bundle is queued
(section 7.4) would keep every read after the queued bundles had
recorded. In the booted machine's copy loop it lets a gang of two, and
one sequencer whose host reads HSTAT once a turn or has enabled an
interrupt source, drain only when the queue fills, every 4,096 bundles
instead of every 675 (host measurements §16.1, measured with a build of
that recorder): 33 drains instead of 200 in that measurement's 135,000
slots, about 0.12 fewer drains per 100 slots. No host-time gain from
those saved drains has been measured that would justify the mechanism,
and the design's correctness would rest on more than the draining
recorder's:
that the entry's cycle is the one a drain would give, and that every
bundle queued ahead of the entry executes, which needs the sequencer's
bound checked at every recording from an exact count of queued bundles
marked `may_stop`, kept beside the queue's length at every issue,
drain and discard. Rejected: a mechanism and an argument for a gain no
measurement has shown. It stays open if a host-heavy program on a large
machine, whose recordings cut the step driver's sharded runs (section
12.1), measures a gain.

**Entries that wait behind the queued bundles.** The recorder would put
each entry, with the next cycle to issue, in a ring behind the queued
bundles, and the drain would write it once the cycle count reached that
cycle, so that a traced array would not drain either. A host can record
any number of times between two drains, so the ring needs a bound, and
the one that fits is the registry's size, a slot per inference. A ring
so bounded has no slot for an entry whose inference the ring already
holds, or the record holds, at an earlier cycle, and must drop it. Such
an entry changes no record, but a draining recorder's trace shows it, so
the trace would equal a draining recorder's only if every recording, in
run-ahead and lockstep alike, wrote its line just when it changed the
record. A stop would also need a rule for the entries behind it, and a
failure another. That is a structure and four rules to spare drains
for which no host-time gain has been measured (above).

**Skipping entries the record already holds.** The recorder would return
at once when the record holds the inference at a cycle no later than the
cycle count, which no queued bundle can change, and drain otherwise. It
would drain once per inference in a run instead of at every recording,
and every recording would have to write its trace line only when it
changes the record, in lockstep too, so that the entries run-ahead
skips match: a rule on the trace to spare drains for which no host-time
gain has been measured (above).

**A detach that leaves the queue alone.** The detach would only remove
the sink, and a trace would end at the last drain before it. The
bundles still queued would then execute untraced, or be discarded by a
destroy, though a lockstep run traces them, so a trace and its replay
would depend on run-ahead: a LOADA from unwritten memory issued just
before the detach would be missing from the trace, and `power-up-zero`
from its replay's record. Refusing a detach while bundles are queued
would keep traces equal but make every caller observe first, and a
refused detach in a cleanup path would leave attached a sink whose
state the caller is about to release. Refusing to destroy an array
with a sink attached would add one more step that every caller,
cleanup paths included, must remember. Draining in the detach, and
detaching in the destroy, makes the end of a trace a boundary that no
caller has to arrange (invariant I17).

**Queue entries that point at memo entries.** A hit would store a
pointer in the queue entry instead of copying the decoded cycle, saving
the copy, about 10 ns (estimate). A slot could then be replaced only
when no queued bundle points at it, which needs each slot's last issue
cycle, a replacement rule that skips slots still queued, and a decode
into the queue entry when every candidate is; per-bundle members such as
the selections would move out of the decoded cycle. That is a lifetime
protocol between issue and the drain to save part of a hit's cost. The
copy makes the queue entry the owner of its cycle, so no slot's
replacement can reach a queued bundle (section 6.18).

**A faster decode instead of a memo.** Walking the bundle fields through
a table instead of a getter with a switch, and a smaller decoded cycle,
would cut `decode_cycle()` without a cache: perhaps 20 to 30 ns at
8,192 processors (estimate: the owner walk takes 4 to 5% of a bundle and
the clear 2.6%, host measurements §21), against the memo's 30 to 45
ns. The two combine rather than compete: with the memo the decode's
cost matters only on a miss, and a smaller cycle makes each hit's copy
cheaper (`TODO.md`).

**A memo of one entry.** Comparing a record with the previous one alone
needs no table, but an LLS loop alternates three records and a scan
six, so it would never hit in the loops that matter.

**LOADI's data outside the key.** A LOADI carries its constant in
INSTR, so in an LILS loop one record in four misses. Setting INSTR aside
for LOADI as MADDR is set aside would make those hit, but INSTR, unlike
MADDR, reaches the decoded cycle in more than one member and is read by
parts' decode hooks, so the exclusion would rest on a list of what reads
it under LOADI rather than on a type; a miss costs about one copy more
than decoding, a few nanoseconds a bundle of an LILS loop (estimate).

**Class facts stored in the decoded cycle.** The static decode could
compute the facts of every select class the cycle's opcode can select
and store them in the cycle, so that the memo would serve them with the
rest of the decode. Each decoded cycle would grow by about 80 bytes,
the three classes' entries, part masks and facts with the cycle's own
mark facts, which is about 1.3 MB more queue on four sections, to save
on one section the one walk that issue makes per bundle, about 5 to 10
ns (estimates). A measurement of the memo that put the walk well above
that would reverse the choice.

**Configuration pointers that installers keep apart from state.** The
array could keep each part's configuration pointer and require every
installer to pass NULL or storage apart from the part's state, as the
machine layer, the router and SPRINT each would. The decode's purity
would then rest on that list of installers, and on test parts never
changing their configuration, and each part added would extend the
list. The frozen copy holds whatever an installer passes, for a few
tens of bytes per part at creation (section 6.18).

**One step over the sections that agree.** Sections that share a cycle
and a select class could run as one range, saving the per-section setup
and commit work that four sections repeat. Every per-section output, the
staged write, the coverage, the dirty bits, the section-wide latches,
the global lines by section half and the sense pipelines, would need a
merged form beside its per-section one, and the parallel path already
divides a step across shards rather than sections; the cost moves into
special cases the engines do not otherwise have.

**A constant fill where no board can drive a line.** On a machine
without a board, and in every section but the board's, every I/O line
stays released, so LOADA could store 0 into every I/O latch and 1 into
every I/O-from-pin field there instead of reading the line array. It
would save the read of 128 words a LOADA at 8,192 processors and 1,024
at 65,536. It needs those sections' lines to stay released by
construction: the read entry already releases every line outside the
board's bank, and the item writer would have to refuse a driven line in
a section no board can drive, so that neither a restore nor a test
program's `init` could leave one. The constant form would then be a
fast path with its own off switch, whose reference is the read. The
read is estimated at under 2.5% of a LOADA at 65,536 processors
(`design-framebuffer.md` §12.1), so the design holds the constant form
until `array-lls` shows the read past that design's budget (§12.2).

**Rows written in place on the serial path.** The STORE could write the
row instead of the staged row and spare the commit's copy, but a step
can still stop after the chips' receive, and memory must then be as it
was (section 6.1), so the write would need an undo; the parallel path,
whose bundles cannot stop, writes in place (section 6.13).

**A set-associative memo.** Two or four entries a slot would keep a
loop's records from evicting one another. With 256 slots, two of a
loop's six records share a slot with a probability of about 6%
(estimate, the birthday bound), which costs that loop two misses a
period, so a replacement policy does not pay for itself.

**Judging each action by its declaration.** The admission would walk
every action of a section and require each one not the chips' own, by
its `use`, to drive no bus, take no per-node rows and read no memory,
and the one pass would run the cube bus where some section's chips
declare the cube pins. It restates, from the actions, conditions the
step bus by bus decides elsewhere, and the restatement omits one: the
bundle-level condition `resolve_cube()` tests, that the bundle latches.
Under CUBE-CNTL 7, which latches while no chip sends, no action
declares the pins, drives anything or reads memory, so the alternative
would neither run the cube bus nor refuse the bundle, and the chips'
latch would read pins that never resolved. The design reads that
condition through `latching`, which sets `cube_bus` (*Bundles that
latch*, section 6.12). Negating or running the step's own predicates,
through its own functions, cannot miss a condition the step tests.

**Latching bundles by a step of their own.** A third step function
would take the bundles that latch: the chips' pass, then a packed cube
drive, resolution and latch. It duplicates the one pass's section loop
and gives the cube bus a second definition, where running the cube pins
through `step_bus()` inside the one pass reuses both. The packed form of
the cube bus is a fast path of its own, which `design-router.md` §15
weighs and defers.

**The owner test with the lights added by name.** The admission would
keep the owner test and admit strobes as a named exception. It changes
about half as much code, but it keeps a list of owners: the router's
value reads and register writes, SPRINT's words without lane traffic
and the matrix board's LOADIs stay bus by bus for no reason the step
gives, and an I/O part would need an entry of its own. An entry names
an owner, not an action, so an owner with one action that drives a bus
would admit that bus too.

**A cheaper step bus by bus.** Resolving each lane group per range from
the engine's rows, and clearing only the slots a bus uses, cuts every
bundle that keeps the step bus by bus. The fill is that per-range read,
and both steps use it. Clearing only the slots a bus uses is worth
doing for the bundles in which a part drives a bus, but a bundle in
which no other owner drives one would still pay the chips' slots and
their overlay chip by chip, which the one pass does not, so it
complements the rule rather than replacing it. For SPRINT's loads from
memory the step bus by bus would still clear and check six buses'
slots, walk three lane groups chip by chip and gather the lanes back
for the chips' receive, where the one pass pays the fill alone.

**SPRINT's loads kept off the one pass.** The admission would keep
refusing every bundle in which a part reads the lanes. It is the
smallest rule, but those bundles took 10.6% of ten recorded sessions'
host time, 69.2% of session D's and 56.4% of F's (host measurements
§27), and after the fill their one pass saves a further 35.6% of D's
and 22.0% of F's (host measurements §28), an estimated 3.2 to 3.8% of
the ten sessions' (section 12.1), for the price of one class fact and
one bundle-level test beside the fill both steps use.

**A fill of the one pass's own.** The one pass would fill the lanes
through an engine operation of its own, beside the per-chip
`stored_word()` that `resolve_memory()` calls, both built on one
per-chip function. The two steps would then reach the stored word by
two paths, equal only while both engines keep the shared function; the
reference engine's operation would serve the packed engine's one pass
alone, and the step bus by bus would keep its engine call per chip and
lane group. Filling the lanes for both steps deletes the per-chip
operation from both engines' tables instead, and the equality rests on
the one fill function both steps call, not on two engine operations
kept equal by a helper they share.

**A run that ends at a write that may deviate.** The parallel path
would end a run after any bundle whose write may deviate, so that no
later bundle of the run reads a row before the driver records its
deviation. That splits every run in parity mode into runs of one
bundle, and keeps the shards' deviating-write flags and their
reduction. Setting the may-deviate bits before the run, from the
counts issue already keeps, deletes both (section 6.13).

**Lanes served from the row by the accessors.** In a one-pass bundle
`array_step_node_words()` would copy a range's node words from the
packed row and its syndromes from the deviation bytes, skipping the
check bits that the fill computes and the accessor then cancels. It
would cost a few tenths of a microsecond less per bundle at 8,192
processors (an estimate), but each lane accessor would gain a second
source, equal to the resolved lanes only by the identity
Δ = K XOR E(D) holding through two computations, and any lane
accessor added to the three would need its twin. The fill keeps one source
for every accessor.

**Admission and fill per section.** A section whose part reads the
lanes would take the one pass when its own lanes carry the stored word,
whatever the other clocked sections drive, and the fill would cover
only such sections. Every lane accessor would then test a per-section
resolved mask, and a part whose reach crosses sections could read a
section whose lanes the one pass never resolved, so the rule would
have to know the parts' reach. The bundle rule loses only bundles whose
records differ between sections in that way, and records differ only
where sequencers follow different paths or carry their own LOADI
constants (section 6.13).

**The parts' receives after the chips' pass.** The one pass would run
the chips' pass first, so that their drive of the lanes is known
before the parts receive, and SPRINT's loads beside a STORE would
qualify too. The equality argument of section 6.12 rests on the parts
receiving before the chips on both steps: the chips' settling of the
step's errors sees every part code, and the parallel path writes chip
state in place after the receives. Changing the order would rebuild
that argument for a share of SPRINT's loads that host measurements §27
calls the minority.

**SPRINT's stores in one pass.** The one pass would call SPRINT's drive
hook, derive the check lanes from its words, resolve them and write
them through the funnel. That is the lane resolution of the step bus by
bus written again for one driver, for bundles that take 2.7% of the
slow path's host time over the ten replays of host measurements §27,
6.1% of session F's replay; the gain does not pay for a second
resolution.

**A part's drive of the instruction bus in one pass.** The one pass
would call a part's drive hook for the instruction bus, which one driver
per section resolves, and settle it beside the chips' word, so that a
read of a board's or the I/O system's register took one pass too. It
brings back a drive phase and its check of the declared drivers for one
bus, for reads that cold boot makes a few times and that the I/O
system's register polls make often; section 16.3, question 7, keeps it
open until those polls are measured.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| without the matrix-board part, every cold boot stops at its fourth step, which clears each board's bus parity with a LOADI at chip-select bit 12 (manual §16.4) | certain | high: plan gate G2b cannot pass | the bounded part of section 7.2 models the status register and the bus-parity clear; plan Stage 5 lists it among the needs of G2b; the board's other functions stop and name themselves |
| the board-status inference is wrong, or cold boot uses a board function the bounded model stops on | medium | cold boot reports a board fault or stops | `board-status` is recorded at every status read; a stop names the board, by its first chip, and the action; `design-matrix-board.md` extends the model (section 7.2) |
| the read-data latency or its hold is wrong | medium | slice reads return the wrong word or all ones | labelled inference `read-data-timing`, recorded at every sample whose value depends on it; one constant and one pipeline function to change; the CMIS and Paris slice-read routines, run on the sequencer model, pin it |
| the error latency of 3 is wrong by a cycle | medium | traps and status bits arrive a cycle early or late; diagnostics that time them misbehave | labelled inference `error-sense-path`, recorded whenever it matters; one constant; the 1991 trap and error diagnostics, run against the sequencer model, pin it |
| the processor boards decode chip-select otherwise than by physical address, or a section's value reaches another section's chips | low | a READ or LOADI reaches another chip, or none, a section's bus carries a word the model reads as 0xFFFF, and a status read's cs bit differs | labelled inferences `chip-select-decode`, `chip-select-unmatched` and `undriven-bus-ones`, recorded wherever the selection decides an observable value; `selected_chip()` is the one place to change; every 1991 routine computes its values this way, and cold boot's chip-offset probe works only if each section answers for its own chips alone |
| ganged sequencers take different branches on their own section's data, as cold boot's chip-offset probe and the router's backward pass can make them do | certain on ganged partitions; none on one section | medium: the sequencer model must follow each sequencer between synchronizations | the array runs whatever records the sections receive, so it needs nothing more (section 7.3); `design-partitions.md` §6.7 keeps every core executing on its own record and stops a gang whose FIFO lines would differ (section 16.3, question 2) |
| a part whose wiring joins sections behaves otherwise when the sections run different cycles | low | cube transfers or router traffic between sections differ from the hardware's in bundles whose sections differ | the cube wires follow the rule that already holds between chips of one section (section 6.1); the sections-as-machines test pins the chips and per-section parts (section 11.4) |
| SPRINT's stores carry check bits other than the chips' ECC code | low | chips that read SPRINT's data in ECC mode raise memory errors the hardware would not | `design-sprint-fpu.md` §6.7 takes the chips' code, inference `sprint-check-bits`, recorded on every SPRINT store, from SPRINT's check-bit pins and the 1991 words that load SPRINT-driven lanes in ECC mode; its actions declare `ecc_check_lanes` (section 6.6; section 16.3, question 3) |
| `cmverify` or a configuration tool uses the configuration EEPROM, forced board parity errors or the direct path | high | the run stops at the first such bundle | the stop names the part and the action; the 6.1.04 image uses CM-RW in 12 words and MATRIX-PARITY-ERROR in 3, and the host code reaches the EEPROM through generic READ and LOADI routines with computed values, so a count of image words understates the use (section 16.2); `cmverify`'s scratch-RAM and timer-trap groups, and basic routing up to VP ratio 256 at 8,192 processors and 64 at 16,384, reach none of these functions (research survey §56); `design-matrix-board.md` covers these functions before `cmverify` runs (section 7.2) |
| the cube-wire timing of section 6.9 is chosen wrong | medium | NEWS moves shift data by one cycle | settled in `design-router.md` from the standard NEWS sequence and the 1991 NEWS microcode, pinned by a test |
| the boards decode the MADDR lines otherwise than lines 0 to m − 1 of a 2^m-bit memory, or SPRINT's RAS/CAS register reaches other lines than the wiring table gives | low (inference, strong): the sequencer's rearrangement is recovered from TMC's MADDR test, and under the model's wiring the sequencer and SPRINT agree on every pin of a 1,048,576-bit memory (manual §5.3; research survey §23) | data lands at other rows; cold boot sizes a memory wrongly | `memory-address-alias` is recorded where a result uses a row whose lines above the installed size were set; `memory_row_index()` and the one wiring table are the places to change (section 5.5; `design-sequencer.md` §6.7) |
| a LOADI reaches a matrix board's register 0, and the board does something with it other than nothing, such as clearing its bus parity or writing its configuration EEPROM (inference `board-status-loadi`). Two sources issue one: on a machine of 128 boards, cold boot's search for the highest chip, a LOADI and a STORE of 0x88 at chip select 0x1000, matrix board 0's register 0 (research survey §55); and after `cmverify`'s hot-board check, every routine that issues a LOADI without loading the chip-select register, at the last board the check read (research survey §56) | low: no 1991 source read aims a write at register 0 (research survey §55), the EEPROM's write needs an NVM enable that cold boot's sequencer register 2 does not hold, and `cmverify`'s manual page prints a run with the check on a real machine whose later groups all report 0 errors (manual §18; research survey §56, finding 9) | none on what cold boot computes, whose limit is 4096 less the offset whatever the read back answers (manual §16.4); after `cmverify`'s check, a board state the model leaves out could change what its later tests read, which the manual page's run argues against only weakly (research survey §56, finding 9); a later status read could differ by a cleared parity error, which the model never sets | `board-status-loadi` is recorded at every such LOADI, so a run that rests on it says so; `tests/array/board-high-chip-probe.cm2t` pins cold boot's write and its read back |
| the audit misses a change a commit makes, or the row match matches a row the step or the marks read differently | low | a quiet repeat leaves a state issuing the copies would not; active skipping departs from stepping | the audit compares every kind of the item table inside the installer that installs it, by a rule per kind the build requires (section 6.17); the owner test admits only the owners whose state the commit installs; each engine compares rows beside its own per-row storage; the differential suite checks every audited window against the canonical walk after each bundle; `array-quiet-repeat` off issues and audits every copy, and the sequencer's pair compares the two (invariant I18) |
| an action entry or a part declares less than it can do | low | on the serial path a raise outside the declaration; on the parallel path a raise in a cycle believed unable to stop | both fail the array with `CM2_ERR_INTERNAL` naming the bundle and the action (invariant I13); test parts with wrong declarations pin that behavior; the differential suite runs the reference engine on the same streams |
| the packed engine misses budget B2 at 65,536 processors | certain without further work: eight shards take a projected 0.8 µs a bundle there, against B2's 190 ns, and the serial part, projected at up to about 0.6 µs, bounds what more shards gain (section 12.1, estimates; host measurements §21) | slower than real time on every machine size | per-bundle work, not traffic, bounds the engine (host measurements §21): decode at issue and the step's bookkeeping take about 210 ns of every bundle, 60% at 8,192 processors, and run on the driver's thread, so they also bound what shards gain; at 65,536 the kernels take 68% and move 2.7 times the cost model's bytes, a STORE making ten passes (whether that traffic or their instruction count bounds them is an inference); `array-lls`, which streams its rows from DRAM, and the cache-resident `array-context` differ by at most 4.2%. Mitigations: the cuts of section 6.18, after which the serial part is projected at about 325 to 405 ns on four sections and a long run's bundle at about 0.4 to 0.5 µs with eight shards (section 12.1, estimates); then fused kernels and more shards, which leave the serial part, so B2 also needs the per-section work at issue and in the commit cut further |
| the decode memo hits less often in real microcode than in the loops its estimate assumes | medium: a LOADI's constant and each section's own data vary INSTR between records, and an FPU loop's literals vary `fp_instr`, although the blinking display's scan issues six records apart from MADDR (research survey §65, finding 4) | a miss costs about one copy more than decoding, so the memo's gain shrinks toward nothing on records that never repeat | the `decode-hits` counter in every `cm2-bench` report (section 12.4); the stepped-slot workloads of `design-sequencer.md` §12 measure real loops; `array-decode-memo` off restores decoding every record |
| a decode reads something its key does not hold, or writes a pointer into its own cycle | low: the static decode sets MADDR to 0 and reads only the fields, the heard bit and the parameters, and a part's decode reads only its own fields and the configuration the array froze at creation (invariant I19) | with the memo on, a hit serves another record's decode | the differential suite's reference machine decodes every record (section 11.4); the memo unit tests replace slots whose cycles are still queued; the frozen-configuration test (section 11.2) |
| a cut of section 6.18 gains less than its estimate | medium: the profile's categories only partly match the cuts, and it was taken at load averages of 5 to 13 (host measurements §21) | the projections of sections 12.1 and 12.3 are optimistic | each cut is measured before and after on the workloads of section 12.4, and section 12.1 changes with the numbers |
| the one-pass STORE is slower than its passes for some shape, such as random flippers, whose flip the profiled build's passes run as a scalar loop | low | `array-flip` or `array-random` slower | the one pass flips every word of a block whose flag is clear without a test per word, so its loop stays vectorized (section 6.18); measured, `array-flip` gains 14 to 23 ns at 8,192 processors and 273 to 336 ns at 65,536, and `array-random` takes 3.4% less to 1.8% more (host measurements §§23, 23.1) |
| the step bus by bus gains a hook call or a resolution rule the admission does not see, or a part's receive reads something that differs between the two steps | low: the admission negates the step's own predicates through its own functions, the settle functions and `step_bus()` are shared, while a part receives in the one pass no bus a part can read is resolved but the memory lanes, which both steps fill through one function and only where no clocked section drives or writes one, and both steps keep the state before the step until the commit (section 6.12) | an engine pair diverges, or a run differs with `array-chips-alone` on and off, in a bundle where another owner acts | the hook-observation test and the lane-gate tests (section 11.2); the engine pairs, which mark a diverging bundle admitted beyond the owner test (section 11.4); SPRINT's differential suite; `array-chips-alone` off takes every bundle bus by bus |
| the one pass gives a part other lanes than the step bus by bus resolves: a lane driver reaches `resolve_memory()` without `declares_bus()` naming it, `resolve_memory()` raises a lane stop on a predicate `array_lanes_undriven()` does not test, a third function writes `step->data` or `step->check`, or the fill misses a clocked section | low: both steps fill the lanes through one function, `resolve_memory()` reads only the drivers `check_drivers()` names from `declares_bus()` and raises only on the write enables the admission tests, and the fill covers every clocked section before any receive (section 6.12) | an engine pair diverges, or a run differs with `array-chips-alone` on and off, in a bundle in which SPRINT loads from memory | the pinned SPRINT cases on both steps and the cross-section test part (section 11.2); the engine pairs' floor and mark for SPRINT's memory-bus writes (section 11.4); SPRINT's differential suite; `array-chips-alone` off takes every bundle bus by bus |
| the fill writes past the machine's chips on a machine with a partial block | low: the fill takes its bounds from `array_range_chips()`, and each engine refuses an end beyond its chips | a host write outside `step->data` or `step->check`, which a guest's SOP beside a NOP would reach | the stored-words test's 32- and 96-processor shapes with guard entries, under AddressSanitizer (section 11.2) |
| the fill slows the bundles that keep the step bus by bus: a chip whose lanes are all driven reads its row, which it does not otherwise | low: one engine call per section replaces up to three per chip; measured, the fill costs about 0.6 to 0.7 µs at 8,192 processors, takes 18 to 35% off the step bus by bus of bundles whose chips drive no lane, and leaves a strobing STORE's, whose chips drive every lane, within the spread of the measurement (host measurements §§28, 28.1) | `sprint-transpose` or a replay under `-n array-chips-alone` slows after a change to the fill | `cm2-bench` with `-n array-chips-alone`; a section whose chips drive every lane could skip its fill, a test on the chips' declarations |
| the one pass of SPRINT's loads gains less in sessions other than those measured: more of SPRINT's lane reads come beside STOREs or RUG reads, or a session's frame is smaller than the benchmark's | low: in the replays of D, F and B5 every bundle of host measurements §27's class takes the one pass, each beside a NOP, and the gains match `sprint-transpose`'s per write (host measurements §28) | a session's gain falls short of section 12.1's estimate | the estimate over the ten sessions rests on three replays (section 12.1); the mechanism is one engine operation, one driver function both steps call, one class fact and one bundle-level test, so little is lost if it gains less |
| a latching bundle on the one pass differs from the step bus by bus: the cube drive reads something the one pass has not settled when the cube bus runs, such as lanes a send needs under a condition `array_cube_send_reads_lanes()` does not test, or the chips' latch sees other pins or other post-load latches | low: the cube bus is `step_bus()` on both steps, run before every receive; its only bus input is the lanes, which the lanes' own check refuses before the fill; the latch is `receive_section()`'s on both steps (section 6.12, *Bundles that latch*) | a NEWS step, cube swap or router send moves other bits, or the array fails with `CM2_ERR_INTERNAL` at a latching bundle | the latching pinned cases and the unit-scale pair, the router's wire sends among them; the cube send's lanes test; the engine pairs' latching floors and divergence mark (sections 11.2, 11.4); `array-chips-alone` off |
| the sequencer's `may_stop` bound fails, so a recording's drain meets a stop | low: the slot that issues such a bundle drains it at its own end (`design-sequencer.md` §6.14) | the run fails with `CM2_ERR_INTERNAL` at the recording | the recorder's check of the stop its drain meets (section 7.1); the run-ahead pair (`design-sequencer.md` S5) |
| a caller reads the inference record through `cm2_array_inferences()` at a point where bundles can be queued, without observing first | low: a reader needs the observe in any case, for the entries of the bundles issued before it (decision D7), and outside `array.c` no other way to read the record builds (section 7.4) | the process stops through `cm2_fatal()` at the first such read: a crash, never a record that differs from lockstep's | the tests run with run-ahead on, so such a reader stops the first test that reaches it; the read-with-a-bundle-queued unit test (section 11.2) |
| a caller releases a sink's state, such as closing a text trace's stream, and then destroys the array with the sink still attached, whose drain calls the sink | low: the runner and the test rig detach before they release the sink's state, and the contract ends an attachment only at a detach or a destroy (section 7.1) | a use after free in the host, in a test or tool, never through guest input, since only restricted callers attach a sink | the sink's lifetime stated in its contract in `include/cm2/array.h`; every caller in the tree runs under AddressSanitizer in `make check-asan`, which reports such a use at the destroy that makes it |
| the 1991 software's model of the chip differs from the chips | low | behavior the design takes from the 1991 definitions is wrong in the same way the software was | each such reading is listed below; the manual records that the definitions are not measurements (manual §4.3) |

### 16.2 Readings of the sources

**Inferences.** Every inference the array owns, with its evidence and
when it is recorded (section 7.4); those it records for another document
follow the table:

| Inference | Statement | Evidence | Recorded when |
|---|---|---|---|
| `power-up-zero` | latches, registers, pending errors and pipelines start at zero; memory holds zero words with valid check bits | no source gives power-up contents; the software initializes the RUG and the flags [BETA p. 26] and cold boot clears memory [TS87 p. 30] | a step reads an item whose written bit is clear in the reading section (section 6.4) |
| `instr-unused-bits-ignored` | INSTR bits an opcode requires to be 0 are ignored when set | BETA requires them to be 0 [BETA p. 7]; the 6.1.04 microcode sets them in 73 literal array words, every one of which also issues a SPRINT operation and writes memory, and the SPRINT macros take their controls from the same bits (research survey §19, findings 1-2) | a cycle has must-be-zero bits set |
| `rug-reserved-no-op` | RUG op 6 does nothing but latch CS | reserved [BETA p. 10]; the 6.1.04 microcode issues it in 58 literal words, none with a write enable or a SPRINT operation (research survey §19, finding 3) | a RUG op 6 executes |
| `reserved-flag-write` | a STORE whose FLAGW is 4 or 5 writes no flag, as one whose FLAGW is 7, and its other actions are those of any STORE; a read of either flag stays a stop | BETA marks flags 4 and 5 not writable and leaves the effect of a write undefined [BETA p. 5]; the 1991 definitions count 4 writable flags of 8 [ARC61 tape 2 `defs/beta/f6101/constant.lisp`]; TMC's 1991 chip test writes all ones, then all zeros, into flags 4 to 7 under a COND of 1, requires flags 0 to 3 unchanged after each write and never reads flags 4 to 7 [ARC61 tape 2 `diagnostics/chip/f6102/contract-flagtest.sbin4`]; the 6.1.04 microcode's PHYSICAL-OFFCHIP-SWAP-ALWAYS hands its cube dimension to PHYSICAL-NEWS-ALWAYS-INTERNAL as the mask its STOREs XOR into INSTR, so dimension 2 or 3, and 10 or 11 on a machine of 2,048 chips or more, writes flag 5 or 4 with a carry of 0, in spreads and in *Lisp's many-collisions get (research survey §61); no source says whether such a write changes anything beyond flags 0 to 3 | a STORE with FLAGW 4 or 5 executes |
| `chip-select-decode` | with bit 12 clear, a section's chip-select bits 11:0 select the chip of that section with that physical address; with bit 12 set, a READ or LOADI addresses register bits 4:0 of the section's board bits 11:5; the machine's chips have physical addresses from 0 across every section, section x's from x·P/(16S); all of it for register 2 holding the values the 1991 loader writes, each sequencer's ID its Nexus port and its processors-per-sequencer code the configured size, and the model does not read register 2 (`design-partitions.md` §6.9) | the 1991 routines compute chip-select values as physical chip addresses and board numbers and rely on the result [ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, `paris/hardware/common/f6101/common-ucode-interface.lisp`]; each sequencer keeps its own chip offset, and cold boot's probe finds it by READs that only the section holding the chip answers [ARC61 tape 2 `defs/beta/f6101/scratch-ram-defs.lisp`, `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`]; the register and its lines [SEQSCH sheets 33, 36], bit 12 as REG0 by inference (manual §5.8); register 2's ID and configuration fields drive UC ID and BOARD CONFIG into the CHIPSEL PAL, and the loader writes them to each sequencer [SEQSCH sheets 6, 33; ARC611 `etc.sun4/coldboot-paris`, static analysis] (research survey §52, findings 5, 17 and 21); the boards' decode, bits 11:9 included, and the PAL's equations are unknown (manual §22, question 15) | a READ or a RUG read of register 21 executes, or a cycle that reads COND finds it holding a LOADI's selection (section 6.8), in a section whose value names a chip or a board of the section |
| `chip-select-unmatched` | a section's chip-select value that names no chip or board of the section selects nothing in it, whether it names another section's, another partition's or none at all | the 1991 slice reads take all ones from every section but the one holding the chip, and cold boot's probe takes a word other than zero to mean that no chip answered [ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`]; how the boards decode the lines is unknown (manual §22, question 15) | as `chip-select-decode`, in a section whose value names no chip or board of it |
| `undriven-bus-ones` | a section's instruction bus that nothing drives in a READ or a register read reads 0xFFFF, on a present backplane or an absent one (decision D33) | the 1991 slice-read routines' comments say every sequencer but the selected chip's assembles all ones, and cold boot's probe takes a word other than zero to mean that no chip answered [ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`]; companion §2.11 marks it an inference; BETA gives the bus even parity to catch an all-ones word [BETA p. 7]; TMC's framebuffer presence test, its CMIOC presence test and its vertical-sync wait across a gang each work only if a register read that no board answers gives 0xFFFF, while TMC's comment says a read that selects a missing buffer board meets an unterminated bus and returns garbage, a value no source gives, which the model reads as 0xFFFF too (research survey §67, finding 7) | a read-data sample takes a word from a READ or a register read during which nothing drove the section's bus |
| `board-status` | a board's status register reads with bits 11:0 zero, bit 7 and bit 8 among them, configuration not busy, and the memory-part code of the configured size, 0 for a size without one, which TMC's decoder reports as no memory | the layout and the error mask are the 1991 software's, which counts any of bits 11:0 as a board error and bit 8 as a thermal warning (manual §5.8; section 7.2); TMC's status tester expects bits 11:0, bit 7 among them, to read 0 on a working board, skips configuration busy and computes the code from the memory size (research survey §39); bit 7's other name, DC-on, would have a powered board read 1; the model raises no board error and has no configuration memory | a READ of a board's status register |
| `board-status-loadi` | a LOADI addressed to a board's status register changes nothing on the board | two sources of one are known. The write of cold boot's search for the highest chip, at chip select 0x1000 on a machine of 128 boards, whose limit is 4096 less the offset whatever the read back answers [ARC611 `etc.sun4/coldboot-paris`, `__CMI_find_high_chip_address`; research survey §55]. And the LOADIs that follow `cmverify`'s hot-board check, which leaves the chip-select register naming the last board's status register, from routines that do not load the register, the first of them OCMI::SET-CONTEXT's [ARC611 `etc.sun4/cmverify`; ARC611 `microcode-cm2/paris-ucode.cs`; research survey §56]; `cmverify`'s manual page prints a run with the check on a real machine whose later groups all report 0 errors [ARC611 `man/CMOST/man8/cmverify.8`]. The 1991 matrix-RUG routines write registers 1 and 2 with LOADI and only read register 0 [ARC61 tape 2 `paris/hardware/common/f6101/common-ucode-interface.lisp`]; cold boot's register 2 holds no NVM enable (manual §10.3); no source gives the board's decode of a write (research survey §55) | a LOADI to a board's status register |
| `status-cs-sense` | status bit 4 reads 1 when the chip is selected in the reading cycle | BETA's comment names the field after the chip-select pin [BETA p. 16] | a RUG read of register 21 on a chip whose selection differs from its CS latch |
| `error-register-contents` | every recorded error loads the syndrome field with the cycle's syndrome; codes raised together set their bits together | BETA p. 14 has both fields written on an error, p. 22 the syndrome on memory errors; the 1991 error finder reads several bits [ARC61 tape 2 `hardware/error/f6101/find-cm-error.lisp`] | an error without a memory error is recorded, or several codes at once |
| `error-pin-enables` | the error pin of bundle k's errors follows Error-Enable and Signal-All-Errors as they stand after bundle k | BETA gives the pin's cycle, not when it samples the enables [BETA pp. 21-22] | bundle k raises an error and bundle k or k+1 writes register 19 |
| `partial-write` | WE LO writes data lanes 0-7, WE HI lanes 8-15, and check lanes are written with either | ROUTE drives one half of the memory pins, 0-7 or 8-15, and reads the other [BETA p. 9]; WE LO and WE HI from WE-CNTL [companion §3.11]; manual §4.3; nothing read places the check bits | a write with one enable |
| `route-check-lanes` | in ROUTE the chip drives its check lanes with P of the resolved data lanes, both halves | in parity mode check pin 0 carries the even parity of the memory pins and pins 1-5 copy data pins 1-5; ROUTE writes and reads memory in halves, each kept to an even number of ones so that the parity bit is always zero [BETA p. 21]; the same sentence fits a chip that drives 0 on check pin 0, which differs from P only for halves that are not even, and a chip that leaves check pin 0 as stored | a ROUTE writes memory |
| `memory-check-in-loadi` | LOADI checks the word it loads into C | memory is checked when read into the chip [BETA p. 21] and LOADI has a mode [BETA p. 9]; the pin table lists only instruction errors for LOADI [BETA p. 29] | a LOADI's check finds an error |
| `pending-error-any-opcode` | bundle k's errors are recorded and signalled whatever bundle k+1 is | BETA's NOP and unselected READ drive no error [BETA pp. 7, 29], which would lose errors the microcode follows with NOPs | bundle k+1 is a NOP or a READ that does not select the chip |
| `illegal-rug-read` | a RUG read of register 30 returns 0 and raises code 5 | BETA says writes raise the error and reads return zeros [BETA pp. 17-18]; the code's name covers reads [BETA p. 14] | a RUG read of register 30 |
| `rug-spy-writable` | RUG writes set the status register's input and global latches | BETA's entry says the register is read-only except Parity-p and types both latches as spy fields, loaded by the chip and from the RUG [BETA pp. 15-16]; the 1991 write mask writes status, error and spy fields [ARC61 tape 2 `defs/beta/f6101/interpret-rug.lisp`; research survey §19, finding 8] | a RUG write to register 21 changes either latch |
| `rug-read-side-effects` | RUG-R-A and RUG-R-C load ALU-SUM and COND | the cycle definitions say so; a note on the same page says the implementation may not [BETA p. 9] | a STORE uses an ALU-SUM or COND a RUG read loaded |
| `io-pin-released` | a LOADA whose chip's I/O line no board drives loads 0 into the I/O latch | nothing read covers the released pin | the latched value is read (status bit 2, WDR 29) while `io-from-pin` says a LOADA took it from a released line (section 5.3) |
| `global-line-timing` | a global sample sees bundle M−2's line only | the 1991 microcode samples at that distance [ARC61 tape 2 `paris/hardware/common/f6101/execute-nano-instr.lisp`] | section 6.10 |
| `read-data-timing` | a bus read's word, a READ's or a register read's, reaches RDATA two cycles after the bus read and stays until the next bus read's word replaces it | the 1991 slice reads take RDATA two words after a READ in one routine and three in the others; May 1991 comments describe a third-cycle latch, and EXECUTE-READ's repeated READ, a "required nop", argues against the hold (companion §2.11; research survey §19, finding 12); the CMIOC microcode takes RDATA two words after a READ-REG (research survey §67, finding 7) | section 6.10 |
| `error-sense-path` | error lines carry bundle M−3's errors | BETA pp. 21, 29; companion §2.5; SEQSCH sheet 34; against it, BETA p. 28's "error during current cycle" | section 6.10 |
| `section-halves` | line h of a section serves processors whose chip index within the section has bit 9 equal to h | two global lines and two CM error lines per sequencer [SEQSCH sheets 5, 38, 40-41], upper and lower (manual §8.5); chip-select bit 9 delayed into the read-data and quarter PALs [SEQSCH sheet 34] | a sample's two half bits differ |
| `memory-address-alias` | a memory of 2^m bits per processor decodes MADDR lines 0 to m − 1 and ignores the lines above, for the sequencer's lines and for SPRINT's RAS/CAS register placed on the same lines | design §5.2; the boards' wiring of rows and columns to the lines, an inference the manual rates strong (manual §5.3); the sequencer's rearrangement and SPRINT's settings agree on every pin under it (research survey §23; `design-sequencer.md` §6.7) | a cycle whose actions read or write memory, or a part's access, uses a row whose lines above the size are set |
| `rug-unused-bits` | unused bits of the status, cube-control and router registers read 0 | nothing read covers them | a RUG read of register 21 or 22 or of a router register (`design-router.md` §5.4) |
| `loadi-bit-order` | LOADI gives INSTR bit p to processor p | no source states it; companion §3.11 infers it; the 1991 routines that select one processor shift a one to the processor's position within its chip and pass it to a LOADI as data, and the CMIS manual gives their effect, that processor's context flag set and every other cleared, which needs this order though it states none [ARC61 tape 2 `cmis/uc/f6101/mi-read-write.lisp`, processor-to-mask-and-chip, called by CMIS-SELECT-PROCESSOR and CMIS-SELECT-PROCESSOR-INTERNAL; CMIS p. 20; research survey §30, findings 1-2]; no file of ARC611's run-time libraries, programs and microcode directories, or of tape 2's cm-optional tree, names the routines except where they are defined | a LOADI whose data is neither 0x0000 nor 0xFFFF |
| `uncorrectable-syndrome` | an odd syndrome matching no column is uncorrectable, and the chip delivers the word as read | BETA guarantees only even syndromes [BETA p. 22]; the 1991 syndrome table treats every other syndrome as uncorrectable [ARC61 tape 2 `defs/beta/f6101/ecc.lisp`] | such a syndrome, or any code 4 |
| `parity-error-executes` | a cycle with an instruction-parity error still executes | nothing read says the chip suppresses it | a cycle with a forced parity error changes state |
| `read-data-corrected` | READ drives the corrected word | the chip corrects what it reads [BETA pp. 14, 21]; READ drives "data read" [BETA p. 8] | a READ's check corrects a bit |
| `cube-chip-parity` | the group CUBE-CNTL calls even is the even-parity group, the chips whose physical chip address has an even number of 1s, and the group it calls odd is the odd-parity group | CUBE-CNTL names an even and an odd group of chips [companion §3.11]; BETA's NEWS cycle pairs sending on the even chips with latching on the odd ones and the reverse [BETA p. 24]; the 1991 NEWS microcode sends from the even group to the odd and back, each chip on the wire where its Gray-coded address along the axis and its successor's differ, so NEWS along every axis of a geometry spanning the chips works only if the groups are the address-parity classes [ARC61 tape 2 `paris/hardware/news-scan/f6100/news-uc.lisp`, `paris/hardware/mechanisms/f6101/vp-mechanism-uc.lisp`; research survey §30, findings 3-5; manual §7.1, an inference there]; the NEWS code runs both phases and is symmetric in the naming, so that the even group is the even-parity one rests on the names alone, and the physical address on board wiring no drawing shows and on cold boot's even/odd bit, the parity of a chip's physical number (manual §16.4) | by the driver for the decoded cycle, naming no chip, when a code from 1 to 6 drives or latches with the cube-wire part modeled, which a send-only code does only when its partition group latches; it over-records a send-only code whose values no latch of its partition group reads and a code under which no transfer depends on a chip's group (section 6.9) |

**Inferences the array records for `design-microword.md`.** Four
readings of the sequencer's pipeline and of the literal shape values the
array reads, and the section's provenance marks them (section 5.1).
Their statements and evidence are in `design-microword.md` §16.2; the
array records each as the reader of the value:

| Inference | Recorded when |
|---|---|
| `maddr-same-word` | by the step driver: a cycle whose actions read or write memory, or in which a part listed as reading `maddr` acts on its fields (not by a `settle_only` action), executes while the section's provenance marks MADDR as its own word's load (sections 5.2, 5.5) |
| `chip-select-same-word` | with `chip-select-decode` or `chip-select-unmatched`, through the one function that records them, in a section whose chip select was its own word's load (section 6.8) |
| `odd-before-change` | by the step driver: a cycle whose write enables follow the odd flip-flop, or a ROUTE, or a cycle in which a part listed as reading `odd` acts on its fields (not by a `settle_only` action), executes while the section's provenance marks the flip-flop as loaded (reset or toggled) by its own word (section 5.2) |
| `alu-byte-every-format` | by the step driver: a cycle whose opcode reads any of INSTR<11:4>, as a field or as must-be-zero bits, or in which a part listed as reading `instr` acts on its fields (not by a `settle_only` action), executes while the section's provenance marks the ALU byte (section 5.2) |

**The inference the array records for `design-framebuffer.md`.** One
reading of when the I/O select takes effect, which the section's
provenance marks (section 5.1); its statement and evidence are in
`design-framebuffer.md` §5.8:

| Inference | Recorded when |
|---|---|
| `io-select-same-word` | by the step driver: a cycle in which the I/O system acts on its fields executes while the section's provenance marks the I/O select as its own word's load (section 5.2) |

The step driver also records, as the executor, the three inferences of
a section's `inferred` mask, `instr-route-odd`, `static-fparg-absent`
and `opcode-ignores-bound-error`, whenever a bundle that marks one
executes, whatever its cycle uses; their marking conditions, statements
and evidence are in `design-microword.md` §6.5 and §16.2. It records
each bit of a section's `seq_marks` in the same way; the sequencer
marks them, `design-sequencer.md` §6.13 gives their conditions, and the
statements and evidence are in the registry entries of their owners,
`design-microword.md` §16.2 for `page-mode-same-word`,
`next-address-every-format` and `count-every-format`,
`design-partitions.md` §16.2 for the Nexus and halt readings,
`design-framebuffer.md` §5.8 for `io-ready-always`, and
`design-sequencer.md` §16.2 for the rest.

**Where BETA disagrees with itself, and the reading taken:**

1. ECC rows: the table marks rows 0-3 XNOR, a note says rows 0-2
   [BETA p. 22]. Rows 0-3: the 1991 generator inverts four bits, following
   the table and not the note [ARC61 tape 2 `defs/beta/f6101/ecc.lisp`;
   research survey §19, finding 7].
2. The single-bit memory error is "error code 4" in the text and the
   fourth entry, code 3, of Table IX [BETA p. 14]. Code 3, as the 1991
   definitions number the table.
3. The word suggested for mode changes, 16, does not have equal check
   bits in the two modes under either reading of the ECC table [BETA
   p. 21; research survey §19, finding 7]; 205, which the 1991 software
   computes, is the first that does (section 6.6).
4. RUG-R-A loads A by the cycle definitions and the latch table, and C by
   the sequence notes [BETA pp. 6, 9, 12]. A: the pipelines of the same
   notes work only that way.
5. The sequence notes recommend LOADI with RUG-W-A to move memory, a pair
   that writes a RUG register [BETA p. 13]; no behavior here depends on
   it (companion §3.11 reads RUG-R-A).
6. The chip-select pin is "high active(?)" in the RUG map and active low
   in the pin table [BETA pp. 16, 28]. The model represents selection
   logically, so the polarity is unobservable.
7. The global latch takes the NOR of the carries in the STORE text and
   the NOR of (condition AND carry) in the RUG map [BETA pp. 8, 16]. The
   latter, as the 1991 chip test expects (manual §7.6).
8. The memory pins follow the R/W bit in RUG cycles by the general text
   [BETA pp. 10, 30], which would make RUG-NEWS and RUG-CUBE drive memory;
   their own definitions load from memory [BETA pp. 9-10, 24], the 1991
   microcode enables writes only for RUG-R-A and RUG-R-C [ARC61 tape 2
   `paris/hardware/common/f6101/execute-nano-instr.lisp`], and the 1991
   NEWS routines set MADDR to the source row and issue RUG-NEWS to load
   that row into R and cube-in [ARC61 tape 2, cm-optional
   `cmis/uc/f6101/mi-news.lisp`]. They read memory.
9. The pin table lists memory errors for STORE [BETA p. 29], which reads
   no memory; a STORE's chips drive every lane themselves, so a check
   could only find a bus conflict, which stops. STORE checks nothing.
10. NOP leaves the error pin undriven [BETA p. 7]: the reading is
    `pending-error-any-opcode`.
11. The error pin signals an error in the cycle after it [BETA pp. 21,
    29], and "during current cycle" by the pin table [BETA p. 28]: the
    reading is `error-sense-path`.
12. The status register's entry says it is read-only except Parity-p,
    yet types its input and global latches as spy fields and pin-test-p
    as a status field, both of which the RUG loads [BETA pp. 15-16]: the
    reading is `rug-spy-writable`, with pin-test-p writable as the 1991
    write mask has it.

Each item is settled by the 1991 software (1, 2, 3, 7, 8) or by BETA's
own worked sequences (4), cannot be observed in the model (5, 6, and 9,
where a STORE's own drives leave nothing to check that the lane rule
does not already stop), or is carried by a registered inference (10, 11,
12); none needs an inference of its own. The 1991 software is TMC's
model of the chip, not a measurement of it: where it settles an item,
the model follows it, and whether the chips did is manual §22 question
3 and the last risk of section 16.1.

**Where the 1991 definitions differ from BETA, and the reading taken:**

- The must-be-zero instruction bits, which the 1991 microcode sets: the
  bits are ignored (`instr-unused-bits-ignored`).
- RUG operation 6, reserved by BETA, which the 1991 microcode issues: a
  no-op (`rug-reserved-no-op`).
- Writes of flags 4 and 5, not writable in BETA, which the 1991 chip
  test and the 6.1.04 microcode make: they change nothing
  (`reserved-flag-write`).
- Seven flipper settings, WEST, EAST, NORTH, SOUTH, X, Y and Z, have
  other control values in the 1991 table than in BETA's Table III, each
  consistent with its own permutation, and the 1991 table adds IFLIP-0 to
  IFLIP-15 (research survey §19, finding 6). The network is the same; the
  names are the software's, and the model has none (section 6.5).
- The router registers' field widths follow the 1991 constants' buffer
  counts, the Beta kind's, where BETA's comments assume larger ones
  (research survey §19, finding 8); the router part takes them from the
  `chip` key (section 5.4).
- The Stud's serial number is 4 in the 1991 documentation strings and
  the router initialization's tests, and 3 in the 1991 constants'
  documentation (research survey §16, finding 9; §19, finding 14). The
  model reports 4: the field is one-hot in the first two sources and in
  BETA's Beta, whose number is 1, bit 0 set [BETA p. 16].

**Where the CMIS manual disagrees with BETA.** CMIS's text loads the LOADI
constant into both A and C [CMIS pp. 8, 19]; BETA's cycle definition and
sequence notes load C from memory [BETA pp. 8, 12]. The design follows
BETA, as manual §4.3 does. The manual also cites the comments of the
1991 routine that writes a mask into one processor, which count on C
holding the word at the LOADI's address [ARC61 tape 2
`cmis/uc/f6101/mi-read-write.lisp`, CMIS-SELECT-PROCESSOR-INTERNAL].
Research survey §30, findings 1-2, records that reading. The comments
are TMC's statements, like BETA and CMIS, and no file of ARC611's
run-time libraries, programs and microcode directories, or of tape 2's
cm-optional tree, names the routine except where it is defined, so no
use in normal operation shows which the chips do (manual §22, question
19).

**Measurements behind these readings.** The image counts, the flipper,
ECC, RUG-map and pinout comparisons, and the read-timing patterns are in
research survey §19, a dated record. The count of RDATA samples at
distances 2 and 3 after each READ of the 6.1.04 image, with the cycle
lengths of the words between, is in host measurements §3, with its
method, its tools and their digests. The flipper and ECC results are
reproduced by the unit tests of section 11.2.

### 16.3 Open questions

The questions that remain are other documents' to settle or research
leads; none blocks this design.

1. **Run-ahead and stops** (`design-sequencer.md`). *Answered:* the
   sequencer drains each bundle marked `may_stop` at the end of the slot
   that issued it, so a halted machine's sequencer state is the same as
   in lockstep (`design-sequencer.md` §6.14).
2. **Per-section control flow** (`design-partitions.md`). Ganged
   sequencers keep data per section, and cold boot's chip-offset probe
   branches on it: each sequencer tests its own section's read data with
   a synchronizing branch and takes one of two one-word paths, neither
   naming an array operation, which rejoin at the next synchronizing
   branch; the routine's comments say the second path's word is there to
   keep the sequencers in step [ARC61 tape 2, cm-optional
   `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`,
   find-uc-chip-offset-internal]. Per-section read data also sets loop
   counts: the router's backward pass reads a count from each
   sequencer's own first chip and loops on it without synchronizing
   [ARC61 tape 2, cm-optional `paris/hardware/router/f6102/backward.lisp`,
   bwd-init-for-vp-bank and backward-delivery-driver]. *Answered* by
   `design-partitions.md` §6.7: cores on different paths keep executing
   one word each per slot with their own records; a group's FIFO lines
   stay equal, or the machine stops with `gang-skew`; an error in one
   section traps the whole group, the faulty core first for a parity
   error (`design-partitions.md` §6.5). No inference that the counts
   agree is needed. The array runs whatever records the clocked
   sections receive (section 7.3).
3. **SPRINT's check bits** (`design-sprint-fpu.md`). *Answered* by
   `design-sprint-fpu.md` §6.7: SPRINT drives six check-bit pins per
   half with the chips' ECC code, the labelled reading
   `sprint-check-bits`; its actions declare `ecc_check_lanes`, and the
   resolver derives the check lanes from the resolved data lanes
   (section 6.6), so the 1991 words that read memory while SPRINT writes
   it, in ECC mode, find clean check bits.
4. **Cube-transfer timing** (`design-router.md`): which latch values a
   same-cycle SENDR and LATCHR see (section 6.9). `design-router.md`
   §6.2 settles it: a transfer sees the values its own cycle loads
   (inference `cube-transfer-post-load`). The evidence is the NEWS
   loop's shape: per processor going off the chip, one STORE that
   loads Cube-Sel and both sends and latches, and after each loop one
   send-only word; the source asks for 4 ticks on the loop words and the
   image holds CLK-CNTL code 4, 6 ticks, set by the post-link pass for
   words in which one group sends and the other latches [ARC61 tape 2,
   cm-optional `paris/hardware/news-scan/f6100/news-uc.lisp`; research
   survey §30, finding 6, §16 finding 42]. The loop delivers every
   off-chip processor's bit only if a word's send and latch use the
   Cube-Sel value its own STORE loads; LATCHR is unclocked, its latch
   open while the pin is asserted [BETA pp. 24-25]; and BETA's NEWS
   cycle has each STORE move R across the wires into cube-in for the
   next cycle [BETA p. 25]. A NEWS loop test pins the reading
   (`design-router.md` §11.1).
5. **Research items** for the plan's Beta research track: what a read of
   flag 4 or 5 returns, with BETA's pin table, which lists the I/O pin
   in LOADB as an input for the flag read, as a lead [BETA p. 29]; what
   cube-out holds
   under a WDS other than 19;
   when the ECC5 latch behind WDR 28 loads; pin-test mode; the CM-RW path
   and the matrix board's other registers; RUG op 4; the error latency,
   from the 1991 trap diagnostics; which read-data timing the hardware has,
   a word held from two cycles after its READ or a register reloaded every
   cycle, and whether it changed between board revisions or for the CM-200
   (section 6.10); the processor boards' chip-select decode (manual §22,
   question 15); the I/O pin's input where no board drives it; and the
   comparison of the chips that ran the 1991 microcode with BETA (manual
   §22, question 3).
6. **Memories of 262,144 bits per processor.** Cold boot sizes memory while
   sequencer register 2 still holds the 1-Mbit memory-size code (manual
   §10.3): it writes 0x400 at address 0xE0000, 0x100 at 0x60000 and 0x40 at
   0x20000, reads 0xE0000 back, and takes 0x100 to mean 262,144 bits (manual
   §16.4). *Settled* by `design-sequencer.md` §6.7: the sequencer
   rearranges the address onto the MADDR lines by the memory-size code,
   the bundle carries the lines, and a memory of 2^m bits decodes lines 0
   to m − 1 (section 5.5), under which a 262,144-bit machine answers the
   probe 0x100, as the hardware does, and such machines are accepted.
   Which address bit line 18 carries under the 256K code is the
   sequencer's reading `seq-maddr-line-18`.
7. **A part's drive of the instruction bus in one pass** (section 15).
   A READ of a matrix board's register, or of an I/O register on a
   machine with a board, keeps the step bus by bus, because a part
   drives the section's instruction bus. Cold boot makes a few board
   reads; TMC's vertical-sync wait makes up to 6,306 register reads a
   frame of polls, estimated at up to 0.25 s of host time at 8,192
   processors and 2.6 s at 65,536 (`design-framebuffer.md` §12.1).
   *Recommended answer:* keep them bus by bus until `io-status-poll`
   measures what a poll costs (`design-framebuffer.md` §§12.3, 12.4); if
   it matters, let the one pass call a part's drive hook for the
   instruction bus alone and settle its word beside the chips' through
   the function that settles the bus from the slots, with the check of
   declared drivers for that bus.

## 17. References

Source tags are the manual's ([cm2-manual.md](cm2-manual.md),
references), and BETA, CMIS and SEQSCH pages are PDF pages, SEQSCH by
sheet:

- [BETA] Thinking Machines, chip specification for the Connection Machine
  chip, version Beta, file `chip-specification.lisp.139`, listing of 19
  January 1987 (TMC proprietary), PDF pp. 4-30; the manual's entry gives
  the copy's URL and SHA-256.
- [CMIS] Bob Lordi, *CMIS Reference Manual*, version 5.2, Thinking
  Machines Corporation, 2 October 1989 (draft, proprietary), pp. 8-19.
- [SEQSCH] Thinking Machines, CM-2 sequencer board schematics, rev. 4,
  1987 (TMC proprietary), sheets 5, 6, 33, 34, 36, 38, 40-41.
- [TS87] Thinking Machines, *Connection Machine Model CM-2 Technical
  Summary*, April 1987, pp. 12, 30.
- [TS90] Thinking Machines, *Connection Machine Model CM-2 Technical
  Summary*, version 6.0, November 1990, p. 91.
- [ARC61] CMSS 6.1 distribution, tape 2, cm-optional:
  `boot/beta/f6101/boot.lisp`, `lisp-hardware-interface.lisp`;
  `cmis/uc/f6101/mi-news.lisp`, `mi-read-write.lisp`;
  `defs/beta/f6101/beta-chip-instructions.sbin4`,
  `beta-chip-rug-instructions.sbin4`, `chip-specification.sbin4`,
  `constant.lisp`, `ecc.lisp`, `interpret-rug.lisp`,
  `matrix-board-specification.sbin4`, `router-memory.lisp`,
  `scratch-ram-defs.lisp`;
  `diagnostics/chip/f6102/global-tester.sbin4`;
  `hardware/error/f6101/find-cm-error.lisp`;
  `imps/f6102/mi-control.lisp`;
  `paris/hardware/common/f6101/common-ucode-interface.lisp`,
  `common-ucode-uc.lisp`, `execute-nano-instr.lisp`,
  `time-sharing.lisp`, `time-sharing-uc.lisp`;
  `paris/hardware/random/f6102/hodgepodge-uc.lisp`,
  `shuffle-and-transpose-uc.lisp`;
  `paris/hardware/router/f6102/backward.lisp`, `router-uc.lisp`,
  `sprint-router.lisp`. The
  SHA-256 digests of most are in research survey §13, §16 and §19; those
  of the others are:

  | File | SHA-256 |
  |---|---|
  | `boot/beta/f6101/lisp-hardware-interface.lisp` | `f97e0a16d9b06426ac86f2776c330bfab3cc636209d63fcc97bd40ca0cd64dce` |
  | `defs/beta/f6101/scratch-ram-defs.lisp` | `80389f94c9fbc166095c1f147cdc36320e4b1a53190d8a78971dfee5e3fafd5b` |
  | `hardware/error/f6101/find-cm-error.lisp` | `1c094083b473aa7df07760458f0a4b01da745a712abf15fe8eb39143ba3456c8` |
  | `imps/f6102/mi-control.lisp` | `a676fe604b650d602f13d5c5357faf01fb30ae369c52064a60d5a4feb56dc4c1` |
  | `paris/hardware/common/f6101/time-sharing.lisp` | `975976798a3b73636c3928d81f183e83cf0cdee2b73002a233ef5ac7392890ff` |
  | `paris/hardware/common/f6101/time-sharing-uc.lisp` | `4aca42dbe1d2d3d19cfe9df12e951689c7dbb7ce3968c766c41ee34072d96562` |
  | `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp` | `63e6728c49c17cedd3df79ca20e57b093d58c0f8d7040f1778c50100823dd297` |
  | `paris/hardware/router/f6102/backward.lisp` | `4ebd2de5187f8643382dce2c6c57472ec931d45f478b55577237382b1a5f831e` |
- [ARC611] CMSS 6.1.1 distribution, paths relative to
  `cm-runtime-6104/`: `microcode-cm2/paris-ucode.cs` (the 6.1.04 image),
  `man/CMOST/man8/cmverify.8`, `etc.sun4/coldboot-paris`, by static
  analysis (research survey §22, §52), and
  `lib.sun4/libcmrts-1.1-CM2-6104.a` (SHA-256
  `50e6e06ed2fbb276bb16daa1140256a05c10778032d3dff3110e6e618dfdac4e`),
  read for its symbol names only.
- "manual §n" is [cm2-manual.md](cm2-manual.md), "companion §n" is
  [cm2-manual-microcode.md](cm2-manual-microcode.md), "design §n" is
  [design.md](design.md), "research survey §n" is
  [research-survey.md](research-survey.md), and "host measurements §n"
  is [host-measurements.md](host-measurements.md).

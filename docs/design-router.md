# Router and cube-wire design

The router and the cube wires are the array-side parts that carry bits
between processor chips. The cube wires join every pair of chips whose
physical addresses differ in one of twelve bits; NEWS grids, cube swaps,
scans and the router all travel on them. The router is one node per chip:
buffer rows kept as delay lines in the chip's own memory, an injector, the
heart that switches messages onto wires one dimension after another, an
address checker, a combiner, an ejector and two message-parity units. This
document specifies both parts, the chip-side hooks they need, and every
reading of the sources they rest on. The key idea is that the cube wires
are the only path between chips and that the router drives no bus: the
chips drive every pin, taking the router's values through one getter, and
a router changes its state only in the bundles that act on it. Each router
is then node-local in every cycle, its state is declared in one schema
table, and the order in which chips, sections and shards are stepped
cannot change a result.

Decisions every reader must know:

- **Two parts, one path between chips.** The cube-wire part has no state:
  it resolves the chips' twelve cube pins from their drives, once per
  bundle in which some chip latches. The router part keeps per-chip state,
  reaches only its own section and is node-local in every cycle (sections
  6.1, 6.4; invariants R1, R2).
- **The chips drive every pin.** In ROUTE the chips drive the half of the
  data lanes the router writes and the global pin with the router's
  values; under Which-Dims-Send 19 they drive their cube pins with the
  router's wire output. The router supplies each value through one hook,
  `value`, which the chips reach through one array function (section 7.1;
  invariant R3).
- **A wire joins two chips only within one group.** A pin carries what
  the ends of its wire drive: nothing, which reads 0
  (`cube-pin-undriven`); one driver's value; or, when both ends drive and
  a chip latches, the stop `cube-wire-conflict`. A wire to a chip of
  another group, of a section the bundle does not clock or of no chip is
  not joined (`cube-group-cut`). The bundle names each clocked section's
  group, and a section's chips send only when a section of their own
  group latches, so no group's result depends on another's (section
  6.1; invariant R6).
- **A transfer sees the latch values its own cycle loads**
  (`cube-transfer-post-load`): a STORE that loads Cube-Sel sends and
  latches with the value it loads, which the 1991 NEWS loop needs
  (section 6.2).
- **Only ROUTE and RUG writes of router registers act on the router.**
  What LOADA and STORE do to router latches (RBI, heart-out, the parity
  units' second latches, the parity command) is recorded in one
  section-wide field that the step driver keeps from bundle fields alone.
  One function applies it, building the view from which every router
  action and every read works, and nothing else reads the stored
  latches, so the deferral is exact by construction (section 6.5;
  invariant R4). LOADA and STORE never call the router: a bundle calls it
  only to act or to read a router value, and a fused run, which holds no
  router use, runs as it would without a router.
- **REQUEST is a chip plane.** A STORE with FLAGW 6 loads it from R, the
  bit the last LOADB read, in every processor whatever COND: BETA's flag
  table has that write strobe what the last LOADB read into the router's
  request latch [BETA p. 5], and the 1991 send writes flag 6 under a
  COND that is 0 in every processor before its first petit cycle
  (`router-uc.lisp`); that the strobe takes R and ignores COND is
  inference `request-write`. RUG register 1 reads and writes the plane;
  reading flag 6 returns the router's grant (section 6.6).
- **The heart is inferred from TMC's tables and recorded outputs.** One
  decision rule fits all 115 completions of the 38 rows of the 1991
  decision table and every expectation of TMC's heart tester. A forward
  and a backward data path reproduce all 3,120 heart-out, cube-out and
  delivered values that the heart tester records for its switch tests,
  for both chip kinds, and every deliberately wrong variant tried fails
  (research survey §§40, 40.1; sections 6.7 to 6.9).
- **A get's reply fans out through the match boxes.** The match leaves
  message-present alone and the boxes stop comparing; the folds are
  derived from the boxes and message-present, never stored. The 1991
  backward pass replays both as its trace saved them after the forward
  match, so the match it issues at the first ROUTE of each petit cycle
  restores every fold, and each reply fans out to the rows the forward
  pass combined. That the boxes stop is chosen for simplicity: no 1991
  routine tells it from boxes that go on comparing beside folds latched
  at the match (sections 6.9, 6.11).
- **The ejector is three stages that only ROUTE moves.** A bit that
  leaves the heart in the ROUTE of one llsr reaches the processors at
  the LOADA of the llsr five later: the next LOADA latches it into
  heart-out, the combiner writes it into the router output in the next
  ROUTE, and three per-row stages carry it on, one stage per ROUTE;
  every ROUTE, forward or backward, shifts them.
  Deliver-p gates the bits entering the last stage, and a latch deliver
  loads that stage with deliver-p itself, as the ROUTE finds it, so the
  processors see the old deliver-p in the next llsr, as TMC's comment
  says. The route bus reads the last stage through the cell addresses,
  so every forward read has a defined value and none stops. The stage
  count and the forward clocking rest on TMC's send schedules and
  testers; where deliver-p acts on the stages and the backward shift,
  on simplicity (inference `router-eject`; sections 6.12, 16.4).
- **A parity check reads the checker's second latch alone.** A checking
  unit raises the message-parity error where its second latch is 1 in a
  row whose message-present bit is set; the bits of the checking ROUTE
  enter only its first latch. The 1991 schedule's check position, the
  Boxer note in the 1991 microcode and TMC's message-parity tester fit
  this reading, and the 1991 send, which injects the send flag at cycle
  63, passes its parity check only under it (inference `router-parity`;
  section 6.13).
- **Message parity follows TMC's testers, for every chip kind.**
  Backward, the parity codes act as TMC's backward router tester uses
  them, not as the 1991 backward microcode issues them, and a Boxer
  checks in ROUTE like the other kinds, without the parity-check erratum
  the 1991 microcode notes. No test within the model settles either
  decision: no 1991 routine sets the backward message-present bits that
  the backward check needs, and the model does not implement the erratum
  (sections 6.13, 16.4).
- **Router state lives in one schema table,** `src/net/router.schema`,
  under decision D27; snapshots, digests, comparison and resets come from
  it (section 5.3).
- **The router adds no modeled time.** A ROUTE costs what its microword's
  clock code costs (`design-timing.md`); router timing claims are
  withheld until a source supports them.
- **The router's wire sends take the packed engine's one pass; a ROUTE
  does not.** A wire send reads one router value per sending chip, the
  wire output, through the value hook, and changes no router state; a
  RUG write of a router register in a bundle that latches changes it in
  the router's receive, as on the step bus by bus. The packed engine
  takes such bundles in one pass and runs their cube pins through the
  function the step bus by bus runs them with. A ROUTE's
  chips drive the lanes with the router's values before the router
  reads them, so it keeps the step bus by bus, and its cost is the
  router's per-chip advance and the step's frame, which refactors of
  the reference cut, not a fast path (section 12.1; `design-array.md`
  §6.12).

## 1. Context

### 1.1 The problem

`design-array.md` specifies the processor chips, their memory and the step
that executes each bundle. It leaves to this document the router's
internals and ROUTE beyond the chip's pins, which chips the cube controls
reach, the cube-wire topology and NEWS geometry (`design-array.md` §1.5),
and which latch values a transfer sees when its own cycle loads them
(`design-array.md` §6.9, §16.3 question 4). Without the two parts every
cube latch, every ROUTE and every read of a router register stops as
`part-unmodeled` (`src/array/decode.c`: the router register entries at
line 304, the cube table at 537, the unmodeled-part entries at 611).

The machine needs both early. Cold boot resets the heart, issues one ROUTE
and one LOADA in its fourth step, writes the router's registers and
computes every processor's self-address with cube swaps in its seventh
(manual §16.4). Without them, the replay of cold boot's
macroinstructions stops at that ROUTE and, past it, at the first
self-address swap (research survey §36, finding 5). Ordinary Paris
programs need the cube wires for NEWS, scans, spreads and global counts
and the router for sends and gets (research survey §34, "Use").
`design-partitions.md` §7.6 asks this document to define what crosses a
wire whose ends lie in two sections.

The sources are good for the interface and thin for the internals. BETA
gives the pins, the cube controls and the router's registers; the 1991
router microcode gives the forward and backward ROUTE schedules; TMC's
component testers give patterns and, for the heart, outputs TMC recorded
by running the tests on a chip or on its gate-level simulator; the
routing patent describes the heart cell; a draft paper describes the
CM-1's router. No document describes the CM-2 router's cell logic, its
timing within a cell or its combiner in full (manual §7.2). This design
infers the heart from what the tables and the recorded outputs
determine, labels every rule without a source as an inference, and names
the test that checks it, or says that no test within the model can.

### 1.2 Where it sits

The two parts sit below the nanoinstruction interface, inside the array
side's one clocked component (decision D22). This document refines:

| Design section | Refined here |
|---|---|
| §3 structure, D22 | the cube wires as the only path between chips; the router as a node-local part (sections 3.1, 6.1, 6.4) |
| §7 communication | the cube wires, NEWS and cube swaps, the router (sections 6.1 to 6.16) |
| §9.2 Nexus, D25 | wires between sections and between groups (section 6.1; `design-partitions.md` §7.6) |
| §1.2 correctness | the stops and the inferences of the two parts (sections 5.6, 16.2) |
| §1.3 machine identity | the chip kinds' router sizes (section 5.5) |
| D27 | the router's state schema (section 5.3) |
| §12, §13 | the test plan and the cost model (sections 11, 12) |

It depends on documents that own adjacent decisions: `design-array.md`
(the step, the part hooks, the decode tables, the chips' cube controls,
the memory port and errors), `design-state-schema.md` (the schema and its
generator), `design-partitions.md` (the bundle's clocked mask and the
groups R0 forms), `design-panel.md` (the lights' term in ROUTE),
`design-timing.md` (costs), `design-snapshot.md` (formats) and
`design-sequencer.md` (register 2).

### 1.3 Terms

- **Cube pin, wire, far chip.** A chip has twelve cube pins, 0 to 11. Pin
  d of the chip at physical address p and pin d of the chip at p XOR 2^d,
  its **far chip** on d, are the two ends of one **wire** (manual §7.1).
- **Group.** The sections whose sequencers R0 joins into one partition
  (`design-partitions.md` §5.2). A wire is **joined** when its far chip
  exists and lies in a clocked section of the latching chip's group.
- **Latching bundle, latching group.** A bundle in which some clocked
  section's cycle asserts LATCHR on some chip: CUBE-CNTL codes 2, 3, 5,
  6 and 7 (companion §3.11). A group is a **latching group** of the
  bundle when the code of one of its clocked sections latches; only the
  chips of a latching group send (section 6.1).
- **Router node.** One chip's router. Its **rows** are its buffer rows, 0
  at the top, B in all; its **columns** are the heart's twelve columns,
  column d for dimension d; a **cell** is a row of a column.
- **S and H.** The two latches of a cell (P235 col. 13, latches 692 and
  694).
- **Valve and merge.** A column's two decisions for each row, which the
  dimension register d holds active low: a valved row leaves on wire d; a
  merged row takes the content of the row below (manual §7.2; section
  6.7).
- **Mode.** What a column does in a ROUTE: shift, hold or release
  (section 6.8). **Last cycle** is the `cycle` field of the router's last
  ROUTE, from which the modes come.
- **Forward, backward.** The direction the router-mode register's
  `backward` bit selects. Forward, messages cross the heart from column 0
  to column 11; backward, replies retrace the forward paths from column 11
  to column 0 (manual §7.2).
- **Exit bits.** The bits at the heart's column-11 end in a ROUTE, which
  a LOADA latches into heart-out: forward, the bits leaving column 11;
  backward, the bits entering it (section 6.9).
- **Petit cycle.** One pass of every message's bits through the heart, a
  ROUTE per bit (manual §7.2).
- **llsr.** The 1991 microcode's unit of routing work: a LOADB, a LOADA, a
  STORE and a ROUTE, in that order (`router-uc.lisp`, `backward.lisp`).
- **Address checker.** The router stage TMC calls the snarfifier, which
  decides per row whether a message has reached its destination.
- **Router output.** The bits a ROUTE writes into the buffer half of the
  addressed memory word: forward, the combiner's output for each row;
  backward, the bits leaving column 0.
- **Ejector, stage, route bus.** The ejector carries each combining
  row's router output to the processor the row's cell address names,
  through three per-row latches, its **stages**, that ROUTE shifts. The
  **route bus** is what a LOADA with BSEL loads into B under WDS 19:
  forward, the ejector's last stage; backward, the heart's exit (section
  6.12).
- **Router action.** A bundle that changes some router's state: a ROUTE,
  or a RUG write of a router register.
- **Pending field.** The section-wide record of the LOADAs and STOREs
  executed since the router last acted there (section 6.5).
- **Deferred fields, view.** The deferred fields are the five router
  latches LOADA and STORE load. A chip's **view** is its router as every
  action and read sees it: the other fields, and the deferred fields with
  the section's pending field applied (section 6.5).
- **Match, fold, class, root.** A match (snarf 5) makes the combiner
  combine: each row whose message agrees with a lower row's **folds**
  into it, rows that agree form a **class**, and a class's lowest row is
  its **root** (section 6.11).
- **Chip kinds.** Beta, Boxer and Stud. Their router counts: rows B,
  injectors I, combining rows K and match boxes M are 5, 4, 4, 6 for the
  Beta and 7, 6, 6, 15 for the Boxer and the Stud (manual §7.2).
- Source tags are the manual's (BETA, CMIS, SEQSCH, RTR89, COMM, TS90,
  ARC61, ARC611), with P235 for US patent 4,984,235 (section 17). "Tape 2"
  is ARC61's `x-optional` tape, the one TMC calls cm-optional.

### 1.4 What it builds on

- The step and the part hooks (`design-array.md` §6.1, §7.2;
  `src/array/part.h`): the drive slot `array_part_drive_t`
  (`src/array/part.h:75`), the state reader `array_step_read()` (`:126`),
  the resolved lanes `array_step_lanes()` (`:135`) and the empty CUBE
  case of `resolve_bus()` in `src/array/array.c`.
- The decode tables: LOADA (`src/array/decode.c:115`), STORE (`:138`),
  ROUTE (`:228`), the router registers (`:304`), flag 6 (`:445`, `:460`),
  the cube table (`:537`) and the unmodeled-part entries (`:611`); the RUG
  register map `rug_registers[]` (`src/array/rug.c:79`), which names each
  register's owner; the INSTR layouts (`src/array/instr_fields.c`).
- The section-wide latches, which the step driver keeps from bundle fields
  alone, per section and bundle by bundle on every path
  (`next_latches()`, `src/array/array.c:2809`; `design-array.md` §6.13),
  and the chips' reader of them, `array_step_section_latch()`
  (`src/array/array.c:1985`).
- The chips' cube controls and `cube_group()`, and the array driver's
  record of `cube-chip-parity`, which the decoded cycle decides
  (`design-array.md` §§6.9, 6.18).
- The memory port's modes, write enables and checks (`design-array.md`
  §6.6), the error codes (§6.7) and the front-panel lights' inputs
  (`design-panel.md` §6.1).
- The state schema and its generator (`design-state-schema.md`).
- The research tools `research/lfasl.rb` and `research/router/`
  (research survey §40; host measurements §8).

### 1.5 Scope

In scope: the cube wires (topology, resolution, sections and groups), the
chip-side timing of cube transfers, NEWS and cube swaps as the chips and
wires execute them, the router (registers, injector, heart, address
checker, combiner, ejector, message parity, buffers, forward and backward
routing), the chip-side hooks both parts need, the router's state schema,
and their tests and benchmarks.

Out of scope, with their owners: the chip side of the cube controls,
which `design-array.md` §6.9 keeps; how the 1991 software lays out NEWS
grids, which is the microcode's and the manual's (manual §7.3); costs
(`design-timing.md`); the CM-200's router; the snapshot format
(`design-snapshot.md`).

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| F1 | Resolve the cube pins of every chip from the chips' drives, across sections, by the topology of manual §7.1. |
| F2 | Define what a latching chip receives in every case: one driver, none, two, a far chip of an unclocked section, of another group or of no chip (`design-partitions.md` §7.6). |
| F3 | Settle which Cube-Sel, R, I/O-latch and edge-latch values a transfer sees when its cycle loads them (`design-array.md` §16.3 question 4). |
| F4 | Model the router registers of BETA pp. 15-17 for each chip kind, with RUG reads and writes. |
| F5 | Model ROUTE: the memory exchange, the injector and grant, the heart, the address checker, the combiner, the ejector and route bus, message parity, the global term, forward and backward. |
| F6 | Give the chips every router value they read (flag 6, the route bus, router registers, the wire output, the router output, the global term) through one hook. |
| F7 | Keep LOADA, STORE and flag-6 writes free of the router, so that LLS and LILS runs that read no router value fuse with the router modeled (`design-array.md` §6.14). |
| F8 | Declare the router's state in a schema table under D27. |
| F9 | Label every rule without a source as a registered inference, recorded when a result rests on it, and pin every sourced rule with a test that cites the source. |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| N1 | Bit-exact and deterministic: the same bundles give the same router state at every petit cycle, as TMC's verifier expects (manual §7.2), whatever the shard count, fusion or drain points. |
| N2 | The largest machine: 65,536 processors, 4,096 chips, 12 dimensions, four sections. |
| N3 | Single-thread cost at 4,096 chips on the primary host of at most 40 µs per latching bundle for the wires, 20 µs per latching bundle for the sending chips' wire outputs and 120 µs per ROUTE for the router (section 12.3). |
| N4 | No added dependency; C17; no platform API. |
| N5 | Guest actions cause no host undefined behavior: every index a bundle or a register forms is bounded by construction. |

### 2.3 Non-goals

- **A message-level router.** cm2 models the router cycle by cycle, since
  guests observe its registers, its trace and its timing in bundles; a
  message-level model is the test oracle of section 11.5, not the model.
- **The CM-200.** Its router differs and no source describes it; the
  configuration refuses a CM-200 as unsupported (design §9.4, the `model`
  key).
- **Mixed chip kinds** in one machine, which design §9.4 reserves and
  `cm2_array_create()` refuses (`design-array.md` §7.1).
- **Router speed claims.** No modeled time comes from the router.

## 3. Design overview

### 3.1 The core idea

Three facts carry the design; decision D29 of `design.md` records them,
since they bind the array, the scheduler and the step driver as well.

1. **The cube wires are the only path between chips.** Every router,
   NEWS, cube-swap and scan transfer leaves a chip on its cube pins and
   enters another chip's Cube-In latches through LATCHR (BETA pp. 21-25).
   The router reads the Cube-In latches in ROUTE and reaches the pins only
   through its chip (BETA p. 9). So one resolution function, over the
   chips' drives, is the only place where a value crosses from one chip
   to another, and the router never needs to see another chip.
2. **The router is a per-chip part with one getter.** Everything a chip
   takes from its router (flag 6, the route bus, a register, the wire
   output, the router output, the global term) is a function of that
   router's state before the step, its section's pending field and the
   chip's own latches, and every change of router state is a function of
   the same plus the bundle. A router therefore reads and writes only its
   own chip, in every cycle, so it is node-local, runs on any shard, and
   keeps the step's two-phase rule by construction.
3. **The router acts only when its state changes.** LOADA and STORE load
   router latches from other router latches or from bundle fields (BETA
   pp. 8-9). Those loads commute with everything but a router action, so
   the step driver records that they happened and the router applies them
   when it next acts. LOADA and STORE then never call the router, and LLS
   runs that read no router value, which are most of what programs
   issue, fuse as they would without one.

### 3.2 Diagram

```text
  bundle k: section records, clocked mask, groups
        |
        v
  step(k)  (design-array.md 6.1)
   1 decode   chips' tables . router decode (router actions only)
   2 drive and resolve, bus by bus
       memory lanes   chips drive; in ROUTE the written half
                      <- router value ROUTER_OUTPUT
       check lanes    chips drive P(resolved lanes) in ROUTE
       cube pins      chips of sending sections drive by WDS (6.1);
                      WDS 19 <- router value WIRE_OUT
                      cube-wire part: resolve(all chips' drives, groups)
                      (only in a latching bundle)
       global lines   chips drive; in ROUTE <- router value MESSAGE_PRESENT
   3 receive  router receive(range): next router state, node-local
              chips receive(range): latches, flags, Cube-In from the
              resolved pins; flag 6 <- value FLAG6; B <- value ROUTE_BUS;
              A or C <- value RUG
   4 commit   chips; router (its range); section latches, the pending
              field among them

                 chip c                         chip c ^ 2^d
        +--------------------------+     +--------------------------+
        | latches R, Cube-In, ...  |     |                          |
        | router node              |     | router node              |
        |  rows -> injector ->     |     |                          |
        |  heart columns 0..11 ->  | pin |                          |
        |  address checker ->      |==d==| (the only path between   |
        |  combiner -> ejector     |     |  two chips)              |
        |  buffer rows in memory   |     |                          |
        +--------------------------+     +--------------------------+
```

### 3.3 Data flow

Follow one bit of a message through one llsr of the 1991 router
microcode. Every chip's cube-control register holds Which-Dims-Send 19
and Which-Dims-Receive 18, which the delivery set-up writes
(`router-uc.lisp`, DELIVERY-SETUP; `backward.lisp`, BWD-INIT).

1. **LOADB, CUBE-CNTL 2.** The chips load R and B from memory: R carries
   the bit an injecting processor sends. The even-parity chips send:
   each drives its twelve pins with its router's wire output, the bit
   each column's valved row sends. The odd-parity chips latch all twelve
   pins into Cube-In 0-11. This is a latching bundle: the step resolves
   the pins once, every wire joining an even chip to an odd one.
2. **LOADA with BSEL, CUBE-CNTL 1.** The cube table keeps the even
   chips' SendR asserted, but no chip latches, so no chip drives its
   pins and nothing resolves (section 6.1). Each chip loads B from the
   route bus, the bits its ejector's last stage delivers to each
   processor (BETA p. 7), which left the heart five llsrs earlier
   (section 6.12). The LOADA executes without a router action; the
   section's pending field records it.
3. **STORE, CUBE-CNTL 3.** The odd chips send and the even chips latch, so
   after the STORE every chip's Cube-In holds what its twelve neighbours
   sent. The STORE writes B to memory; the pending field records the
   STORE and its CUBE field, the llsr's message-parity command.
4. **ROUTE, CUBE-CNTL 4.** The router acts. Its view applies the pending
   field: RBI takes RBP (the buffer bits the last ROUTE read), heart-out
   the last exit bits, the parity units' second latches their first, the
   parity command the STORE's. Then it advances: each row takes its input
   (its buffer bit from RBI, an injected bit from R, or 0), every column
   shifts, holds or releases as its mode says, rows merge and valve as
   the column's decisions say, the bottom row of a merged column takes
   the bit that arrived on that column's wire, and a column whose
   decision cycle this is decides. The exit bits go to the address
   checker; the combiner works on heart-out; the ejector's stages shift
   one place toward the route bus. The chips write the router
   output into the addressed buffer word's other half and the router
   loads RBP from the half `odd` names; each chip's global pin reports
   whether its router holds a message.

### 3.4 Where the pieces live

```text
src/net/
  net.h                the parts' ops tables, create and destroy
  cube.c               the cube-wire part: far-chip table, resolve hook
  router.c             the router part: decode, receive, commit, value,
                       the deferred fields and the register map
  router_heart.c       the decisions and the forward and backward paths
  router_delivery.c    address checker, combiner, ejector, parity units
  router_impl.h        the stages' interface, shared by the three router
                       files and the router's tests
  router_context.h     router_context_t: the chip count and kind
  router.schema        the router's state (decision D27)
  router_state_types_gen.h, router_state_gen.h, router_state_gen.c
                       written by state-gen from router.schema
tests/
  test_cube.c          cube wires and transfers
  test_router.c        router registers, the view, stages, quiet ROUTEs
  test_router_testers.c  TMC's component testers' sequences and lists,
                       read at run time
  support/lisp_list.c, support/lisp_list.h
                       the bounded reader of the testers' quoted
                       integer lists (section 10)
  test_router_send.c   sends and gets through the 1991 microcode
research/router/
  heart-decision.rb    the decision rule against TMC's table and tests
  heart-switch.rb      the forward data path against the recorded lists
  heart-backward.rb    the backward data path against the recorded lists
  sexp.rb              the bounded, shape-checking reader the scripts
                       share
  cube-bench.c         the scratch cost measurements of section 12
```

`src/net/` is design §3's directory for the router, the cube wires and
NEWS.

## 4. Invariants

**R1. The cube wires are the only path between chips.** A value in one
chip's state or pins reaches another chip only through the cube-wire
part's resolution of the cube pins.

- *Why it holds.* The memory lanes join a chip to its own node, the
  instruction bus and global lines to its own section's sequencer
  (`design-array.md` §6.1). The router reads and writes only its own chip
  (R2). The chips latch other chips' values only from the resolved pins.
- *What would break it.* A router hook reading another chip's state; a
  chip action reading another chip's latch; a resolution reading
  anything but the drive slots, the bundle's groups and the machine's
  sizes.
- *Check.* The accessor validators refuse another chip's elements to a
  node-local caller (`design-array.md` §7.2), and the router's action is
  node-local in every cycle; the sharded suite runs router streams at
  every shard count (section 11.4).

**R2. Each router is node-local.** A router's next state and every value
it gives its chip depend only on that router's state, its chip's state
before the step, the bundle and its section's pending field.

- *Why it holds.* The router's receive and `value` hook take chips of
  their range and read the array only through `array_step_cycle()`,
  `array_step_read()`, `array_step_lanes()` and
  `array_step_router_pending()`, which serve only the range's chips and
  section (section 7.1). The router declares its action node-local in
  every cycle.
- *What would break it.* Router state shared between chips, such as a
  per-section field written by the receive; a getter that reads another
  chip.
- *Check.* The declared node-locality makes the accessors refuse anything
  else; the sharded and section suites compare against one shard and
  single-section machines (section 11.4).

**R3. The router drives nothing.** Every pin of every chip is driven by
the chip, under the chip's own action; the router supplies values, which
the chips read only through `array_step_part_value()`.

- *Why it holds.* The router's ops have no `drive` hook; the ROUTE entry
  and the cube entries declare the chips as drivers (section 7.4).
- *What would break it.* A router `drive` hook, or a chip action that
  takes a router value without declaring the router's observable use.
- *Check.* `check_drivers()` in `src/array/array.c` compares every
  driver with its declaration; `array_step_part_value()` fails the array
  when the calling action declares no use of the part; the decode-table
  unit tests check every router value's declaration (section 11.2).

**R4. Deferred transfers are exact.** Every router action and every
read works from the chip's view, which equals the state an eager model
reaches by applying each LOADA and STORE effect in its own bundle.

- *Why it holds.* Router state changes only in router actions. A LOADA
  copies router latches into others (RBP into RBI, the exit bits into
  heart-out, each parity unit's first latch into its second) whose
  sources change only in router actions, so the copy taken at the next
  action equals the copy taken at the LOADA; a STORE copies RBP into RBI
  and loads the parity command from its own CUBE field, which the pending
  field keeps, the last STORE's replacing the earlier ones as in the eager
  model. The stored deferred fields lie in an owner of their own,
  `router_deferred`, whose one reader is `router_view()`: the router's
  hooks build a chip's view first and pass on only the view, and every
  stage function takes a `const router_view_t *`, never a
  `router_chip_t`, so no stage can reach a stored deferred field
  (section 6.5). The pending field is a function of the bundle sequence
  alone, kept by the driver on every path.
- *What would break it.* A router input that changes outside router
  actions and feeds one of the copies; a hook that reads a stored
  `router_deferred` instead of the view; a LOADA or STORE effect on the
  router that is not a copy of router state or of a bundle field.
- *Check.* A property test runs random streams through the router beside
  an eager reference that applies each effect at its LOADA or STORE, and
  compares, after every bundle, every chip's view and every getter, never
  the stored deferred fields, which lag by design (section 11.4); the
  fusion suite compares fused and unfused runs, the pending field
  included.

**R5. Resolution is a function of the drives.** What a chip latches from
its pins is a function of the bundle's groups, the machine's sizes and
the drive slots, whatever order sections and shards drive in.

- *Why it holds.* Every drive writes only its own chip's slot and reads
  the state before the step (`design-array.md` §6.1); resolution runs once
  after every drive and reads only the slots.
- *What would break it.* Resolution interleaved with drives, or a drive
  that reads another chip's slot.
- *Check.* Unit tests permute the order of section drives; the section
  property of section 11.4.

**R6. Each group is a machine of its own.** What a group's chips do in a
bundle, the values they drive and latch and the errors and stops they
raise, depends only on the group's own sections' records and state.

- *Why it holds.* Resolution joins a wire only when both ends' sections
  are clocked and in one group (section 6.1), and R1 makes resolution the
  only path for a value. Whether a section's chips send, and so whether
  their drive's checks run, is derived from the codes of the section's
  own group alone (section 6.1).
- *What would break it.* A resolution that joins wires by section alone;
  a send decided by whether any section of the bundle latches, under
  which one group's latch makes another group's senders drive and raise
  their stops.
- *Check.* A machine of two groups runs the same streams as two machines
  of one group each and must equal them in state, errors and stops, cut
  pins reading 0, among them bundles in which one group only sends, with
  a reserved Which-Dims-Send, while the other latches. A stop in either
  group halts the whole machine (`design-partitions.md` §6.8), so the
  comparison runs to the first bundle in which either separate machine
  stops, and the two-group machine must stop in that bundle, with a stop
  one of them raised. The inference records differ by design, since the
  two-group machine also names `cube-group-cut` where the separate
  machines' pins have no far chip (section 11.4).

**R7. Every router register shows declared state.** A RUG read of a
router register returns a function of the chip's view, and a RUG write
changes only the fields that register holds.

- *Why it holds.* The register map of section 5.4 is one table; reads
  and writes go through it.
- *What would break it.* A register field with storage outside the
  schema, or a write that touches another field.
- *Check.* Write-then-read unit tests per register and kind, and the
  schema's coverage test (section 11.2).

**R8. A machine's router has one kind.** Every field width and every
count follows the configured chip kind, and a snapshot of another kind is
refused.

- *Why it holds.* `cm2_array_create()` refuses a mixed population, so the
  router takes chip 0's kind; the kind is a parameter of the router's
  state (section 5.3), checked on restore (decision D10).
- *What would break it.* A count taken from a constant instead of the
  context.
- *Check.* The restore tests refuse a snapshot of the other kind; every
  router test runs on a Beta and a Boxer machine.

**R9. Only ROUTE moves the ejector, and the route bus reads only its
last stage.** The ejector's stages change in a ROUTE and in no other
bundle, in every ROUTE that runs, whatever its direction; a forward read
of the route bus is a function of the last stage and the cell addresses
alone.

- *Why it holds.* The stages are `router_live` fields (section 5.3).
  Their one writer is the shift of section 6.12, which the router's
  receive calls for every ROUTE before it turns to the direction's own
  steps, so no direction can skip it. A RUG write changes only its
  register's fields (R7), and no register holds a stage. LOADA, LOADB
  and STORE never call the router (R4; decision D29), so they cannot
  move a stage. The value hook's forward branch reads `eject_stage[2]`
  and `cell_address` and nothing else; deliver-p has already acted, at the
  ROUTE that loaded the stage.
- *What would break it.* A LOADA that advanced the stages, which would
  also make every LOADA a router action and stop fusion; a value hook
  that gated the bus with the current `deliver_p`; the shift placed in
  the forward path alone.
- *Check.* A property test draws random streams of LOADA, LOADB,
  STORE, RUG and ROUTE bundles and checks after every bundle that the
  stages changed only in ROUTE bundles and that every forward bus value
  equals the OR of `eject_stage[2]` by cell address; the delay and
  latch-deliver unit tests of section 11.2; TMC's ejector tester, which needs exactly
  four ROUTEs between its heart-out write and its read (section 11.3).

## 5. Data model

### 5.1 The cube pins and the groups

The chips drive the cube pins into the array's drive slot, one 16-bit
value and one driven mask per chip, bits 11:0 for pins 0 to 11
(`src/array/part.h:75`). The cube-wire part writes one entry per chip:

```c
/* What one chip's cube pins carry in a latching bundle, bits 11:0. */
typedef struct array_cube_pins {
	uint16_t	value;		/* the wire's value; 0 where undriven */
	uint16_t	driven;		/* the wire has at least one driver */
	uint16_t	conflict;	/* both ends drive */
	uint16_t	cut;		/* the far chip exists but is not joined */
} array_cube_pins_t;
```

The array allocates the entries with the machine, 8 bytes per chip,
32 KiB at 4,096 chips. The cube-wire part builds its far-chip table once
from the machine's size and `first_chip`: `far[d][i]` is the array index
of chip i's far chip on d, or `CM2_ARRAY_NO_CHIP`
(`include/cm2/array.h:145`) when the physical address (`first_chip` + i)
XOR 2^d lies outside the machine; 12 × 4,096 entries of 4 bytes, 192 KiB.

**The groups.** The bundle (`include/cm2/bundle.h:42`;
`design-microword.md` §5.5) carries each clocked section's group:

```c
typedef struct cm2_bundle {
	cm2_section_record_t	section[CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_record_t	timing[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			clocked;	/* bit s: section s runs */
	uint8_t			group[CM2_ARRAY_MAX_SECTIONS];
				/* clocked s: the lowest clocked section
				   of s's group; any other s: 0 */
} cm2_bundle_t;
```

Its canonical form: for every clocked section s, `group[s]` ≤ s,
section `group[s]` is clocked and `group[group[s]]` = `group[s]`; every
other entry is 0. Naming a group by its lowest clocked member keeps the
form valid when only some members of a group run in a slot. Zero is the
idle value, as for the records, so the entries of unclocked sections are
zero by the bundle's rule for idle fields (`design-microword.md` §5.5).
`cm2_array_issue()` refuses any other form with `CM2_ERR_INVALID`, the
array unchanged, as it refuses a zero mask (`design-array.md` §7.1).
The scheduler's effects phase sets the field from the route R0 derives
when it sets the mask (`design-partitions.md` §5.5); the test-program
runner takes it from a bundle line's `group.s=` names and puts each
clocked section the line does not name in the group of the lowest
clocked section (`design-array.md` §5.8); the group tests of section
11.4 issue their bundles directly.

### 5.2 Chip-side state

The array's item tables (`design-array.md` §7.1) hold two router items:

| Item | Kind | Width | Loaded by | Read by | Power-up |
|---|---|---|---|---|---|
| `flag6` (REQUEST) | plane, with its written item as flags 0 to 3 have | 1 per processor | STORE with FLAGW 6, from R in every processor (inference `request-write`, section 6.6); RUG write of register 1 | the router's grant (ROUTE and the values FLAG6 and ROUTE_BUS); RUG read of register 1 | 0 |
| `router-pending` | section | 6 | the step driver, from bundle fields (section 6.5) | the router, through `array_step_router_pending()` | 0 |

Both are canonical, so snapshots, digests and the engine pairs cover them
through the item tables. The pending field is section-wide state in
`design-array.md`'s sense: only bundle fields load it, and the driver keeps
it per section in `next_latches()` beside ALU-SUM, ALU-CARRY, the edge
latch and the source fields, bundle by bundle on every path, fused and
parallel runs included (`design-array.md` §6.13). Its layout:

```c
/* CM2_ARRAY_SECTION_ROUTER_PENDING, "router-pending" in programs. */
#define ROUTER_PENDING_LOADA	 0x01	/* a LOADA since the last action */
#define ROUTER_PENDING_STORE	 0x02	/* a STORE since the last action */
#define ROUTER_PENDING_CUBE_SHIFT 2	/* bits 5:2: the last STORE's CUBE */
```

RUG register 1 is a chip register on the `flag6` plane, handled like
cube-in by the engines' register read and write functions: a write sets
REQUEST from A or C, a read loads A or C from it. RUG register 26,
cube-out, reads per chip: under WDS 19 the router's wire output; under
any other WDS the chip raises `unknown-rug-read` (inference
`cube-out-register`, section 16.2). REQUEST, RBO and EMPTYP leave the
router-owned state that `design-array.md` §5.3 lists: REQUEST is the
chips' plane, and the router keeps neither RBO nor EMPTYP (section 6.14).

### 5.3 The router's state schema

`src/net/router.schema` declares every field of every router under
decision D27. The generator writes the structs and the encode, digest,
parse, check, compare and reset functions (`design-state-schema.md`
§7.2). The state is an array of per-chip owners, so each router's fields
lie together and a range's next state copies as one block. A chip's
owner nests two: `router_deferred`, the five latches LOADA and STORE
load, whose one reader is `router_view()` (section 6.5), and
`router_live`, everything else.

```text
output src/net/router_state_types_gen.h src/net/router_state_gen.h src/net/router_state_gen.c
include cm2/config.h
context router_context_t
uses net/router_context.h

owner router_live
	means One chip's router but for the latches LOADA and STORE load: the
	means fields its RUG registers show, the heart's cells, and the
	means latches of the backward entry, the address checker, the
	means combiner and the two parity units.
reset power_up
field empty_p u7 role=canonical check reset.power_up=0
	means RUG 0: per row, 1 when the row holds no message
field dimension u14 count=12 role=canonical check reset.power_up=0
	means RUG 3-14: per row r, NOT valve in bit 2r, NOT merge in bit 2r+1
field cell_s u7 count=12 role=canonical check reset.power_up=0
	means per column, the rows' S latches
field last_cycle u6 role=canonical reset.power_up=0
	means the cycle field of the last ROUTE, from which the modes come
field matched bool role=canonical reset.power_up=0
	means a match since the last latch-message-present
field eject_stage u6 count=3 role=canonical check reset.power_up=0
	means per combining row, the ejector's three stages after the router
	means output, the latest first; the route bus reads the last, which
	means deliver-p gated
# ... one line per field of the first table below

owner router_deferred
	means The latches LOADA and STORE load, as the router's last action
	means left them; router_view() is their one reader (section 6.5).
reset power_up
field rbi u8 role=canonical reset.power_up=0
	means the heart's input latch: bit r row r, bit 7 the parity filler
field heart_out u7 role=canonical check reset.power_up=0
	means RUG 28: per row, the exit bits a LOADA latched
field parity_out_2 u7 role=canonical check reset.power_up=0
	means per row, the output-end parity unit's second latch
field parity_in_2 u7 role=canonical check reset.power_up=0
	means per row, the input-end parity unit's second latch
field parity_cmd u4 role=canonical reset.power_up=0
	means the parity command

owner router_chip
	means One chip's router node.
reset power_up
field live owner:router_live role=canonical reset.power_up=nested
	means every field but the deferred latches
field deferred owner:router_deferred role=canonical reset.power_up=nested
	means the latches LOADA and STORE load

owner router_state hooks=live restore
	means Every router of the machine.
reset power_up
field kind u2 ctype=cm2_chip_kind_t role=parameter max=2
	means the machine's chip kind
field chips u13 ctype=uint32_t role=parameter max=4096
	means the machine's chip count
field chip owner:router_chip count=CM2_ARRAY_PHYSICAL_CHIPS live role=canonical reset.power_up=nested
	means each chip's router, by array index
```

The `router_live` fields, all canonical and 0 at power-up:

| Field | Kind | Count | Meaning | Register |
|---|---|---|---|---|
| `empty_p` | u7 | 1 | per row, 1 when empty | 0 |
| `eject_p` | u6 | 1 | per combining row, may deliver | 0 |
| `match_box` | u15 | 1 | per pair of combining rows (section 6.11) | 2 |
| `dimension` | u14 | 12 | per column: bit 2r NOT valve, bit 2r + 1 NOT merge | 3-14 |
| `cell_address` | u4 | 6 | per combining row, the processor it delivers to | 15-16 |
| `fwd_msgp`, `bwd_msgp` | u7 | 1 each | per row, message present, forward and backward | 20 |
| `fop` | u2 | 1 | combining function: 0 max, 1 add, 2 OR, 3 overwrite | 23 |
| `backward` | bool | 1 | the direction | 23 |
| `inject_p` | u6 | 1 | per injector row, enabled | 23 |
| `desperate` | u7 | 1 | per row, desperation routing enabled | 23 |
| `bad_wire` | u12 | 1 | per dimension, the wire is unusable | 24 |
| `parity_out`, `parity_in` | u7 | 1 each | per row, the first latch of the output-end and input-end parity units (section 6.13) | 25 |
| `deliver_p` | u6 | 1 | per combining row, delivering | 28 |
| `rbp` | u8 | 1 | the buffer latch: bit r row r, bit 7 the parity filler | none |
| `cell_s`, `cell_h` | u7 | 12 each | per column, the rows' S and H latches | none |
| `last_cycle` | u6 | 1 | the `cycle` field of the last ROUTE | none |
| `exit` | u7 | 2 | the exit bits of the last two ROUTEs, the latest first | none |
| `bwd_entry` | u7 | 1 | the backward entry latch E (section 6.9) | none |
| `checking` | u6 | 1 | per combining row, the address checker's zero detector | none |
| `matched` | bool | 1 | a match since the last latch-message-present (section 6.11) | none |
| `max_dropped` | u6 | 1 | per combining row, dropped out of its class's max | none |
| `add_carry` | u3 | 6 | per class root, the serial sum's carry | none |
| `output` | u7 | 1 | bits 6:0 of the router output the last ROUTE wrote; its combining rows' bits are the ejector's input (section 6.12) | none |
| `eject_stage` | u6 | 3 | per combining row, the ejector's stages, the latest first: `eject_stage[0]` takes `output`, `eject_stage[2]` is what the forward route bus reads (section 6.12) | none |

The `router_deferred` fields, all canonical and 0 at power-up:

| Field | Kind | Count | Meaning | Register |
|---|---|---|---|---|
| `rbi` | u8 | 1 | the heart's input latch: bit r row r, bit 7 the parity filler | none |
| `heart_out` | u7 | 1 | per row, the exit bits a LOADA latched | 28 |
| `parity_out_2`, `parity_in_2` | u7 | 1 each | the parity units' second latches | none |
| `parity_cmd` | u4 | 1 | the parity command | none |

The router's state is about 100 bytes per chip, 400 KiB for 4,096 chips
(estimated from the field list; `sizeof` decides), three of them the
ejector's stages. No RUG register shows a stage, an `exit` latch, a
cell latch or a combiner latch [BETA pp. 15-17], so the saved form is
the only place a snapshot keeps them, and the schema declares each as
canonical like the fields the registers show. Widths are the Boxer's,
the larger kind. Every field that holds a bit per row, combining row,
injector row or match box has a check hook that refuses bits above the
kind's counts, read from the context, so a Beta's saved state holds
only its rows; `rbp` and `rbi` keep the eight bits a ROUTE read, whatever
the kind. No relation joins two fields: the folds are derived, not
stored (section 6.11). The context is the chip count and the kind;
`router_state_live()` gives the chip count, and `router_state_restore()`
refuses a kind or count other than the machine's with `CM2_ERR_MISMATCH`
(decision D10).

The router keeps two `router_state_t` instances: the current state and
the next state its receive writes for the chips of a range. A router
action's receive writes each chip's next state whole, `deferred` from
the chip's view (section 6.5); commit copies the range's chips, 64 per
1,024-processor block, from next to current as one `bcopy()`; discard
does nothing, since a range's next state is written whole before it is
committed.

### 5.4 The router's registers

A router register shows fields of the chip's view (invariant R7). Bit i
of a value moves to or from processor i's A or C latch
(`design-array.md` §5.4). Fields pack from bit 0 in BETA's order [BETA
pp. 15-17], with the kind's counts:

| # | Fields, from bit 0 (Beta / Boxer widths) | A write sets | Source |
|---|---|---|---|
| 0 | `empty_p` (5/7), `eject_p` (4/6) | both fields | BETA p. 15 |
| 2 | `match_box` (6/15), in the order of section 6.11 | the field | BETA p. 15; `constant.lisp` |
| 3-14 | `dimension[d]` (10/14): row r's NOT valve in bit 2r, NOT merge in bit 2r + 1 | the field | BETA p. 15 |
| 15 | `cell_address` rows 0-3, four bits each, row 0 in bits 3:0 | the field | BETA p. 15 |
| 16 | `cell_address` rows 4-5 (Boxer), bits 7:0 | the field | BETA p. 15 |
| 20 | `fwd_msgp` (5/7), `bwd_msgp` (5/7) | both | BETA p. 16 |
| 23 | `fop` (2), `backward` (1), `inject_p` (4/6), `desperate` (5/7) | all four | BETA p. 17 |
| 24 | `bad_wire` (12) | the field | BETA p. 17 |
| 25 | `parity_out` (5/7), `parity_in` (5/7) | both | BETA p. 17; message-parity tester |
| 28 | `heart_out` (5/7), `deliver_p` (4/6) | both | BETA p. 17 |

Register 1 is the chips' (section 5.2). Unused bits read 0 and writes
ignore them (`rug-unused-bits`, `design-array.md` §5.4). TMC's names for
register 25's fields are Forward-Parity (bits 0 up) and Backward-Parity;
the message-parity tester shows that the forward generator's accumulator
is the second and the forward checker's the first, so this document names
the units by position instead (section 6.13). The 1991 defaults confirm
the packing of register 23: ROUTER-INIT-CODE writes 0x0878 to a Beta
and 0x81F8 to a Boxer, desperation routing on the bottom row only, and the
heart tester deposits desperation bits in bits 7 to 11 of a Beta's
register and bits 9 to 15 of a Boxer's (`router-uc.lisp`;
`heart-tester.lisp`, SET-DESPERATION-ROUTE). Cold boot writes 0x1FF to
register 0: on a Beta, every row empty and every combining row
ejectable (manual §16.4).

### 5.5 Chip kinds and machine identity

The router's counts follow the configured `chip` key
(`design-array.md` §7.7): B, I, K and M of section 1.3. Rows I to B − 1
have no injector, rows K to B − 1 no address checker, combiner, ejector
or cell address [ARC61 tape 2, `defs/beta/f6101/constant.lisp`]. The
Stud's counts are the Boxer's (manual §7.2). A snapshot names the kind and
a restore onto another kind fails (invariant R8). The kinds differ in one
behavior beyond their counts, the Boxer's parity-check erratum, which the
model does not reproduce (section 6.13).

### 5.6 Stops and inferences

One reason in the array's stop list is the two parts' own, at the next
free value of `ARRAY_STOPS` (decision D26; `src/array/array_types.h:138`):

| Reason | Value | Raised when | Raised by | Source |
|---|---|---|---|---|
| `cube-wire-conflict` | 13 | a chip latches a pin whose wire both ends drive | the latching chip, through its cube entry | no source describes two drivers on a cube wire |

`unknown-rug-read` covers one case with the router modeled: the chips
raise it in receive for a read of register 26 on a chip whose WDS is not
19. The router raises `part-unmodeled` for a ROUTE outside what its model
covers: snarf code 4 (section 6.10), and a backward ROUTE outside the
limits of section 6.9, which allow no decision cycle, no check but
either and no snarf but 0 and 5. Its value hook raises nothing: every
value it serves, the forward route bus among them, is defined for every
state (section 6.12). Every rule without a source is an inference of
section 16.2, registered in the core table (`design-array.md` §7.4).

## 6. Algorithms and behavior

### 6.1 Cube-wire resolution

In a latching bundle, after every chip has driven its cube pins, the
cube-wire part resolves every chip's pins at once:

```text
resolve_cube(step, drives, out):            # all chips, once per bundle
    for each chip i of the machine:
        own_driven = drives.driven[i] & 0xfff  # 0 where unclocked
        own_value  = drives.value[i] & own_driven
        far_driven = far_value = cut = 0
        for d in 0..11:
            f = far[d][i]
            if f == CM2_ARRAY_NO_CHIP: continue
            if not joined(step, i, f): cut |= 1 << d; continue
            far_driven |= drives.driven[f] & (1 << d)
            far_value  |= drives.value[f] & drives.driven[f] & (1 << d)
        out[i].driven   = own_driven | far_driven
        out[i].conflict = own_driven & far_driven
        out[i].value    = own_value | far_value   # one driver, or 0
        out[i].cut      = cut

joined(step, i, f):
    return clocked(section(i)) and clocked(section(f)) and
        group[section(f)] == group[section(i)]
```

A wire's value is its one driver's value; with no driver it is 0; with
two it is undefined, and a chip that latches it stops. A chip that drives
a pin and latches it reads its own value, which only codes 5 and 6 allow
in one section (one parity group both sends and latches; its far chips
are of the other parity). Within one section and one code the senders are
one parity group, so two drivers meet only where two sections of a group
run different codes. The resolution reads only the drive slots, the
far-chip table, the sections' clocked bits and groups; it runs once, so
the order in which sections drove cannot matter (invariant R5).

**Which sections send.** Before any drive, the step driver derives from
the bundle's records and groups, once per bundle, the sections whose
chips send:

```text
sending(bundle):                            # bit s: section s's chips send
    latching = 0                            # bit g: group g latches
    for each clocked section s:
        if code(s) latches: latching |= 1 << group[s]
    send = 0
    for each clocked section s:
        if code(s) sends and latching & (1 << group[s]): send |= 1 << s
    return send
```

Here code(s) is the section's CUBE-CNTL code, and whether it sends or
latches is its entry in the chips' cube table (`design-array.md` §6.9).
In a sending section every chip whose cube entry sends drives, so a
latch in one section sees a send in another section of its group whose
record differs. A section outside the set drives nothing on the pins and
runs none of its drive's checks: its chips could reach only chips of
their own group, and none of those latches, so a reserved Which-Dims-Send
there raises nothing and `cube-chip-parity` is not recorded, as on the
machine the group would be alone (invariant R6). The pins resolve once
in a bundle with a latching group; a bundle without one resolves
nothing, and a send-only code costs nothing. The set is a function of
bundle fields alone, so it is the same on every engine, path and shard,
and the drive stays node-local: a chip reads its own section's bit of
the set, not another chip.

**Sections and groups** (`design-partitions.md` §7.6). The three
obligations:

1. *A far chip in an unclocked section.* Its section is outside the
   bundle's mask, so the wire is not joined, whatever the far section's
   group, and the pin loads as at a boundary between groups (obligation
   2). The members of a group execute in the same slots while they run
   (decision D25; `design-partitions.md` §6.7), so the case arises
   between groups in practice.
2. *A boundary between groups.* The wire is cut: the pin carries only
   its own chip's drive, normally none, and loads 0. Register 2's
   machine-size code presumably cuts the wire through the DIM PAL, which
   takes it as DIM ENA and drives lines named XDIM 8 ENA to XDIM 11 ENA
   (SEQSCH sheets 6, 34), and whose equations are not drawn; the model
   cuts by group instead, which is what makes each group the machine it
   would be alone (invariant R6, decision D25). Inference
   `cube-group-cut`. No source settles what crosses a cut wire; the
   model records the inference rather than stopping, because the 1991
   software latches all twelve pins in every llsr (Which-Dims-Receive
   18) and in every cube swap, and CMIS calls the values of pins it does
   not use undefined and discards them (CMIS p. 42). A stop would halt
   routing and cold boot in any partition whose neighbour idles.
3. *Order independence.* Resolution runs once over every drive slot,
   which each drive filled from the state before the step (invariant R5).

**Recording.** The latching chip records, naming itself:
`cube-pin-undriven` when it loads a pin whose `driven` bit is clear, and
`cube-group-cut` when it loads a pin whose `cut` bit is set. A pin of a
dimension the machine lacks (no far chip) records only
`cube-pin-undriven`. Every cube swap on a machine of fewer than 4,096
chips loads such pins, so every cold boot of a smaller machine names
`cube-pin-undriven`; the software discards those values (CMIS p. 42).

The 0 is load-bearing in routing. A column whose wire is marked bad still
merges its bottom row whenever some row of the column is empty at its
decision (section 6.7), and the bottom row of a merged column takes
Cube-In[d] in every ROUTE (section 6.8). On a machine of fewer than 4,096 chips the columns of the
absent dimensions do this from pins with no far chip, so a pin that read
anything but 0 would put bits, a message-present bit among them, into
those rows. The 1991 software routes on such machines, which works only
if those pins read 0 or something else keeps the bits out; no source says
which (section 16.1).

**Cost.** One pass over 12 × chips pins: 33.1 to 33.3 µs of CPU at 4,096
chips on the primary host (measured, host measurements §8). The cube-wire
part's action joins chips, so latching bundles run on the serial path
(`design-array.md` §6.13); section 12 gives the budget.

### 6.2 The chips' transfers

The chips' side of a transfer is `design-array.md` §6.9's tables, with two
rules this document settles.

**Post-load** (inference `cube-transfer-post-load`). A transfer uses the
values its own cycle loads: a sending chip drives R[Cube-Sel], R[0..11] or
its router's wire output with the R and Cube-Sel the cycle loads, and a
latching chip loads Cube-In[Cube-Sel], the I/O latch or the edge latch as
the cycle loads them. Evidence: LATCHR is unclocked, the latch open as
long as the pin is asserted [BETA pp. 24-25], so what it holds when it
closes is the wire's value after the cycle's loads have settled; BETA's
NEWS cycle has each STORE move R across the wires into the Cube-In
latches for use by the next cycle [BETA p. 25]; and the 1991 NEWS loop's
single STORE per processor loads Cube-Sel and both sends and latches,
which delivers every processor's bit only if the transfer uses the
Cube-Sel it loads (`design-array.md` §16.3 question 4; ARC61 tape 2,
`paris/hardware/news-scan/f6100/news-uc.lisp`). The chip records the
inference when the latch a transfer uses (R, Cube-Sel, the edge latch or
the I/O latch) is among the items its cycle's entry declares it writes
(`design-array.md` §5.2), so the record follows the decode tables, not a
list of cases.

The step accommodates the rule without reordering: the cube pins resolve
after the memory lanes (`design-array.md` §6.1), so a chip's drive can
compute the R or Cube-Sel its cycle loads from the resolved lanes and the
cycle's fields, and its receive can do the same for Cube-Sel, the edge
and the I/O latch.

**CUBE-CNTL's wiring** (inference `cube-cntl-pins`). The microword's four
cube signals reach every chip's SendR and LatchR pins as their names say
(design §7). The chips' one cube decoder records it, naming
`CM2_ARRAY_NO_CHIP`, in every bundle whose code is nonzero, a send-only
code included.

### 6.3 NEWS, cube swaps and direct cube writes

These need nothing beyond sections 6.1 and 6.2; the examples show what the
chips and wires do with the 1991 sequences.

**Cube swap** (manual §7.4; CMIS p. 42; ARC61 tape 2,
`paris/hardware/mechanisms/f6101/cube-ops-uc.lisp`,
PHYSICAL-CUBE-SWAP-INTERNAL). Cube-control holds WDS 18 and WDR 18. Per
bit: RUG-NEWS loads R and Cube-In from the source; a word with code 2
sends R[0..11] from the even chips and the odd chips latch Cube-In[0..11];
a word with code 1, under which no chip latches, drives nothing (section
6.1); a word with code 3 sends from the odd chips into the even ones;
the next LOADA with BSEL copies Cube-In into B (WDS is not 19), and the
STORE writes it. Processor p of chip c receives processor p of chip c
XOR 2^p for p in 0..11. On an 8,192-processor machine (512 chips) pins
9 to 11 have no far chip, so processors 9 to 11 receive 0 and the latch
records `cube-pin-undriven`; cold boot's self-address code uses only
the dimensions the machine has (manual §16.4, step 7).

**NEWS** (manual §7.3). Each chip's WDS and WDR name the one wire it sends
and receives on along the axis, and each STORE of the loop loads Cube-Sel
with the processor that faces the neighbour and, under post-load, sends
R[Cube-Sel] and latches Cube-In[Cube-Sel] in the same cycle. The even
group sends in one pass and the odd in the other (`cube-chip-parity`,
`design-array.md` §6.9).

**Direct cube writes.** WDS 18 drives pins 0-11 from R of processors 0-11
and WDR 18 loads Cube-In 0-11 from pins 0-11 [BETA p. 23]; the router's
llsr uses WDR 18 to load its wire inputs.

### 6.4 The router's step

The router acts in two kinds of bundle, which its decode recognizes from
the cycle fields alone (`cm_op`, and in INSTR the RUG operation and
register or ROUTE's fields):

| Action | The router's receive, per chip of the range |
|---|---|
| ROUTE | from the chip's view, shift the ejector's stages (section 6.12), then advance forward (sections 6.6 to 6.8, 6.10, 6.11, 6.13, 6.14) or backward (section 6.9) |
| RUG-W-A or RUG-W-C of a router register | from the chip's view, set the register's fields from A or C (section 6.16) |

A register is a router register when the RUG map says so
(`rug_registers[]`, `src/array/rug.c:79`); the router's decode asks the
array through `array_rug_is_router()` (section 7.1), so the map is the
one list. Every other use of a router is a read through the `value`
hook: flag 6 in LOADA and LOADB, the route bus under BSEL where WDS is
19, a RUG read of a router register, the wire output under WDS 19 and in
RUG reads of register 26, and the router output and global term in
ROUTE. A read changes nothing, so it needs no receive.

The router declares every action node-local and `reads_instr`, since
ROUTE's fields and a RUG write's register come from INSTR, which the
array's bus-read rule reads (`design-array.md` §5.2). It declares error
code 0 (router message parity) in ROUTE, and the stop `part-unmodeled`
in ROUTE for the cases of section 5.6.

**One forward ROUTE.** The receive builds the chip's view (section 6.5)
and computes the next state from it in the steps below. Each step is a
function of the view, the state before the ROUTE, and of the values the
steps above it name, and returns its results; it is never handed the
next state. The receive writes the results into the next state in step
order, so where two steps set one field, the later step's value stands,
and no step can see a field that an earlier step of the same ROUTE
changed, `matched` among them.

1. **Inputs.** Read R, Cube-In and `flag6` of the chip through
   `array_step_read()`, the ROUTE's fields, and the view's parity
   command.
2. **Row inputs** (section 6.6); the input-end parity unit (section 6.13).
3. **Heart** (section 6.8): shift, hold and release every column, route
   between columns, take the wire inputs; the bits leaving column 11 are
   this ROUTE's exit bits, o.
4. **Decisions** (section 6.7): if `cycle` is 2d + 1 with d < 12, column d
   decides; if it is 61, every column decides; from the latches after this
   ROUTE's shift.
5. **Combiner** (section 6.11), from the view: the combination of the
   view's heart-out under the view's folds and combiner latches is the
   router output, which the chips drove as `value(ROUTER_OUTPUT)` and
   which goes to `output`; the combiner latches that combination leaves,
   `max_dropped` and `add_carry`, go to the next state. The receive
   computes the output rather than reading it back from the written
   half of the resolved data lanes, since it runs the combination for
   the latches anyway. The two are equal by construction: the chips'
   value and the receive call one function on one view, the view of the
   state before the step; the written half's lanes carry the chips'
   drive alone, since ROUTE's decode entries give that half no other
   driver, and a second driver would stop the step as `bus-conflict`
   (`design-array.md` §6.1); and a step that stops, in strict mode as
   in any other, discards the next state the receive wrote (section
   5.3).
6. **Match boxes** (section 6.11): if the view's `matched` is clear, each
   box takes its view value AND the agreement of its two rows' bits in
   the view's heart-out.
7. **Address checker** (section 6.10) on o: `checking` takes the view's
   `checking` AND pass(`check`, o); then the `snarf` action, which reads
   that `checking`, and whose writes stand over those of steps 5 and 6:
   latch message-present sets every box to 1 and clears `matched`, and
   match sets `matched` and clears `max_dropped` and `add_carry`.
8. **Output-end parity unit** (section 6.13), on the view's heart-out.
9. **Buffer exchange** (section 6.14): RBP takes the half of the buffer
   word that `odd` names, from the resolved data lanes.

**Both directions: the ejector.** Before it dispatches on the
direction, the receive shifts the ejector's stages from the view's
`output`, stages and `deliver_p` and the ROUTE's `snarf` (section
6.12), so a forward and a backward ROUTE both run the shift (invariant
R9). The shift reads only the view and writes only the stages, which no
step of either direction reads or writes, so its place before them
changes no result.

The order decides which bits the boxes compare. In the ROUTE that
matches, at cycle 43, step 6 reads the view's `matched`, which is clear,
so the boxes take that ROUTE's heart-out, the last processor bit, before
step 7 sets `matched`. In the ROUTE that latches message-present, at
cycle 24, step 7 sets every box to 1 whatever step 6 gave, so the boxes
compare heart-out from cycle 25 to cycle 43. Two messages for processors
0 and 8 of one chip and bank agree in every bit the boxes compare but
that last one, so their box clears at cycle 43 and they never fold
(section 6.11). The ROUTE that matches writes the router output its
view gives, with no fold, since the view's `matched` is clear; folds act
from the next ROUTE.

The next state's deferred fields are the view's: a ROUTE loads none of
them. The chips, in the same step, drive the other half of the buffer
word with `value(ROUTER_OUTPUT)`, the router output computed from the
state before the step (sections 6.11, 6.14), and their global pins with
`value(MESSAGE_PRESENT)` (section 6.15).

### 6.5 Deferred transfers

BETA's STORE loads RBI from RBP [BETA p. 8]; LOADA resets heart-out
[BETA p. 17]. Two sequences of TMC's heart tester issue ROUTE and LOADA
pairs with no STORE between them: the flush before each forward switch
pattern, 27 ROUTEs that read a zero word, and the hold-merge test, 25
ROUTEs that read the hold word and the store word in turn; TMC's comment
on every one of those LOADAs says that it primes the heart
(`heart-tester.lisp`). Both fit only a heart whose rows take the buffer
bits the previous ROUTE read, so LOADA copies RBP into RBI as STORE
does: under a copy at STORE alone, each flush feeds every row the last
word the previous pattern read, and the simulated switch test then
mismatches 206 values on each kind, while the hold-merge test mismatches
228 of 252 values on the Boxer and 180 of 252 on the Beta (inference
`router-transfers`; research survey §40.1, finding 11). The switch steps
themselves cannot separate the two, since each step masks heart-out with
a logical AND whose STORE comes between its LOADA and the next ROUTE.
Their heart-out lists fit a heart-out that LOADA loads with the exit
bits rather than clears (research survey §40, finding 2), and the
function-box tester's comment says that the heart-out latch is loaded by
a RUG write or a LOADA (`function-box-tester.lisp`,
SEND-SLICE-TO-COMBINER; same inference). The message-parity tester
follows a write of register 25 with a LOADA so that both of the
checker's latches hold the written value, so LOADA also copies each
parity unit's first latch into its second (same inference; research
survey §40, finding 7). A STORE's CUBE field carries the llsr's
message-parity command (manual §7.2).

**The pending field** (section 5.2) records those effects per section.
`next_latches()` keeps it from each clocked section's cycle:

```text
next_pending(cycle, pending):
    if cycle is ROUTE, or a RUG-W-A or RUG-W-C of a router register:
        return 0
    if cycle.op == LOADA:
        return pending | LOADA
    if cycle.op == STORE:
        return (pending & LOADA) | STORE | cycle.store.cube << CUBE_SHIFT
    return pending
```

A section whose cycle is a router action clears its field at commit; the
action's receive has written the effects into its next state first.

**The view.** The deferred fields are the five latches those effects
load, kept in the chip's `router_deferred` owner (section 5.3). One
function builds a chip's view from its state and its section's pending
field. Every router action, every getter and every read of a router
value works from the view and from nothing else:

```c
/* One chip's router as its section's pending field makes it: the live
   fields as stored, the deferred latches with the pending LOADA and
   STORE applied (section 6.5). */
typedef struct router_view {
	const router_live_t	*live;
	router_deferred_t	 deferred;
} router_view_t;

router_view_t	router_view(const router_chip_t *chip, uint8_t pending);
```

```text
router_view(chip, pending):
    v.live = &chip.live
    v.deferred = chip.deferred
    if pending & (LOADA | STORE):
        v.deferred.rbi = chip.live.rbp
    if pending & LOADA:
        v.deferred.heart_out = chip.live.exit[0]
        v.deferred.parity_out_2 = chip.live.parity_out
        v.deferred.parity_in_2 = chip.live.parity_in
    if pending & STORE:
        v.deferred.parity_cmd = (pending >> CUBE_SHIFT) & 0xf
    return v
```

The stage functions of section 6.4 take a `const router_view_t *` and
never the chip. Only `router_view()` and commit name `chip.deferred`: a
receive writes its next state's `deferred` from the view, then the
action's own change (a ROUTE changes none; a write of register 28 sets
`heart_out`), and commit copies it with the rest. No code path can read
a deferred latch without the pending effects, so no list of readers
keeps the effects exact.

The sources of every copy (RBP, the exit bits, the parity units' first
latches) change only in router actions, and the parity command is the
last STORE's in both models, so the view equals the state the eager
copies would leave (invariant R4). A view copies one pointer and five
bytes, not the chip's state, so the wire output read in every latching
bundle stays cheap (section 12).

### 6.6 Injection and grant

A processor requests injection by holding 1 in REQUEST, which the 1991
microcode writes with a STORE to flag 6 at the start of each petit cycle
(`router-uc.lisp`). The free injector rows are the rows r < I with
`inject_p` and `empty_p` set. In ascending processor order, the j-th
requesting processor is granted the j-th free row in ascending row order,
while rows remain (manual §7.2; ARC61 tape 2,
`diagnostics/router/component/f6101/grant-tester.lisp`; the assignment is
inference `router-grant`).

- **Writing flag 6** loads REQUEST from R in every processor, whatever
  COND (inference `request-write`). BETA's table of flags says a write
  of flag 6 strobes what the last LOADB read into the router's request
  latch [BETA p. 5]; R holds that bit, since LOADB loads B and R from
  memory and only a RUG-NEWS loads R otherwise (`design-array.md` §5.3).
  The carry plays no part. The 1991 microcode sets the carry table to
  pass B in the llsrs that write flag 6, and receives a delivered bit
  into B by a LOADA with BSEL in the same llsrs (`router-uc.lisp`, the
  llsr macro), so a reading in which flag 6 took the carry would
  request with the delivered bit where BETA's reading requests with the
  bit the LOADB read.
  COND plays no part either, though a STORE writes the other flags only
  where COND is 1 [BETA pp. 4, 8]. The llsrs of the 1991 send's phase 1
  that write flag 6, at cycles 63 and 0, read the send flag with their
  LOADB and take COND from the test flag, the llsr macro's default; the
  send's set-up clears the test flag in every processor before the
  first petit cycle, and later llsrs set it only where a message was
  received (`router-uc.lisp`, DELIVERY-SETUP, the phase 1 and receive
  llsrs). Under a write masked by COND no processor would request in
  the first petit cycle and no send could deliver. The 6.1.04 image's
  send routine does the same: each of its STOREs to flag 6 in a recorded
  run finds COND 0 in every processor (research survey §48, findings 1
  and 2). BETA also lets some route operations load REQUEST
  [BETA p. 15] (question 8 of section 16.3), which would let a send
  request through its ROUTEs instead; but the send names flag 6 as the
  write flag only in the two llsrs that inject and the sink flag in all
  the others, a choice that matters only if the STORE loads REQUEST
  (research survey §48, finding 3).
- **Reading flag 6** returns, per processor, NOT REQUEST OR granted: 1
  for a processor that did not request or would be granted, 0 for one
  that waits (`router-grant`; the microcode keeps its send flag where it
  reads 0, manual §7.2).
- **Row inputs at a forward ROUTE.** A row with `empty_p` clear takes its
  buffer bit, bit r of the view's RBI. A free row granted to processor
  p takes R[p], the bit the LOADB of the same llsr loaded. Any other row
  takes 0. While the parity code is 3, every row takes the input-end
  unit's second latch instead (section 6.13).
- **REQUEST** does not change in ROUTE (`router-grant`); BETA says route
  operations may load it [BETA p. 15], and the grant tester, by default,
  reads REQUEST back after its ROUTE and expects the value it wrote
  (`grant-tester.lisp`; research survey §49; section 16.3, question 8).

### 6.7 The heart: decisions

A column decides once per message, when the message's present bit is in
its H latches and the address bit for its dimension is in its S latches.
Taking rows from the top, with grant entering row 0 as NOT `bad_wire[d]`
and full entering row 0 as 1:

```text
valve(r)     = grant(r) AND ((S(r) AND H(r)) OR (desperate(r) AND full(r)))
grant(r + 1) = grant(r) AND NOT valve(r)
full(r + 1)  = full(r) AND H(r) AND NOT valve(r)
merge(r)     = NOT full(r + 1)
dimension[d] bit 2r     = NOT valve(r)
dimension[d] bit 2r + 1 = NOT merge(r)
```

At most one row valves per column: the first row from the top that
either holds a message whose address bit is 1 or has desperation routing
enabled with every row above it holding a message. Every row at or below
the first hole merges, a hole being a row with no message or the valved
row. The bottom row merges whenever any row is a hole, so the message
arriving on wire d always finds room when desperation routing is enabled
on the bottom row, as the 1991 software sets it. This is the CM-1
router's algorithm, with desperation routing enabled per row where the
CM-1 always uses the bottom row (manual §7.2, after RTR89 p. 9).

The 1991 decision table has 38 rows in two forms, 14 and 24, which give
115 completions once each don't-care input is taken both ways. The rule
fits all of them, and every hold-merge, desperation and all-bad-wire
value of TMC's heart tester as the tester runs its patterns, 264 for
each kind, for the Beta and the Boxer
(`research/router/heart-decision.rb`; research survey §40, finding 1,
and §40.1, findings 11 and 12). The table names no column. Two
assignments of its five inputs and three outputs fit it, related by the
rule's symmetry: the second exchanges the address bit with the
desperation enable and the present bit with full. The tester's named
patterns, which say which slice holds the address bits and which the
desperation enables, fix the one used (inference
`router-heart-decision`, rated strong). For 3 of the 32 combinations of
the inputs, each with address bit 1 and present bit 0, neither form
gives every output and no pattern of the tester reaches them, so the
rule's outputs there rest on no recorded value. The selection table
beside it is not used: its columns are unnamed and no reading of it was
checked (section 16.3). A decision reads the latches after this ROUTE's
shift and takes effect from the next ROUTE: the shift of the ROUTE that
decides uses the dimension registers as they were before it.

### 6.8 The heart: forward data path

Each cell has S and H latches (P235 col. 13). A message enters column 0
one bit per ROUTE: its present bit, then the relative cube address bits
a_0 to a_11, the bank bits, the processor bits, the data and the parity
bit (manual §7.2). The model's forward data path (inference
`router-heart-path`):

- **Modes.** Column d's mode comes from the last cycle c: **hold** when
  2d + 2 ≤ c ≤ 2d + 12, **release** when c = 2d + 13, **shift** otherwise.
- **Outputs.** From the current latches, row r of column d outputs
  out(d, r) = S(d, r) under hold and H(d, r) otherwise. A valved row's
  output goes to wire d, complemented under release, and is withheld from
  the row: gated(d, r) = 0 for a valved row, out(d, r) for any other.
- **Between columns.** The bit row r passes into column d + 1 is
  pass(d, r) = gated(d, r), or, when row r merges, gated(d, r + 1), the
  bottom row taking Cube-In[d], the bit that arrived on wire d.
- **The ROUTE.** Every column at once, from the state before the ROUTE:
  S(0, r) takes row r's input and S(d, r) takes pass(d − 1, r); H(d, r)
  takes S(d, r) except under hold; the exit bits are pass(11, ·), which
  enter `exit[0]`, the older exit bits moving to `exit[1]`; and
  `last_cycle` takes this ROUTE's `cycle`.
- **Wires.** Wire d carries the OR, over column d's valved rows, of
  out(d, r), complemented under release, computed from the current
  latches and modes. The chips drive it under WDS 19 and register 26
  shows it.
- **Other fields.** The `xor` field changes nothing; TMC's heart switch
  test issues every even cycle with `xor` 15, and the model reproduces it
  from `cycle` alone (section 16.3).

The reading reproduces every heart-out and cube-out value of TMC's
forward heart switch test, 768 for each kind, with the twelve patterns
run in order on one machine and each pattern's flush starting from the
state the previous pattern left. Nine variants each mismatch on 101 to
565 values; among them are modes taken from the current ROUTE's
`cycle`, a hold window two cycles shorter or longer, the wire output one
ROUTE late, heart-out without the LOADA latch, the bottom row merging
the next wire, and RBI loaded by STORE alone
(`research/router/heart-switch.rb`; research survey §40, finding 2, and
§40.1, finding 11). The path has the shape the CM-1 router's heart has:
two bits of storage per message in each column, two bit-times per
column, and each column holding its address bit until the rest of the
address has passed, so that the cube address rotates (manual §7.2, after
RTR89 p. 13).

**Worked example: address bit a_0 in the 1991 schedule.** The 1991
microcode issues `cycle` 0, 1, 2 and so on, one per llsr
(`router-uc.lisp`), so the last cycle is always one less than the
current. The present bit enters S(0) at cycle 0; with every column
shifting, it reaches H(0) at 1, S(1) at 2, H(d) at 2d + 1, and leaves
column 11 at cycle 24. Bit a_0 enters S(0) at 1 and H(0) at 2, so column 0
decides at cycle 1 with the present bit in H and a_0 in S. From cycle 3
column 0 holds (last cycle 2 to 12): H(0) keeps a_0 while a_1 to a_11
pass from S(0) straight to column 1. At cycle 14 (last cycle 13) column 0
releases a_0 into S(1); a row that valved sends it on wire 0 instead,
complemented, and the far chip's merged bottom row takes it into S(1) in
the same llsr. Column d holds while the last cycle lies in 2d + 2 to
2d + 12, so a_0 then passes each column after 0 through its S latch: S(d)
at 13 + d, S(11) at 24, and it leaves column 11 at cycle 25. Bit a_d
leaves at 25 + d in the same way. These are the cycles at which the 1991
microcode checks the present bit for 1 (cycle 24) and the twelve address
bits for 0 (cycles 25 to 36); the bank bits leave at 37 and 38 and the
processor bits at 39 to 42, of which the cell address latched at 41
takes the three that have left and the one about to leave (section 6.10)
(`router-uc.lisp`; manual §7.2).

### 6.9 The heart: backward data path

Backward, replies retrace the forward paths. The 1991 forward pass saves
17 registers of every petit cycle at the end of its delivery phase 4,
after the match at cycle 43 and latch-deliver at cycles 44 and 46: RUG
registers 0 (empty-p and eject-p), 1 (request), 2 (the match boxes), 3
to 14 (the dimension registers), 20 (forward and backward
message-present) and 28 (heart-out and deliver-p). The backward pass
writes them back, petit cycle by petit cycle in reverse order, and
routes with `cycle` 0, so that no column holds, releases or decides; the
first ROUTE of each backward petit cycle issues snarf 5, match (ARC61
tape 2, `paris/hardware/router/f6102/backward.lisp`, the trace table and
BWD-ROUTE; `router-uc.lisp`, the end of delivery phase 4, which calls
SAVE-PETIT-TRACE-SUB of
`paris/hardware/common/f6101/common-news-router.lisp`; research survey
§40.1, finding 14). The cell addresses are not replayed. BWD-INIT writes
cell-address-0 as 0x3210 and, on a machine without Betas,
cell-address-1 as 0x54, so that combining row r names processor r; it
writes router-mode with the OR function and the backward bit, so that
`inject_p` and `desperate` are 0 (`backward.lisp`, BWD-INIT). Each reply
bit reaches R from SPRINT's transposer A, one per llsr, in a RUG-NEWS
cycle (`backward.lisp`, TA-TO-R-LATCH), so the backward pass depends on
the transposer model (`design-sprint-fpu.md`). The model's backward data
path (inference `router-heart-backward`):

- **Entry.** A latch E takes, in each ROUTE, the bits entering the heart
  at column 11. A combining row r < K with `deliver_p` set takes R of
  processor `cell_address[r]`. A row folded into a root (section 6.11)
  takes the bit its root takes, so that one reply fans out to every row
  the forward pass combined into the root; TMC's trace table says that
  the match boxes act as fan-out nodes (`backward.lisp`). A folded row
  takes its root's bit even where its own `deliver_p` is set, which the
  1991 schedule never leaves, its latch deliver following the match,
  though other ROUTE sequences can, for example a latch deliver while
  `matched` is clear and then a match (section 6.10); that the fold wins
  there is part of the inference. Every other
  row takes its buffer bit, bit r of the view's RBI. While the parity
  command is 4, every row takes the output-end unit's second latch
  instead (section 6.13).
- **Columns.** The stream crosses column d through one latch per cell,
  S(d, r). In a ROUTE every column computes, from the current latches,
  what enters S(d): the stream y leaving column d + 1 (E for column 11)
  passes column d's switch backward. A valved row takes H(d, r), the bit
  that arrived on wire d at the previous ROUTE; a row below a merged row
  takes that row's bit, y(r − 1); a merged row with neither a merged row
  above it nor a valve takes 0; every other row keeps y(r).
- **The ROUTE.** Every S loads; H(d, r) takes Cube-In[d] in a valved row
  and 0 in every other row; E loads; `exit[1]` takes `exit[0]`, and
  `exit[0]` takes E as it stood before the ROUTE, except that its bottom
  row takes Cube-In[11] when column 11 merges its bottom row; `last_cycle`
  takes `cycle`.
- **Wires.** Wire d carries the bottom row of what S(d + 1) takes at
  the next ROUTE, computed from the current latches; wire 11 carries
  the bottom row of what E takes. The bottom row combines nothing, so E
  takes its buffer bit there, from RBI, or under parity code 4 the
  output-end unit's second latch. Every llsr's LOADA, and its STORE,
  loads RBI from RBP, and the LOADA loads the second latch from the
  first, before the llsr's ROUTE (section 6.5), so wire 11 carries bit
  B − 1 of RBP, or of the output-end unit's first latch while code 4 is
  the parity command: the bit the next ROUTE enters, as the transfer
  before it will load it. A chip drives its wires in its latching
  bundle, and the 1991 llsr's LOADA falls between the even chips' bundle
  and the odd chips' (section 3.3); on a machine of 4,096 chips, the
  only size whose chips join wire 11, both therefore send the bit their
  own next ROUTE enters. Two cases fall outside that, both part of
  `router-heart-backward`:
  - *A change of select.* The parity command the next ROUTE uses is the
    CUBE field of the llsr's STORE, which comes after both groups send,
    so in the llsr whose STORE turns code 4 on or off wire 11 follows
    the command before it, and the bit it carries is not the one E
    takes. No 1991 routine issues code 4: `backward.lisp`'s select
    STORE carries code 2 (section 6.13). TMC's backward router tester
    issues it, on one chip.
  - *Back-to-back ROUTEs.* A ROUTE with no LOADA or STORE since the
    last ROUTE enters the RBI it finds, not RBP. Neither TMC backward
    schedule issues one.

  That a chip sends RBP's bit rather than its RBI's is the reading's
  core. *Evidence:* a reply that waits in the bottom row's buffer after
  crossing dimension 11 and goes back across wire 11 then reaches the
  far chip's valved row on the ROUTE that enters the same bit of a
  reply fetched from R there, for an even sender as for an odd one.
  Under wire 11 carrying the view's RBI, an even chip sends the word
  before, and on the full system at 65,536 processors *Lisp's default
  get gave 32,768 of 65,536 reversal values wrong, each the right value
  shifted left one bit, with every other value right; the reversal
  sends every message across all twelve dimensions, so each reply
  crosses wire 11 from a buffer, and half the senders are even
  (research survey §59). Unit tests pin both senders, and the latch
  wire 11 reads under a select (section 11.2).
- **Exit.** The bits leaving column 0 in a ROUTE are what column 0
  passes on, the bits S(0) takes in that ROUTE. The route bus gives
  processor p the S(0) bit of the row granted to p by section 6.6's
  rule, applied to the replayed REQUEST and `empty_p` with every
  injector row r < I taken as enabled: BWD-INIT writes `inject_p` 0, and
  a 1991 get delivers its replies. The empty-p a petit cycle saves is
  the one its injection used, since nothing the 1991 schedule issues
  between the cycle-63 latch empty-p and the save writes it (section
  6.10). The router output is the bits leaving column 0 in the ROUTE,
  with the parity filler (section 6.14), so the bits a ROUTE writes into
  its buffer word are the ones the route bus shows until the next
  ROUTE. A reply that waits in a buffer between two petit cycles
  therefore re-enters the heart in the next one on the ROUTE that
  enters the same bit of a reply fetched from R (*The buffer loop*,
  below).
- **The other stages.** The address checker does nothing: `check` is
  either, snarf 0 does nothing, and snarf 5 sets `matched`, so that the
  folds the replayed match boxes and `fwd_msgp` give hold again (section
  6.11). The match boxes do not change in a backward ROUTE. The
  ejector's stages shift as in every ROUTE, the first taking `output`
  as the ROUTE before wrote it, which after a backward ROUTE is the
  backward router output, and the backward route bus does not read them
  (section 6.12; whether a backward ROUTE moves them is part of
  inference `router-eject`).
- **Modes.** A backward ROUTE shifts every column, whatever the cycle
  field of the ROUTE before it; hold and release are forward
  mechanisms. The 1991 software issues such a ROUTE: a get's forward
  done-check routes at cycle 29 (`router-uc.lisp`,
  GENERATE-DELIVERY-PHASE-3; `sprint-router.lisp`,
  GENERATE-SPRINT-DELIVERY-PHASE-3) and nothing issues a ROUTE between
  it and the first BWD-ROUTE, so a forward ROUTE there would find
  columns 9 to 11 holding and column 8 releasing. That the software
  issues it is no evidence for the rule: only that first BWD-ROUTE
  follows cycle 29, every later one follows cycle 0, under which every
  column shifts, and the bits the held columns would keep are the
  forward pass's stale bits, not replies, which enter E at that ROUTE
  and reach the columns only later; so a get's replies come out the
  same under any reading in which held columns keep stale bits. No
  source states what the backward heart does with the last cycle: the
  routing patent describes the backward flow and says nothing of hold
  (P235 cols. 12-19), BWD-ROUTE's own note calls its `cycle` of 0 a
  guess (`backward.lisp`), and the backward heart switch test runs at
  `cycle` 62, under which every column shifts in either reading. The
  rule is part of inference `router-heart-backward`, and its weakest
  point.
- **Limits.** A backward ROUTE whose `cycle` is a decision cycle, whose
  `check` is not either, or whose `snarf` is neither 0 nor 5, stops as
  `part-unmodeled`: no source shows the backward heart in those cases,
  and the 1991 software issues none (BWD-ROUTE uses `cycle` 0, `check`
  either and `snarf` 0 or 5).

**The buffer loop.** A reply delivered in some forward petit cycle
travels back through every petit cycle in which its message waited: the
backward pass replays that later petit cycle first, the reply leaves
column 0 there into the row's buffer, and in the replay of the earlier
petit cycle the row, which does not deliver there, takes the buffer
bits. When the bits leave column 0, which ROUTE writes them, and which
word the entry takes them from decide whether a buffered reply comes
back in step with the replies fetched from R. The model's reading is
that the router output is the bits column 0 passes on in the ROUTE,
which S(0) takes in it, and that the entry takes the word the llsr's
LOADA copied from RBP into RBI (section 6.5); both are part of
inference `router-heart-backward`. Both TMC schedules that run the
backward router place their buffer words so that, under this reading,
a reply bit written in the ROUTE that brings it out of column 0
re-enters in the ROUTE that enters the same bit of a reply fetched from
R:

- *TMC's backward router tester.* With reply bit k loaded into R before
  ROUTE k + 1, its ROUTE 0 reads the first buffer word b with `odd`
  set, which its comment says lines the buffer pipe up with the llsr
  pipe; ROUTE k reads b + k. Its ROUTE 13, which its comment says
  brings the first data bit to the router output for the next llsr,
  addresses b with `odd` clear, and ROUTE 13 + k addresses b + k, while
  the llsr before ROUTE 14 + k receives bit k (`backward-router-tester.lisp`,
  SIMPLE-BACKWARD-PETIT-CYCLE). A ROUTE with `odd` set reads the half a
  ROUTE with `odd` clear writes (section 6.14), so the word ROUTE 13 + k
  writes in one petit cycle is the one ROUTE k reads in the next, and
  its RBI copy enters at ROUTE k + 1 beside R's bit k: ROUTE 13 + k
  must write bit k, which column 0 passes on in that ROUTE and which
  S(0) holds only after it. The last data ROUTE, ROUTE 13 + L for a
  reply of L bits, addresses a scratch word, which its comment says is
  for the parity bit; under this reading it writes there the parity bit
  that the select before ROUTE L + 1 entered behind the data.
- *The 1991 get.* For a reply of L ≥ 13 bits a backward petit cycle is
  L + 15 llsrs; llsr k fetches reply bit k − 1 into R for k from 1 to L,
  and the llsr before ROUTE 14 + j receives bit j. Each llsr's LOADA
  decrements the buffer pointer, which wraps from −1 to L + 1, toggling
  the odd flip-flop, so a word recurs every L + 2 llsrs with `odd`
  toggled, and the word ROUTE 13 + j writes is the one ROUTE j of the
  next petit cycle reads (`backward.lisp`, BWD-INIT, BWD-LLSR and
  DO-PETIT-CYCLE). The same timing follows. DO-SHORT-PETIT-CYCLE, for
  replies of at most 12 bits, numbers its ROUTEs as the tester does: it
  fetches in llsrs 1 to L, selects in llsr L + 1 and receives in llsrs
  14 to 13 + L, so bit j leaves column 0 in ROUTE 13 + j there too.
- *The backward checker.* Both schedules clear the input-end parity
  unit, which backward takes the bits leaving column 0 (section 6.13),
  with code 1 in ROUTE 12, the ROUTE before bit 0 leaves column 0, and
  DO-PETIT-CYCLE's comment assumes no pipeline delay between the heart
  and the parity units. Under the reading the unit's sum starts with
  bit 0; with S(0) as it stood before the ROUTE it would take, in
  ROUTE 13, the bit before bit 0.
- *The full system.* With the router output taken as S(0) before the
  ROUTE, each buffer a reply waited in delayed it one llsr. On the
  8,192-processor machine *Lisp's default `pref!!`, Paris's get, gave
  8,191 of 8,192 values wrong on the reversal permutation in the run
  that found the fault (`historical/qemu/runs/starlisp-1`, run r1) and
  8,190 in the recorded run of research survey §59, and on the identity
  address 2,560 of 8,192 processors received their own value shifted
  left, one bit for each buffer the reply passed through. Under this
  reading the replay of the recorded run delivers every reversal reply
  on chips 0 and 1 intact, and the same runs on the full system give no
  wrong value at 8,192 or at 65,536 processors (research survey §59).

Another reading aligns the 1991 get's loop as well: the entry taking
the word its own ROUTE reads, rather than RBI, with the router output
as S(0) before the ROUTE, so that ROUTE 13 + k writes bit k − 1 and
ROUTE k enters it beside R's bit k − 1. The model rejects it. In the
tester it loses the last buffered bit: ROUTE L, which would have to
enter bit L − 1, reads the scratch word, and the tester's checking
ROUTE after ROUTE 13 + L overwrites that word with the bit that left
column 0 before it, the parity bit. Its ROUTE 0 would read a word that
holds no reply bit, against the tester's comment, and the backward
entry would take its buffer bits by a path the forward rows, which take
RBI (section 6.5), do not have. `tests/test_router.c` runs both
schedules on a reply that waits one petit cycle in a buffer, the
tester's with its parity commands, which fails under either other
reading (section 11.2).

The core of the reading, the entry from R through the cell addresses, the
columns, the H latches as wire inputs, the wires, heart-out and the route
bus, reproduces every heart-out, cube-out and delivered value of TMC's
backward heart switch test, 792 for each kind, from the state the
tester's flush leaves; seven variants, among them one wire-input latch
per column, the current Cube-In taken directly, the wires taken from the
S latches, the entry without its latch and the route bus one latch late,
each mismatch on 29 to 541 values (`research/router/heart-backward.rb`;
research survey §40, finding 3). The 1991 microcode's own estimate agrees:
it expects nothing delivered for 13 llsrs, the time to cross the heart
plus one (`backward.lisp`, DO-PETIT-CYCLE). The switch test exercises
neither the entry from RBI, nor the fan-out, the router output, the grant
mapping of the exit or wire 11's source; the backward router tester's
sequences and the 1991 get test them (sections 11.3, 11.5). S is
shared with the forward path, so after a change of direction the heart
holds the other direction's bits until they leave; the 1991 software
discards what leaves in the first 13 llsrs (`backward.lisp`).

**Worked example: the first wire outputs of a backward switch pattern.**
TMC's pattern 6 valves and merges the bottom row of columns 6 to 11 of a
Boxer and switches nothing in rows 0-5. After the flush every latch is 0.
In the first ROUTE, Cube-In holds 933 (bits 0, 2, 5, 7, 8 and 9), and
every H(d, 6) of columns 6 to 11 takes bit d of it. Wire d carries the
bottom row of what would enter S(d + 1); for d = 5 to 10 that row is
valved, so it carries H(d + 1, 6): bits 6 to 11 of 933, read as wires 5
to 10, give wires 6, 7 and 8. Wire 11 carries the entry's bottom row, 0,
and wires 0 to 4 carry the bottom row of unswitched columns, which the
flush left 0. Cube-out reads 0x1C0, 448, which the tester lists as
observed. After the second ROUTE, with Cube-In 3226, the same reasoning
gives wires 6, 9 and 10, 1,600, again as listed.

### 6.10 The address checker

Per combining row the checker keeps one bit, `checking`, the zero
detector. The code names are TMC's [`router-utils.sbin4`]. The
snarfifier tester's comments describe actions 2 and 6 and latch
deliver's deliver-p, and the match-box tester has latch message-present
set every match box [ARC61 tape 2,
`diagnostics/router/component/f6101/snarfifier-tester.lisp`,
`match-box-tester.lisp`; research survey §40, finding 5]. The rest is
inference `router-snarf`: the way the checks accumulate, which bits they
read, latch empty-p's formula, latch deliver leaving `empty_p` alone, and
what latch message-present loads. In each forward ROUTE, with o the
row's exit bit of this ROUTE:

1. **Check:** `checking` &= pass(check, o), where `neither` fails, `check
   for 0` passes a 0, `check for 1` passes a 1 and `either` passes all.
2. **Snarf action,** after the check:
   - 1, latch empty-p: `empty_p` ← `checking` OR NOT `msgp_out`;
   - 2, reset the zero detectors: `checking` ← `eject_p`;
   - 3, latch message-present: `fwd_msgp` ← the view's heart-out, every
     match box ← 1 and `matched` ← 0 (section 6.11);
   - 5, match: `matched` ← 1, and the combiner's state resets (section
     6.11);
   - 6, latch cell address: `cell_address` ← the processor bits, oldest
     in bit 0: `exit[1]`, `exit[0]` (both as before this ROUTE), o, and
     the exit bits the next ROUTE would produce from the state after this
     one; the next ROUTE's Cube-In[11] cannot reach them, since it enters
     only column 11's bottom row, and the bottom row has no cell address
     (B − 1 ≥ K on both kinds);
   - 7, latch deliver: `deliver_p` ← `msgp_out` AND `checking`; the
     ejector's last stage takes the deliver-p this ROUTE replaces
     (section 6.12);
   - 0 does nothing; 4 is reserved and stops as `part-unmodeled`.

`msgp_out` is a row's message-present bit "out of the combiner", as the
snarfifier tester's comment calls what latch deliver reads: `fwd_msgp`,
but 0 in a row folded into another (section 6.11). Rows K and above have
no checker: their `checking` is 0, so they empty only when they hold no
message. The snarfifier tester's expected values fit latch empty-p's
formula: after a check that passes, every combining row reads 1; after
one that fails, 0; with one row's eject-p clear, that row and the rows
without a checker read 0 (research survey §40.1, finding 17).

`empty_p` 1 means empty. The heart and snarfifier testers write 0 so
that a ROUTE reads every buffer, and the grant tester writes 1 to make a
buffer look empty, as their comments say (`heart-tester.lisp`,
`snarfifier-tester.lisp`, `grant-tester.lisp`); cold boot writes all
ones to the empty-p field of an idle router (section 6.19). The
snarfifier tester's error messages word the two values the other way
round; its expected values follow the formulas above.

**Latch deliver and empty-p.** The snarfifier tester's header comment
has latch deliver also load empty-p, with latch empty-p's formula. Its
sequences cannot tell: each latch deliver it checks is followed by a
latch empty-p before it reads empty-p. The model leaves `empty_p` to
latch empty-p and to writes of register 0, against the comment, because
of the 1991 schedule. A row whose `empty_p` is clear feeds the heart
from its buffer for the whole petit cycle, and a buffered message longer
than 45 bits, as a 32-bit send's is, still has bits to enter after the
latch deliver of cycle 44. The formula gives 1 in every row whose exit
holds no message or a message at its destination, whatever the row's
buffer is still feeding, as when the buffered message has left the row
by a wire. Under the comment's reading such a row's input would switch,
from cycle 45, to R of a processor granted the row, or to 0, and the
buffered message would lose the rest of its bits. A message injected in
the same petit cycle would not, since its row's `empty_p` was already 1,
so only a message that waited in a buffer tells the readings apart
(section 11.5). Under the model's reading the cycle-63 latch empty-p at
the start of each petit cycle is the one writer, and the empty-p each
petit cycle saves for the backward pass is the one its injection used
(section 6.9; research survey §40.1, finding 17).

Latch message-present reads heart-out, the exit bits a LOADA latched
after the previous ROUTE, while the checks read this ROUTE's exit bits.
The 1991 schedule shows both: it latches message-present at cycle 24,
when heart-out still holds the bit before the present bit, and its
comment explains that the latch was moved there from cycle 25 to clear
the match boxes in time; at the end of the cycle-25 llsr it copies
register 28 into register 20, which under this model puts the present
bits, then in heart-out, into `fwd_msgp` (`router-uc.lisp`, the llsr
macro; research survey §40, finding 4).

### 6.11 The match boxes and the combiner

A match box per pair of combining rows i < j holds 1 while the two rows'
heart-out bits have agreed since the last latch-message-present, up to
the match. Box (i, j) is bit T(K − 2 − i) + (j − i − 1), with
T(n) = n(n + 1)/2: TMC's own simulation of the match boxes compares, for
each bit, the rows its location table names [ARC61 tape 2,
`defs/beta/f6101/constant.lisp`, the Boxer's and the Beta's match-box
location tables;
`diagnostics/router/component/f6101/match-box-tester.lisp`]. Every
forward ROUTE whose view has `matched` clear ANDs agreement of the
view's heart-out into every box, ahead of the snarf action, whose
writes stand over the comparison's (section 6.4, steps 6 and 7). So the
match at cycle 43 compares the present bit, the twelve address bits,
the bank bits and the processor bits (heart-out at cycles 25 to 43
holds the exit bits of 24 to 42), the last of them in its own ROUTE. A
ROUTE whose view has `matched` set leaves the boxes alone, so they
keep, until the next latch-message-present, the values the match saw
(inference `router-combine`).

**Folds.** While `matched` is set, each row j with `fwd_msgp` set folds
into f(j), the lowest row i < j whose box (i, j) is 1 and whose
`fwd_msgp` is set, if there is one. A row's root is the row reached by
following f to a row that does not fold, at most K − 1 steps, and the
rows with one root form its class (manual §7.2: the higher-numbered row
is folded into the lower; the order for three or more rows is inference
`router-combine`). Boxes the comparisons load are consistent, since
agreement is transitive, so every row of a class folds straight into its
root; boxes a register write loads need not be, and following f still
gives every row one root. The folds are derived from the boxes,
`fwd_msgp` and `matched` whenever a stage needs them, and are never
stored, so no state can hold a fold the boxes do not show.

**Why the boxes stop comparing.** The folds are derived from the boxes,
so boxes that went on comparing after the match would clear wherever
the combined messages' data differ, and undo a combining send's folds
in the middle of its data. The other way to keep the folds is to latch
them at the match in a field of their own and let the boxes go on
comparing (section 15). Nothing the 1991 software does tells the two
apart. A send combines alike under both. A get's forward messages carry
no data, so two requests for one address carry the same bits after the
match as before it (`router-fe.lisp`, PHYSICAL-GET; research survey
§40.1, finding 14): boxes that went on comparing would still show the
match when the forward pass saves them, and the backward match would
recreate the same folds from them. TMC's trace table, which says that
the replayed boxes act as fan-out nodes, fits both (`backward.lisp`).
The two differ only in what register 2 shows after a match whose
messages differ after it, which no recorded value covers. The model
takes the boxes that stop, for simplicity alone: no stored fold, and no
relation to keep between a fold field and the boxes (inference
`router-combine`).

**Matched.** Latch message-present clears `matched` and sets every box to
1; match sets `matched` and resets the combiner's state, `max_dropped`
and `add_carry` taking 0. These three fields are the combiner's latches.
While `matched` is clear nothing combines, and `max_dropped` and
`add_carry` keep their values; the match resets them before a
combination reads them (inference `router-combine`).
A fold leaves `fwd_msgp` set: the bit latch deliver and latch empty-p
read is `msgp_out`, `fwd_msgp` AND NOT folded (section 6.10), so a
folded row delivers nothing and empties at the next latch empty-p
(research survey §16, finding 12). Backward, the match at the first
ROUTE of each backward petit cycle sets `matched` again. The forward
pass's last petit cycle ends at its done-check, the phase-3 llsr of
cycle 29, after latch message-present has cleared `matched` and before
cycle 43's match; the change log of `backward.lisp` records the
backward match as a fix to the combiner's fan-out (`router-uc.lisp`,
phase 3; research survey §40.1, finding 14).

**Output.** From the ROUTE after the match until the next
latch-message-present, each root outputs its class's combination of its
members' heart-out bits, bit by bit, and folded rows output 0:

| `fop` | Output of a class | Source |
|---|---|---|
| 0, max | OR of the bits of the members not dropped; a member drops at the first bit at which it holds 0 and another member not dropped holds 1 | function-box tester (manual §7.2) |
| 1, add | serial sum, least significant bit first, with a carry of up to K − 1 | same |
| 2, OR | OR of the bits | same |
| 3, overwrite | the root's bits | match-box and function-box testers |

A row alone in its class outputs its own heart-out bit under every
function, and rows K and above, which have no combiner, output their
heart-out bits. A class of one neither reads nor changes the combiner's
latches: a register write of the boxes or of `fwd_msgp` can split a
class in the middle of a combination, and its rows then output their
own bits, not a stored carry or drop. The latches keep their values
across such a write, whatever class a root then has; only a match
resets them. No source describes a class changing mid-combination;
the rule is part of `router-combine`. That a fold takes effect only from the ROUTE after the
match is part of `router-combine`; the function-box tester's sequences
check it (section 11.3).

### 6.12 The ejector and the route bus

The **ejector** carries the router output to the processors. Forward, it
is a chain that starts at `output`, the router output as the last ROUTE
wrote it (section 6.11), and runs through three **stages**,
`eject_stage[0]` to `eject_stage[2]`, each a latch of one bit per
combining row that only ROUTE loads. Rows K and above have no ejector
(section 5.5), so their bits never enter it: low(K), the mask of the K
combining rows, bits 0 to K − 1, cuts them off. Every ROUTE that runs,
forward or backward, shifts the stages one place, computing them from
the view (section 6.5), whose `output`, stages and `deliver_p` are the
state before the ROUTE (inference `router-eject`):

```text
eject_shift(view, snarf):               every ROUTE that runs
    next.eject_stage[0] = view.output AND low(K)
    next.eject_stage[1] = view.eject_stage[0]
    if snarf is latch deliver:
        next.eject_stage[2] = view.deliver_p    as the ROUTE finds it
    else:
        next.eject_stage[2] = view.eject_stage[1] AND view.deliver_p
```

Forward, the route bus gives processor p the OR, over the combining rows
k whose `cell_address[k]` is p, of bit k of `eject_stage[2]` (manual
§7.2: two rows delivering to one processor are ORed). A LOADA with BSEL
on a chip whose WDS is 19 loads B from it [BETA p. 7]. Backward, the
route bus is section 6.9's exit and does not read the stages.

**Delay.** A bit that leaves the heart in some ROUTE is latched into
heart-out by the next LOADA, enters `output` through the combiner in
the next ROUTE, `eject_stage[0]` in the ROUTE after that, `eject_stage[1]`
in the third and `eject_stage[2]` in the fourth, gated there by
deliver-p, and reaches B at the LOADA after that fourth ROUTE. Only
ROUTE moves the stages, so the LOADBs, STOREs, RUG cycles and other
instructions between two ROUTEs leave the count alone. The software
issues one LOADA and one ROUTE per llsr, so the bit reaches B at the
LOADA of the fifth llsr after the one whose ROUTE it left in; this
document calls that **five llsrs later**. The count is of llsrs as
issued, not of `cycle` values: the 1991 send's phase 4 repeats cycle
48, and the llsr after its last is the next petit cycle's cycle 63, so
a bit that leaves the heart at cycle 47 of a 32-bit send reaches B at
the llsr of cycle 63 (`router-uc.lisp`, phases 1 to 4).

**A latch deliver presents the old deliver-p.** A ROUTE with snarf 7
loads `eject_stage[2]` with `deliver_p` as the view holds it, the value
that the same ROUTE's latch deliver replaces at commit (section 6.10).
The next LOADA therefore loads into each processor a row's cell address
names that row's old deliver-p bit, ORed over the rows naming it; the
bit `eject_stage[1]` held is dropped; and from the next ROUTE the last
stage carries data again, gated by the new deliver-p. The presentation
lasts until the next ROUTE, which reloads the stage. "Old" needs no copy
and no flag: it is the two-phase rule of the step (`design-array.md`
§6.1), under which a ROUTE reads the state before it and commits its
writes after.

**Worked example: the 1991 send's receive.** Write b_c for the bit that
leaves the heart in the ROUTE of the llsr of cycle c, combined where
rows fold (section 6.11); D′ for the deliver-p the previous petit cycle
left; and D for the one the latch deliver of cycle 44 loads, which the
latch deliver of cycle 46 loads again, since the checks of the cycles
between pass every bit and nothing writes `fwd_msgp` there
(`router-uc.lisp`, the llsr macro's check table). The ROUTE of cycle 43
matches, and data bit 0 leaves the heart in it (sections 6.8, 6.11):

| llsr | snarf of its ROUTE | after the ROUTE: `output`, `eject_stage[0]`, `eject_stage[1]`, `eject_stage[2]` | the next llsr's LOADA loads |
|---:|---|---|---|
| 44 | latch deliver | b43, b42, b41, D′ | D′, which llsr 45 discards |
| 45 | none | b44, b43, b42, b41 AND D | b41 AND D, which llsr 46 discards |
| 46 | latch deliver | b45, b44, b43, D | D, which llsr 47 takes as message-present |
| 47 | none | b46, b45, b44, b43 AND D | b43 AND D, data bit 0, which llsr 48 stores |

The llsrs of cycles 43 to 48 follow one another in the stream, so the
cycle numbers here count llsrs too. The send receives its
message-present bit and then its data on the llsrs the 1991 microcode
receives them on (`router-uc.lisp`, the llsr macro and phases 3 and 4;
research survey §48, finding 4; §49).

**Worked example: SPRINT's send.** Count llsrs t from the one whose
ROUTE brings the first index bit, the bit after the cube address, out of
the heart. Before the index bits reach the ejector, SPRINT's send writes
register 28 from a slice that sets every combining row's deliver-p, so
that, as its comment says, the address bits pass (`sprint-router.lisp`,
phase 3); it receives index bit i at the LOADA of llsr i + 5. With b ≥ 5
index bits it matches at t = b and latches deliver at t = b + 4 and
b + 5. The two presentations, at the LOADAs of t = b + 5 and b + 6, take
the places of the bits that left the heart at t = b and b + 1, which are
the two zero bits SPRINT puts between the index bits and the data
whenever there are index bits (`sprint-router.lisp`: the message set-up
copies two zeros into the send buffer, and the buffer-length set-up
counts two dummy cycles, when there are index bits). The first shows
the slice's deliver-p, which llsr b + 5 discards; the second shows the
deliver-p the first latch loaded, which llsr b + 6 takes as
message-present. Data bit 0 leaves the heart at t = b + 2, enters
`eject_stage[2]` in the ROUTE of b + 6, gated by the latched deliver-p,
and reaches B at t = b + 7. With 1 to 4 index
bits the match and the latch delivers keep the same distances from the
bits. With none, the send matches at t = 0 and latches deliver at t = 1
and 3, so its presentations replace address bits, and data bit 0 reaches
B at t = 5 with no zero bits before it (research survey §49).

**Evidence** (research survey §§48, 49). Five facts carry the stages:

- *The delay is five llsrs.* The 1991 send receives data bit 0, which
  leaves the heart at cycle 43, at the LOADA of cycle 48, and
  message-present at that of cycle 47 (`router-uc.lisp`). SPRINT's three
  phase-3 schedules, for no index bits, 1 to 4 and 5 or more, receive
  every index and data bit five llsrs after it leaves the heart, and
  their comment gives five as the cycles a bit takes through the match
  boxes and combiners (`sprint-router.lisp`, phase 3).
  TMC's ejector tester writes heart-out and deliver-p with a RUG write
  and issues four ROUTEs before its LOADA with BSEL: the one that ends
  its write of the combiner's input, and three more that its comment
  says the ejector needs (`ejector-tester.lisp`;
  `function-box-tester.lisp`, SEND-SLICE-TO-COMBINER).
- *The stages follow the combiner.* TMC's function-box tester expects
  the combined value in the buffer word of the ROUTE right after its
  heart-out write, and its note that the combined data needs three
  nanocycles to settle says the microcode a route instruction runs
  covers them (`function-box-tester.lisp`).
- *Only ROUTE moves them.* The 1991 send's llsrs of cycles 63 and 0
  receive the bits that left the heart five llsrs before them, though
  RUG reads and writes and LLS instructions, which issue LOADB, LOADA
  and STORE but no ROUTE, run between and around them; and its receive
  keeps the same delay across the call from its phase 3 to its phase 4
  (`router-uc.lisp`, phase 1 and the phase entries). The ejector
  tester's "dead cycles" are ROUTEs; the instructions its
  gate-level-simulator branch adds between them stand, by its comment,
  for nano-instructions the hardware runs within each route
  instruction, so they tell nothing about the clocking
  (`ejector-tester.lisp`).
- *No other path passes through them.* The message-parity tester
  checks heart-out bit by bit and pumps the parity into the checker in
  the ROUTE after its last check (`msg-parity-tester.lisp`), the
  function-box tester's buffer word comes from the ROUTE after the
  write, and the backward router tester allows one ROUTE between the
  backward heart-out and the router output
  (`backward-router-tester.lisp`), which section 6.9's exit reproduces.
- *The llsr after a latch deliver carries the old deliver-p.* TMC's
  comment on latch deliver in SPRINT's llsr macro says a latch deliver
  presents "the old deliver-p", not the one it latches, and a note by
  another hand beside it says the same and that the register's contents
  reach the processors one llsr after the latch (`sprint-router.lisp`,
  the llsr macro). Both sends take message-present in the llsr after
  their second latch deliver, and SPRINT's zero bits sit exactly on the
  llsrs whose bits a presentation replaces.

**What no source settles** (inference `router-eject`; section 16.3,
question 1):

- *Where deliver-p and the cell addresses act on the stages.* In
  SPRINT's schedule with b ≥ 5, data bit 0 enters `eject_stage[0]` in
  the ROUTE of the first latch deliver, which still sees the slice's
  deliver-p, so a gate must act no earlier than the ROUTE that loads
  `eject_stage[1]`. A gate at the input of `eject_stage[1]`, at that of
  `eject_stage[2]` or at the bus fits every TMC sequence. The model
  gates the input of `eject_stage[2]` and lets a latch deliver put
  deliver-p itself through that gate, for simplicity: one mechanism
  gives the gating and the presentation, the old value follows from the
  two-phase rule, and the bus is a function of the last stage and the
  cell addresses, with no saved deliver-p, no flag and no relation
  between fields to keep. The note's "emerges from the combiner" names
  no stage, and a deliver-p that entered ahead of the three stages
  would reach the processors four llsrs after the latch, which neither
  send's schedule fits.
- *How long a presentation lasts.* The model holds it until the next
  ROUTE; the hardware might show it to one LOADA only.
- *Whether a backward ROUTE moves the stages.* The model says it does.
- *Whether the presented value is the old deliver-p or the latched
  one.* This rests on TMC's comment and on both schedules discarding
  the first presentation; a schedule that latched deliver once would
  test it.
- *Whether every chip kind has three stages.* The ejector tester's
  comment that the ejector "now" needs three dead cycles suggests that
  an earlier chip needed fewer. The model gives every kind three
  stages, since both sends run one receive schedule on every kind and
  choose only their masks by kind (`router-uc.lisp`,
  `sprint-router.lisp`).
- *Timing below the llsr.* SPRINT's phase 4 carries a comment that its
  first llsr seems to deliver only zeros unless the microcode first
  allocates and uses a register, which adds sequencer microinstructions
  and no ROUTE, and that its author did not know why
  (`sprint-router.lisp`, phase 4; research survey §49). If the route
  bus needs time after a ROUTE before a LOADA can read it, the model,
  which counts ROUTEs and gives the router no modeled time, cannot
  express it. SPRINT as shipped computes the register, so the model
  meets the comment's case only in software that leaves it out (section
  16.1).

The TMC routines read do not tell these readings apart. Among the
sequences that would are software that changes deliver-p or a cell
address, by a latch cell address, a RUG write of register 15, 16 or 28
or a latch deliver, while a bit it keeps is between `eject_stage[1]`
and the bus; software that latches deliver once, or twice with
different values, and keeps what the llsr after it reads, which tells
the old deliver-p from the new even with empty stages; software that
reads the bus twice between two ROUTEs; software that keeps what it
reads in the three llsrs after the router turns forward; and software
that reads the bus too soon after a ROUTE for the timing below the
llsr. The list names the cases this document knows of; it is not a
classification of every guest sequence. TMC's routines latch deliver
twice with one value and discard what the llsr after the first reads,
latch cell addresses and write registers 15, 16 and 28 only while no
bit they keep is in the stages (SPRINT writes its cell addresses once,
at its set-up), issue one LOADA per llsr, keep nothing they read before
their first message-present bit, and, in SPRINT as shipped, compute the
register its phase-4 comment names (research survey §48, finding 1;
§49).

**No read stops.** A forward read of the route bus has a defined value
in every state, so the value hook raises nothing. Every forward read
records `router-eject`: whatever the state, the bus's value rests on the
stage count and on where deliver-p acts, so no forward read is
independent of the inference (decision D7). A narrower stop, guarding
only the reads the readings above disagree on, would need for each
stage the deliver-p and cell addresses it passed, a list of the fields
whose change matters that each further reading would lengthen (section
15).

**One definition.** The stages are router state, declared in the
router's schema and written only by the router's receive, which both
array engines and every shard reach through the same part hooks
(section 7.1; `design-array.md` §7.2); a fused run holds no router use,
so fusion never reaches them. The receive computes the next stages from
the view and writes them into the next state, and commit makes them
current, so the order in which chips,
sections and shards run cannot change them (invariants R2, R9). The
array reads the bus only through `value(ROUTE_BUS)`, so the reference
and packed engines load the same bits by construction, and the engine
pairs, the sharded suite and the snapshot round trip compare the stages
through the schema's generated functions with every other field. No
fast path computes them.

### 6.13 Message parity

Each router has two parity units: the **input-end unit**, at the heart's
column-0 side, and the **output-end unit**, at its column-11 side.
Forward, the input-end unit generates parity over the bits entering the
heart and the output-end unit checks the bits leaving it; backward, the
roles swap [BETA p. 21]. Each unit has two latches per row: the first
(`parity_in`, `parity_out`), which register 25 shows and a RUG write
loads, and the second, which a LOADA loads from the first (section 6.5).
The STORE codes act in ROUTE while they are the parity command, which is
the CUBE field of the last STORE and holds until the next STORE replaces
it. Its low three bits select the code, and its fourth does nothing to
the router (*CUBE<3>*, below):

| Code | TMC's name | In a ROUTE |
|---|---|---|
| 0 | nop | each unit's first latch ← its second XOR the unit's bits |
| 1 | clear-parity-fwd | as 0, but the input-end unit's first latch ← 0 |
| 2 | clear-parity-bwd | as 0, but the output-end unit's first latch ← 0 |
| 3 | select-parity-fwd | as 0; forward, every row's input is the input-end unit's second latch |
| 4 | select-parity-bwd | as 0; backward, every row's entry is the output-end unit's second latch |
| 5 | enable-parity-error-fwd | as 0; and the output-end unit checks |
| 6 | enable-parity-error-bwd | as 0; and the input-end unit checks |
| 7 | clear-parity-fwd-and-latch-message-p-bwd | as 1; and `bwd_msgp` ← the input-end unit's bits |

Every code acts in both directions as the table gives it, whatever its
name says: a forward ROUTE under code 6 checks the input-end unit, and
a backward one under code 5 the output-end unit (inference
`router-parity`). Only the selects are tied to a direction. The 1991
forward schedule, which the evidence below lists, never issues 6.

A unit's bits in a ROUTE: forward, the input-end unit takes each row's
input before a select replaces it, and the output-end unit takes the
view's heart-out; backward, the output-end unit takes the entry before
a select replaces it, and the input-end unit takes the bits leaving
column 0 in the ROUTE (section 6.9). A unit that checks raises error code
0, router message parity, on its chip when its second latch is 1 in some
row whose message-present bit is set, `fwd_msgp` forward and `bwd_msgp`
backward, both as the view holds them. The unit's bits of the checking
ROUTE enter only its first latch, as in every ROUTE, and reach the check
after the next LOADA copies the first latch into the second:

```text
parity_fails(second, present):              a checking unit in a ROUTE
    return (second AND present) is not 0
```

The 1991 backward pass replays register 20, which holds both
message-present fields (`backward.lisp`), but in a 1991 get every
replayed `bwd_msgp` bit is 0 (research survey §40.1, finding 15).

**Which latch the check reads** (inference `router-parity`; research
survey §§48, 49). No source states what the check compares. Four facts
favour the second latch alone:

- *The 1991 check sits where the second latch first holds the whole
  sum.* The parity bit enters the heart in the ROUTE of the llsr whose
  STORE selects it, as TMC's message-parity tester has it: its select
  STORE is followed by the ROUTE that, its comment says, sends the
  parity, after which the parity sits in the heart's first column with
  the data (`msg-parity-tester.lisp`, the forward-parity test). The
  1991 send selects in the last llsr of its phase 4, the one before
  cycle 63, so with the heart's latency of 24 llsrs (section 6.8) the
  parity leaves the heart at cycle 22, as research survey §48, finding
  6, measured on a recorded run. The LOADA of cycle 23 latches it into
  heart-out, the ROUTE of 23 adds it into the output-end unit's first
  latch, and the LOADA of 24 copies the sum into the second; the ROUTE
  of cycle 24 checks (`router-uc.lisp`, the checking llsr and phase 4).
  Under a check of the second latch XOR the ROUTE's bits the whole sum
  is there one ROUTE earlier, at cycle 23, and the check of cycle 24
  adds the bit that follows the parity. Five llsrs after it leaves, at
  cycle 27, the parity is in B, which that llsr's STORE discards; an
  inline comment in both sends puts it at cycle 28 instead, on an llsr
  that also throws B away, and the select timing outweighs the comment
  (research survey §49, finding 9).
- *The 1991 microcode's Boxer note needs it.* The note says that on a
  Boxer the error arises on instructions other than ROUTE while the
  enable is in force, that the checking ROUTE pushes message-present
  through the checker, and that a load before the cancelling STORE then
  gives a false error (`router-uc.lisp`, the parity-error llsr of
  delivery; `sprint-router.lisp` repeats it). Under the second-latch
  reading the ROUTE of cycle 24 adds the bit in heart-out, the send flag
  the next messages entered with at cycle 63, into the first latch and
  latches message-present from the same bit (section 6.10); a LOADA
  copies the first latch into the second, which is then 1 exactly where
  the mask is, and a chip that checks outside ROUTE raises the error.
  The account needs a 1 in heart-out at cycle 24 and a check that reads
  the second latch without the bits of the instruction.
- *TMC's message-parity tester pumps the parity into the second latch
  before it checks.* After the last data bit it issues one more ROUTE
  and a LOADA, its comment saying they pump the parity bit through the
  checker, and only then enables the check; to induce an error it writes
  the first latch and issues a LOADA so that, its comment says, both
  latches hold the bad parity (`msg-parity-tester.lisp`).
- *The other reading fails every 1991 send.* With the bits of the
  checking ROUTE XORed in, the check of cycle 24 raises the error on
  every chip that delivered, from the send's second petit cycle on,
  since heart-out then holds the send flag the next messages entered
  with (research survey §48, finding 6).

The testers alone cannot separate the readings: at each of their
checking ROUTEs heart-out holds 0. The second-latch reading is not
proven. It could be wrong if the router entered no message bit at
cycle 63, so that heart-out held 0 at cycle 24, by injecting one ROUTE
later than the grant of section 6.6 or only from cycle 0; both would
leave the Boxer note's false error without a cause. Injection only after
a latch empty-p is ruled out: TMC's injector tester sets empty-p by a
register write and injects without one (`injector-tester.lisp`). TMC's
schedule labels cycle 63 as sending the send flag, with the remark that
the router sends parity, and cycle 0 as sending it again
(`router-uc.lisp`, phase 1); no source explains the remark (section
16.3, question 9).

**Evidence** (inference `router-parity`; research survey §40, findings 7
to 9). The message-parity tester expects code 1 to clear the field TMC
calls Backward-Parity, a select to leave the generated parity there and
send it, code 2 to clear Forward-Parity, a checker fed a message and its
parity to end at 0 without an error, a Forward-Parity bit written and
copied by a LOADA to raise the message-parity error under code 5, and
code 7 to latch the bits entering column 0 into backward message-present
[ARC61 tape 2, `diagnostics/router/component/f6101/msg-parity-tester.lisp`].
The backward router tester clears backward generation with code 2,
selects with code 4, clears the backward checker with code 1 and checks
with code 6 [same directory, `backward-router-tester.lisp`]. The 1991
forward schedule fits: code 1 at cycles 1 to 12 starts generation after
the cube address, which crossing wires changes; code 2 at cycle 37 starts
checking at the bank bits; code 3 appends the parity after the data; code
5 at cycle 24 checks the previous message once its parity bit has passed
through both of the checker's latches (`router-uc.lisp`). That a command
persists until the next
STORE follows the 1991 microcode's note that a STORE cancels the check
(`router-uc.lisp`, the parity-error llsr of delivery); every llsr issues
its own STORE, so the software never relies on more.

**Decision: backward, the codes act as TMC's testers use them.** The
1991 backward code uses codes differently: code 1 both to clear backward
generation and to clear the checker, and code 2 to select
(`backward.lisp`, BWD-LLSR). One of the two readings is wrong for the
chips the other ran on (research survey §40, finding 8), and the model
follows the testers. *Rationale:* TMC ran the testers as diagnostics
against chips, and the two testers agree with each other: the backward
router tester uses the codes as the message-parity tester's cases
predict (research survey §40, findings 7 and 8). *What a paper trace of
the 1991 get shows* (research survey §40.1, finding 15): under the
testers' reading, the 1991 code's code 2 clears the backward generator
and nothing then selects it, so no parity bit is appended; under the
1991 reading the generator is cleared twice and the appended bit covers
part of the reply. Neither reading leaves the backward check 0 in
general, but no 1991 get can raise the error, since every replayed
`bwd_msgp` bit is 0. *What would settle it:* no test within the model.
No 1991 routine runs a backward check with a message-present bit set,
and TMC's testers, run against the model, agree with it by
construction. A record of the chips' behavior, or a source naming the
codes' backward use, would; if one favours the 1991 reading, this
section takes it and nothing outside section 6.13 changes.

**Decision: the Boxer erratum is not reproduced.** The 1991 microcode
records that a Boxer raises the parity error not in ROUTE but on the
instructions after the enabling STORE, from that STORE until the next
STORE, and that the software inserts a STORE right after the checking
ROUTE to cancel the enable (`router-uc.lisp`, the parity-error llsr of
delivery). The model checks in ROUTE for every kind and records
inference `router-parity-boxer` in every Boxer ROUTE that checks, so a
run that could depend on the difference names it. The note's account of
the false error is evidence for the second-latch check above, which the
model applies to every kind. *Rationale:* for software that cancels the
enable as the 1991 software does, the two raise the same error from the
same second latch and mask, a bundle apart, and
reproducing the erratum would make every LOADA, LOADB and STORE on a
Boxer machine a router reader, which stops fusion there (section 15).
*What would settle it:* no test within the model, which does not
implement the erratum. The 1991 software guards against it twice: a
STORE follows each checking llsr, and BWD-CLEANUP clears the
message-present register after every get, its comment saying that this
avoids false parity errors on Boxers in NEWS (`backward.lisp`). No 1991
routine therefore shows the difference; software that enabled the check
without those guards would.

**CUBE<3>** (inference `router-parity-cube3`; research survey §51).
The parity command is CUBE<2:0> of the STORE's CUBE field, and CUBE<3>
does nothing to the router, so codes 8 to 15 act as 0 to 7. The CUBE
field has four bits (`src/array/instr_fields.c`), and `parity_cmd` keeps
all four as the STORE loaded them. No source describes the router's
decode of the field. Four pieces of evidence support the reading, the
last itself an inference:

- *TMC's table has eight commands.* The 1991 definitions give exactly
  eight parity encodings, 0 to 7 (`defs/beta/f6101/router-utils.sbin4`),
  and the message-parity tester takes every code it issues from that
  table (`msg-parity-tester.lisp`).
- *SPRINT's overwrite send routes under 8 and 9.* From VP ratio 4 up,
  the run-time library's overwrite send is SPRINT's send without
  combining (`router-fe.lisp`; `sprint-router.lisp`). Its routines
  `SPRINT-DELIVERY-PHASE-1-PHASE-2-NO-COMBINING` and
  `SPRINT-DELIVERY-PHASE-4-OVERWRITE` issue 30 of the 6.1.04 image's
  ROUTEs after a STORE whose CUBE field is 8 or 9. A scan of the image
  that looked up to six words back within each routine found no other
  ROUTE after a STORE with CUBE 8 or above, and in one cmverify run a
  trace logged exactly those 30. The scan resolved every ROUTE but
  three: a host-issued `EXECUTE-ROUTE`, which can follow any STORE,
  NEWS and cube-swap STOREs with CUBE 10 to 15 among them, and the
  timeout ROUTEs of two third phases, one of which may run under the
  last STORE of SPRINT's phase 1/2 (research survey §51, findings 1 to
  3).
- *There CUBE<3> belongs to SPRINT.* The send's `store-to-TA` builds one
  word that is both the chips' STORE and a SPRINT operation, a write
  into transposer A with post-add. It ORs the llsr's parity code into
  CUBE<1:0> only and refuses a code with bit 2 set, which would collide
  with SPRINT's read/write bit; INSTR<11>, CUBE<3> to the chips, is
  SPRINT's post-add bit (`sprint-router.lisp`;
  `paris/hardware/sprint/f6100/instr-bits.lisp`). The parity command
  the routine means is CUBE<2:0>.
- *The send needs it* (an inference). Under the table above, if 9 did
  not clear the input-end unit as 1 does, nothing in the send would
  clear it and its cycle-24 check would fail; if 8 selected or checked,
  delivery would break. TMC shipped the send as the default overwrite
  send from VP ratio 4 up with that check enabled
  (`sprint-router.lisp`). In one run under this reading, cmverify's
  basic routing ran without error at VP ratios 1 to 64 on the full
  system (research survey §51, finding 6), which fits the reading but
  does not prove it.

So the 1991 software does not always issue a code below 8 before its
ROUTE: `router-uc.lisp`'s `llsr` and `backward.lisp`'s `bwd-llsr` do,
but `sprint-llsr` with `store-to-transposer-a` does not. A chip records
`router-parity-cube3` in each ROUTE in which its view's command is 8 or
above, and in each read of its backward wire outputs under such a
command, since a select enters wire 11 (section 6.9). The reading could
be wrong in three ways that no routine the scan resolved can observe:
codes 12 to 15 could differ from 4 to 7, since `store-to-TA` makes only
8 to 11 and the scanned ROUTEs follow only 8 and 9; CUBE<3> could have a
further router
effect, such as a test mode; or the command could come from the
Cube-Sel latch, CUBE XOR Cube-Sel-Xor [BETA p. 8], rather than from the
CUBE field, which differ only while Cube-Sel-Xor is nonzero during
routing, and TMC's router testers clear it first. *What would settle
it:* a schematic of the router's parity decode, or a record of the
chips routing under CUBE 8 to 15.

### 6.14 Buffers, memory halves and the memory check

ROUTE runs in parity mode. With `odd` (INSTR bit 15) 1, RBP loads from
data pins 8-15 and the chips drive pins 0-7 with the router output; with
`odd` 0 the halves swap [BETA pp. 9, 21; manual §4.3; the testers'
comments read `odd` 0 as reading the bottom half and writing the top].
Bit r of each half is row r; bit 7 of the router output is the XOR of
bits 0-6, which makes the half even (manual §7.2, an inference there).
The chips drive their check lanes with P of the resolved lanes
(`route-check-lanes`, `design-array.md` §6.6); the write enables decide
which half memory writes, and the lane rules stop a written half that no
one drives (`floating-write`).

**The router output** is written directly in ROUTE (inference
`router-buffer-write`). BETA's STORE loads an RBO latch and a one-bit
EMPTYP latch from the router output, and ROUTE drives the written half
from RBO [BETA pp. 8-9]; the model has neither latch. Nothing observed
separates the two. In every 1991 llsr the STORE follows the LOADA that
latches heart-out, so RBO holds the output the ROUTE's own state gives,
which is what the direct write writes. They differ only where no STORE
comes between one ROUTE and the next, as in the heart tester's flush and
hold-merge test, and none of TMC's lists records the words those ROUTEs
write (research survey §40.1, finding 13). The model takes the direct
write for simplicity alone: RBO as BETA draws it is a latch that every
STORE loads from the whole router's output, which would make every
STORE a router reader, or would need the pending field to record where
each LOADA fell relative to the STORE (section 15). EMPTYP has no reader
in BETA or the 1991 software. The chips drive the written half with
`value(ROUTER_OUTPUT)`, computed from the chip's view before the step;
the receive computes the same bits from the same view into `output`
(section 6.4, step 5).

**The memory check** (inference `route-memory-check`). The chip compares
the stored check bit 0 of the word with the even parity of the resolved
data lanes, and a mismatch raises MEMORY-PARITY-ERROR, code 2, as a
parity-mode read does (`design-array.md` §6.6); the syndrome is the
stored check bits XOR P of the resolved data lanes. The written half is
even by construction, so the parity is the read half's. BETA keeps each
half even so that the parity bit is always 0, and requires the buffers to
be zeroed in parity mode before routing [BETA p. 21]; zeroing in ECC mode
leaves check bit 0 at 1 in every zero word, since the ECC code inverts
its low check bits (bits 0 to 3 in the model, after BETA's table and the
1991 generator; bits 0 to 2 by BETA's note; `design-array.md` §5.5), so
the requirement means the check reads the stored bit. The chips'
receive takes the stored check bits from memory as it stood before the
step, since the resolved check lanes carry the chip's own drive.

### 6.15 The global pin and the lights in ROUTE

In ROUTE a chip drives its I/O and LED-CS pins from the OR of its MSG-P
latches [BETA p. 9]. The model takes those latches to be `fwd_msgp`,
gated by Global-Enable on the global pin as in STORE (`design-array.md`
§6.10; inference `router-message-present`, which a chip records where it
drives its pin), and gives the lights the ungated term (`design-panel.md`
§6.1), an observation that records nothing. The 1991 microcode tests that every
buffer is empty through the global result (manual §7.2). A backward
ROUTE drives the pins the same way, from `fwd_msgp`, which the 1991
backward pass replays with register 20 (section 6.13). BETA names no
direction, and no source says whether a backward ROUTE drives them from
`bwd_msgp` instead; the choice is part of the inference.

### 6.16 Register reads and writes

A RUG write of a router register sets the register's fields in the next
state from the A or C latches of the chip's processors (bit i from
processor i), and takes every other field from the chip's view
(invariant R7). A RUG read loads A or C with the register's value in the
view.

**Power-up.** Every router field is 0 at power-up (`power-up-zero`,
`design-array.md` §6.4). The router records it, naming
`CM2_ARRAY_NO_CHIP`, in every ROUTE and in every read of a router value:
a register read and every getter's value in a bundle. A hidden latch can
keep its power-up value for as long as the guest's cycle fields leave it
alone (a column held in every ROUTE, a box never compared), and following
each latch is not worth its cost: every ROUTE also rests on the heart's
inferences, so strict mode stops at the first ROUTE in any case. The
record therefore names the inference in some cases where no result needed
it, such as a read of a register the guest wrote; it never misses one
(decision D7).

### 6.17 Quiet ROUTEs

Cold boot issues one ROUTE before any message exists (section 6.19), and
its result follows from a property of the full model rather than from a
model of its own. A forward ROUTE is **quiet** when its `cycle` is no
decision cycle; its `check` is either; its `snarf` is 0 or 5; the
parity command is 0; every cell, exit bit, `output` bit, ejector stage,
parity latch, `checking` bit and combiner latch but `matched` is 0, and
so are the
view's RBI and heart-out and `fwd_msgp`; the chip's Cube-In[d] is 0 for
every column d whose bottom row merges; and no injector row is granted.
Rows may valve and merge as the dimension registers say. A quiet ROUTE
changes only RBP, `last_cycle` and, under snarf 5, `matched`.

*Why.* With every cell 0, every row output out(d, r) is 0 in every mode,
so a valved row withholds a 0 from its row and a merging row above the
bottom takes gated(d, r + 1), also 0 (section 6.8). The one bit that
reaches a column from outside the cells is the Cube-In[d] a merging
bottom row takes, which the condition makes 0. With every row input 0
as well (RBI 0, no grant), every pass(d, r) is 0: the cells stay 0 and
the exit bits are 0, as `exit` already holds. Without a decision cycle
the dimension registers keep their values. `either` leaves `checking`;
match with no message present folds nothing and resets a combiner that
holds 0; under command 0 each parity unit XORs zeros into zeros; and
with snarf 7 excluded the ejector shifts zeros into zeros. The router
output is 0 with filler 0. What a valved row would put on its
wire is not part of the ROUTE's result: the wire output is a value of
the state (section 6.8; `value(WIRE_OUT)`, section 7.1), read whenever
a chip drives it, so the rule leaves it to the state the ROUTE leaves. A
property test checks the statement on random quiet states, with random
dimension registers and cube-in (section 11.4).

**Warm boot.** A warm boot resets only the sequencer and leaves CM
memory intact (manual §16.4); which macroinstructions it issues is
unknown (manual §22, question 26). Only power-up resets the router, so
the router enters a warm boot with the state the last run left, and a
ROUTE the warm boot issues need not be quiet; the model runs it as any
other.

### 6.18 Cost and termination

Every algorithm is a bounded loop over chips, rows, columns and dimensions,
bounded by the machine's sizes; nothing recurses or iterates on data. Per
chip and ROUTE the router does about 12 columns × 7 rows of bit operations
for the heart and constant work per row for the other stages, about 300
operations (estimated), of which the ejector's shift is about ten;
the stand-in of host measurements §8 does the heart's share in 32.7 to
33.6 µs of CPU at 4,096 chips. Memory: two router
states of about 400 KiB each, the cube pins' 32 KiB and the far-chip
table's 192 KiB at 4,096 chips, all allocated with the machine.

### 6.19 Worked example: cold boot's ROUTE

Step 4's RUG set-up writes, among the chips' registers, EMPTY-P 0x1FF;
REQUEST, MATCH-BOX, CELL-ADDRESS, MESSAGE-P, PARITY-ERRORS and HEART 0;
the twelve dimension registers 0x3FF; ROUTER-MODE 0x878; BAD-WIRE-BITS
0xF00; and the chips' ERROR register 6. Each set-up ends with an
EXECUTE-RUG of instruction 0x1F5, a RUG-NEWS (INSTR<2:0> 5
[BETA pp. 7, 9-10]), which loads R and Cube-In from the word the zero
slice just before it wrote. After the memory clear and the second
set-up, the step writes twelve slices of ones; issues RESET-HEART; writes
twelve zero slices and a zero slice at the router buffer, in ECC mode;
and then issues EXECUTE-ROUTE 0xDFFE, a second zero slice at the buffer
and EXECUTE-LOADA (0, 0) (manual §16.4; the cold-boot table,
`historical/fixtures/coldboot-macros-6104.txt`, entries 16 to 64).

**Arguments in step 4.** The host names addresses 0 to 11 for the
slices and 512 for the buffer, but every first argument of steps 3 and 4
reaches the microcode as 0: the dispatch cycle passes it through the
argument mask, sequencer register 40, which RESET-2901-REGISTERS clears
in step 3 and only the restart that ends step 4 sets again (manual
§16.4, "Arguments in steps 3 and 4"; companion §4.4;
`test_reset_2901_clears_argument_mask` in `tests/test_seq_recovered.c`).
So every slice, the buffer's among them, lands at address 0, and the
ROUTE reads its buffer word there. RESET-HEART steps its own addresses,
0 to 11, from its argument (ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-news-router.lisp`, RESET-HEART): it
loads dimension register 3 with the ones at address 0 and registers 4 to
14 with the zeros the memory clear left at addresses 1 to 11. Every row
of columns 1 to 11 then valves and merges; column 0 neither valves nor
merges. No later router operation of cold boot rewrites registers 4 to
14: step 7's ROUTER-INIT-CODE writes CUBE-CONTROL, ROUTER-MODE,
MESSAGE-P, EMPTY-P, PARITY-ERRORS and HEART only (ARC61 tape 2,
cm-optional `paris/hardware/router/f6102/router-uc.lisp`,
GENERATE-ROUTER-INIT-CODE).

**Before the ROUTE.** The flag test of entry 57 issues four LOADA, LOADB
and STORE triples whose STORE words hold only the flag number, so their
CUBE field is 0 (the cold-boot table, entry 57). RESET-HEART writes
router registers, so it is a router action, and its view applies the
pending field: RBI takes RBP, 0; heart-out the exit bits, 0; the parity
units' second latches their first, 0, which the PARITY-ERRORS write
left; and the parity command the last STORE's CUBE field, 0. The slice
writes between RESET-HEART and the ROUTE issue no LOADA or STORE and
move no cube-in, so the ROUTE's view is the stored state and every
chip's Cube-In is the 0 the second set-up's RUG-NEWS loaded.

**The ROUTE.** The chips drive pins 0-7 (`odd` 1) with
`value(ROUTER_OUTPUT)`, 0; the router loads RBP from pins 8-15 of the
buffer word, 0. That word's check bit 0 is 1, written in ECC mode, and
the parity of the resolved lanes is 0, so every chip raises code 2.
ERROR 6 sets Error-Enable and Global-Enable, so the code is recorded and
the error pins assert; cold boot masks the sequencer's error reports from
step 2 until the restart after step 7's error set-up, and step 7 writes
0xE to the chips' error register before that restart, which replaces the
code and the syndrome with 0 (manual §16.4, the restart table and step 7;
`design-array.md` §6.7; the error register's fields, `src/array/rug.c`).
The router records `power-up-zero` and `route-memory-check`. The ROUTE is
quiet (section 6.17): `cycle` 62 is no decision cycle, `check` is
either, `snarf` is match, the parity command is 0, every hidden latch
holds its power-up 0, the set-up has cleared heart-out and
message-present, REQUEST is 0, and the merging bottom rows of columns 1
to 11 take Cube-In 1 to 11, all 0. The valving and merging rows move
only zeros, so only RBP, `last_cycle`, which takes 62, and `matched`,
which takes 1, change. The ROUTE's microword has no CUBE-CNTL field, so
no chip drives or latches a cube wire in it (ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/execute-nano-instr.lisp`, EXECUTE-ROUTE).

**After it.** The LOADA sets the section's pending field. The next
router action, the first write of a router register in step 7's
ROUTER-INIT-CODE, builds its view from it: RBP, 0, into RBI; the exit
bits, 0, into heart-out; the parity units' first latches, 0, into their
second; and the last STORE's CUBE field as the parity command. Of what
the ROUTE changed, `last_cycle` and `matched` are read only by a later
ROUTE and, through the column modes, by the wire output, and cold boot
issues no other ROUTE (the cold-boot table, entries 65 to 302). The
wire output stays 0 on every wire despite the valving rows: their cells
are 0, and with last cycle 62 no column holds or releases (section 6.8),
so no complement applies. A send's decision cycles rewrite the
dimension registers (section 6.7).

## 7. Interfaces

### 7.1 The array's part interface

`cm2_array_part_ops_t` (`src/array/part.h`, `design-array.md` §7.2) has
these hooks beside the decode, drive, receive, commit, discard and idle
hooks every part has; a part supplies only those its role needs:

```c
	/*
	 * Resolve the cube pins of every chip from the chips' drive slot,
	 * once per latching bundle, after every drive and before any
	 * receive. Reads only the slot, the bundle's clocked mask and groups
	 * and the machine's sizes; writes one entry per chip of out.
	 */
	void	(*resolve)(const void *self, const array_step_t *step,
		    const array_part_drive_t *chips, array_cube_pins_t *out);

	/*
	 * A value the chips read from the part, for chip: a function of the
	 * part's state before the step, its section's pending field, its
	 * section's decoded cycle and the chip's state before the step; the
	 * router builds the chip's view from the first two, and the I/O
	 * system reads its slot of the cycle. Node-local; reached only
	 * through array_step_part_value().
	 */
	uint16_t (*value)(const void *self, const array_step_t *step,
		    array_part_value_t what, uint32_t chip, uint32_t arg);

	/*
	 * Between bundles, for a part whose representation can lag its
	 * canonical state: settle it to every section's count of clocked
	 * bundles. Called only by array_part_settled(); NULL here.
	 */
	void	(*settle)(void *self, const uint64_t *clocks);

	/* A part whose state a schema declares: its generated functions. */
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
```

The last two serve the snapshot's array root (`design-snapshot.md`
§5.4). The router's representation is its canonical state after every
commit, so it has no settle hook, and its restore hook ignores the
counts of clocked bundles; `design-array.md` §7.8 gives the funnel,
`array_part_settled()`, through which every reader of a part's state
between bundles reaches it.

```c
typedef enum array_part_value {
	ARRAY_VALUE_FLAG6,		/* flag 6 as LOADA and LOADB read it */
	ARRAY_VALUE_ROUTE_BUS,		/* B under BSEL where WDS is 19 */
	ARRAY_VALUE_RUG,		/* router register arg, as read */
	ARRAY_VALUE_WIRE_OUT,		/* pins 11:0 under WDS 19 */
	ARRAY_VALUE_ROUTER_OUTPUT,	/* bits 7:0, the half ROUTE writes */
	ARRAY_VALUE_MESSAGE_PRESENT,	/* bit 0, the term in ROUTE */
	ARRAY_VALUE_IO_LINE,		/* the I/O system's line for the chip */
	ARRAY_VALUE_COUNT
} array_part_value_t;
```

The array adds four functions:

```c
/*
 * The chips' one way to read a part's value: calls the part's value
 * hook for chip, a chip of the caller's range, through action, the
 * chips' action the value is read under. With the part unmodeled it
 * raises part-unmodeled on the chip through action and returns 0; with
 * the part absent it returns 0. Fails the array when action does not
 * declare the part in its value_parts. While the hook runs, the part
 * reaches what action's node locality allows.
 */
uint16_t	array_step_part_value(array_step_t *step,
		    const array_action_t *action, cm2_array_part_t part,
		    array_part_value_t what, uint32_t chip, uint32_t arg);

/*
 * The range's section's router-pending field before the step, on every
 * path: the driver keeps it per section from bundle fields alone, as it
 * keeps ALU-SUM, so a node-local caller may read it.
 */
uint8_t		array_step_router_pending(const array_step_t *step);

/* Whether RUG register reg, below 32, is the router's by the RUG map. */
bool		array_rug_is_router(uint32_t reg);

/* The chips' engine: chip's entry of the resolved cube pins. */
array_cube_pins_t array_step_cube_pins(array_step_t *step, uint32_t chip);
```

An action declares the parts whose values its chips may read in its
`value_parts`. A value read changes no part's state: the chips call
the router's value hook, and the router's receive, commit and discard
run only in the router's actions, where its slot acts. `value_parts`
keep the cycle from fusion and enter the marks (`design-array.md`
§§6.14, 7.2). A value read declared by an action that drives nothing,
such as a LOADA with BSEL, a read of flag 6 or a RUG read of a router
register, keeps no bundle off the packed engine's one-pass step, which
calls the value hook in the chips' receive as the step bus by bus does.
ROUTE's opcode entry, which drives the memory lanes and the global pins
with the router's values, keeps its bundle on the step bus by bus,
since the chips' pass does not call value hooks while it drives. A
sending CUBE-CNTL entry, whose chips drive their cube pins with
`value(WIRE_OUT)` under WDS 19, does not: the one pass runs the cube
pins through the function the step bus by bus runs them with, before
any receive, so the value hook is called in the same place on both
steps (`design-array.md` §6.12, *Bundles that latch*). An action
whose `value_parts` name an unmodeled part may raise `part-unmodeled`,
which the array derives from the declaration instead of each entry's
listing it, so on a machine with the router modeled such a read
declares no stop and forces no drain.

The router reads R, Cube-In and `flag6` through `array_step_read()`,
which serves planes of the range's chips to a node-local caller, and the
resolved data lanes through `array_step_lanes()`, which serves it
because its ROUTE action declares the memory read (`design-array.md`
§7.2). `array_step_read()`
refuses section items to a node-local caller, since on the parallel path
the stored value is not the bundle's (`design-array.md` §7.2); the
pending field therefore has its own reader, which serves the bundle's
value. `array_step_cube_pins()` is a step function of the chips' engine,
like `array_step_section_latch()`; no part calls it.

Errors: an argument out of range, a call in the wrong phase or an
undeclared use fails the array with `CM2_ERR_INTERNAL` through
`array_fail()`, naming the caller. `value` with `what` out of range or a
register the router does not own is the same internal failure; no guest
value reaches it unchecked, since the chips' tables select `what` and
the RUG map selects the register.

### 7.2 The router part

```c
extern const cm2_array_part_ops_t	router_part_ops;

/* Allocates both router states for the machine; power-up reset. */
cm2_status_t	router_create(const cm2_array_params_t *params,
		    router_t **router);
void		router_destroy(router_t *router);
```

The machine layer puts `&router_part_ops`, the router and its context in
the router's slots of `cm2_array_params_t` (`part_ops`, `part_self`,
`part_config`). Ops: `config_size` 0, since the router's decode reads
the cycle fields alone (`design-array.md` §7.2); reach
`CM2_ARRAY_REACH_OWN_SECTION`; `decode`
(router actions, with the declaration of section 6.4); `receive` (section
6.4); `commit` and `discard` (section 5.3); `idle` always true, since a
router changes only in router actions and an idle bundle is none;
`value`; the six schema hooks, each a call of the generated function
with the router's context. No `drive`, no `resolve` and no `settle`. `router_create()`
charges `params->budget` for both states and fails with `CM2_ERR_BUDGET`
or `CM2_ERR_NOMEM`, leaving nothing allocated.

### 7.3 The cube-wire part

```c
extern const cm2_array_part_ops_t	cube_part_ops;

cm2_status_t	cube_create(const cm2_array_params_t *params,
		    cube_t **cube);
void		cube_destroy(cube_t *cube);
```

Ops: reach `CM2_ARRAY_REACH_ANY_RECORDS`; `resolve` (section 6.1); `idle`
always true, since the part has no state. It is modeled in every machine
the configuration builds; the engine-test machines of `design-array.md`
§5.8 may leave it unmodeled, and their latching codes then stop as
`part-unmodeled`.

### 7.4 The decode tables

The changes to `src/array/decode.c`, `src/array/rug.c`,
`src/array/bundle_fields.c` and `design-array.md` §6.3:

| Entry | Change |
|---|---|
| LOADA | no router use; with BSEL it declares the router's values, served by `value(ROUTE_BUS)` on chips whose WDS is 19, and reads `flag6`, which the backward route bus grants from; it declares no stop of its own, since every route-bus value is defined (section 6.12); with any other WDS the chip loads B from Cube-In |
| LOADB | unchanged |
| STORE | no router use; the pending field comes from `next_latches()` |
| flag 6 read | declares the router's values, served by `value(FLAG6)` |
| flag 6 write | loads the `flag6` plane from R in every processor, whatever COND (inference `request-write`, section 6.6), no router use |
| ROUTE | split by `odd` through the PMODE slot of the opcode index, which is INSTR bit 15 for every opcode: odd 0 drives HI and the check lanes, odd 1 LO and the check lanes, both may drive the global pin; an observable router use; the memory-check errors |
| RUG register 1 | a chip register on `flag6` |
| RUG router register | a write is the router's action (section 6.4); a read declares the router's values, served by `value(RUG)` |
| RUG register 26 | read per chip: WDS 19 the wire output, through the router's values; under any other WDS the chip raises `unknown-rug-read`; no decode stop |
| cube table | every code under which chips send declares the cube pins in `may_drive` and the router's values, which a chip whose WDS is 19 drives (`value(WIRE_OUT)`), and its chips drive them, and raise their drive's stops, only when their section sends, its group latching (section 6.1); a code under which some chips latch is an observable use of the cube-wire part, declares `cube-wire-conflict` and is not node-local; a code under which chips only send is an internal use and node-local |
| `bundle_fields.c` | the router among the readers of `cm_op` and `instr` |

A LOADA with BSEL and a read of flag 6 declare the router's values, so a
run that holds either is not fused (`design-array.md` §6.14), though the
step calls none of the router's hooks for them; a LOADA or STORE without
them declares neither a router use nor its values, so LLS and LILS runs
without them fuse with the router modeled and cost what they cost
without it (section 12.3). A cube code that latches involves the
cube-wire part, so a run that latches, a NEWS loop among them, is not
fused and runs on the serial path (section 6.1), where the packed
engine takes each of its bundles in one pass beside the cube bus
(`design-array.md` §6.12).

### 7.5 Schema, snapshots and digests

The router's saved form is `router_state_encode()`'s, framed by
`design-snapshot.md`. The array's canonical walk covers the item tables,
the `flag6` plane and the pending field among them;
`cm2_array_state_digest()`, the engine pairs and the snapshot writer also
take every modeled part's schema state through the part's schema hooks
(section 7.1), in part order, so no consumer names the router
(`design-state-schema.md` §7.2; `design-snapshot.md` §5.3). Restore runs
the router's `restore` hook on the fresh machine's router.

The router's layout lines, which the part's `layout` hook writes from
the schema, enter the snapshot layout digest, so every field the schema
declares, the ejector's stages among them, is part of the layout: adding,
widening or removing one changes the layout digest, and the state
digest of every machine with the router modeled. `test_snapshot_layout`
and the golden snapshot (`tests/test_snapshot.c`) pin the two, and are
re-pinned in the change that alters the schema (`design-snapshot.md`
§8). The stages' check hook refuses, in a snapshot, a bit at or above
the kind's K in any stage, like the other per-row fields (section 5.3).

### 7.6 Configuration

No key: the router's sizes follow the `chip` key (`design-array.md` §7.7).

### 7.7 Tools and test data

`cm2-nano` traces render ROUTE fields and the router's register reads,
and print router fields through the schema's generated field table.
A test program gets the router and the cube wires through its machine
line's keys `router modeled cube-wires modeled`, and the text trace
writes those keys, so a trace replays on the parts it ran on
(`design-array.md` §§5.8, 5.9). A bundle line names the partition
group of each clocked section outside the lowest clocked section's
group with `group.s=g` (section 5.1), and the text trace writes those
names, so a cube transfer traced under split groups replays with the
same wires cut (section 6.1; `design-array.md` §§5.8, 5.9). Tests that
read TMC's files take the extracted tape 2 directory from
`CM2_CMSS61_OPTIONAL_DIR` and the 6.1.04 runtime from
`CM2_RUNTIME_DIR`, and are skipped with a message when the variable is
unset (CLAUDE.md, "Historical material and evidence").

### 7.8 Other subsystems

- **`design-partitions.md`:** the scheduler fills `cm2_bundle_t.group`
  from the route (section 5.1); what crosses a wire between two
  partitions, the question of its §7.6, is section 6.1's subject, which
  records inference `cube-group-cut` there.
- **`design-microword.md`:** the bundle carries `group`.
- **`design-panel.md`:** the chips' global drive in ROUTE fills the
  lights' `term` from `value(MESSAGE_PRESENT)`.
- **`design-sprint-fpu.md`:** the backward pass loads each reply bit
  into R from SPRINT's transposer A (`backward.lisp`, TA-TO-R-LATCH;
  section 6.9), so the get oracle of section 11.5 depends on the
  transposer model.
- **`design-timing.md`:** nothing; the router adds no cost, and no rule
  of its gives router timing, since no source gives one.
- **`design-state-schema.md`:** `STATE_SCHEMAS` lists
  `src/net/router.schema`.
- **`design-snapshot.md`:** the router's form travels in the array root
  through the part interface's schema hooks (section 7.5).
- **`design-sequencer.md`:** nothing; register 2 changes nothing in the
  array.

## 8. Compatibility and migration

Nothing persisted migrates. The router's state reaches a file only in a
snapshot, whose array root carries the `flag6` plane, the pending field
and the router's form, and whose layout digest covers them through the
items and the part's `layout` hook; a build reads only snapshots of its
own layout and refuses any other with `CM2_ERR_UNSUPPORTED`
(`design-snapshot.md` §§5.5, 6.2; decision D28). Recordings of
full-system runs carry no router state: replay re-executes the machine,
so a recording made under another router model replays to the first
point where the two models' results differ, and replay names that
divergence (`design-frontend.md`, requirement F10). Programs that stop
on an array without the router's parts run under this design: LOADA and
STORE declare no router use, a STORE with FLAGW 6 writes a plane,
latching cube codes resolve instead of stopping, and a read of register
26 under WDS 19 returns the wire output. Traces render ROUTE fields.
Test programs keep their syntax and gain the part keys that model the
router and the bundle name `group.s=` (section 7.7); the plane is
written `flag6` and the pending field `router-pending`, like the other
planes and section fields.

## 9. Failure handling, diagnostics and debuggability

| Failure | Detection | State left | User sees |
|---|---|---|---|
| two drivers on a latched wire | the latching chip's receive | the array after bundle k − 1 | stop `cube-wire-conflict`, chip and action |
| ROUTE outside the model | the router's receive | same | stop `part-unmodeled`, the router and the case (section 5.6) |
| cube-out read under a WDS other than 19 | the chip's receive | same | stop `unknown-rug-read` |
| router message-parity error | the router, in ROUTE | modeled: error code 0 raised | as any CM error (`design-array.md` §6.7) |
| ROUTE memory-check error | the chip | modeled: code 2 | same |
| bad snapshot | the router's parse and check hooks | unchanged | `CM2_ERR_INVALID` or `CM2_ERR_MISMATCH` naming the field |
| internal: a hook out of contract | `array_fail()` | array failed | `CM2_ERR_INTERNAL` naming the caller |
| allocation | `router_create()`, `cube_create()` | nothing | `CM2_ERR_BUDGET`, `CM2_ERR_NOMEM` |

Debugging: `cm2-nano` prints every router field through the schema's
generated field table; the router's state digest isolates a divergence to
the router in engine pairs; the petit-cycle trace TMC's software keeps
(registers 0 to 14, 20 and 28) is readable as RUG reads.

## 10. Security

cm2 is an archaeology toy, and the design keeps basic hygiene. The
untrusted inputs are bundles (guest actions), snapshots and TMC's files
read by tests and research scripts.

- **Guest-formed indices.** Every index the router forms comes from a
  bounded field: rows below 7, columns below 12, processors below 16 (a
  cell address is four bits), a register below 32 through the RUG map, a
  parity command below 16, a far chip from the table or
  `CM2_ARRAY_NO_CHIP`; no guest value indexes an array unchecked
  (decision D12; `design-array.md` §10.2).
- **Snapshots** parse through the generated parser, which checks every
  bound before use and recurses only as deep as the schema nests.
- **Test files** are read as data by tests and `research/router/`
  scripts, with input size and nesting bounded (`sexp.rb` caps 1 MiB and
  a depth of 32) and every list checked against the shape its user
  expects before anything indexes or expands it, so a row of TMC's
  decision table expands to at most 32 completions; nothing in them is
  evaluated, and a malformed file ends in a diagnostic. The C tests
  read the testers' lists through `tests/support/lisp_list.c`, which
  takes a file of at most 1 MiB, finds a `defparameter` outside
  comments, strings and character literals, requires its quoted list
  right after the name, and reads only the shape its caller names: at
  most 3 levels, 4,096 items in the outermost list, 65,536 integers,
  each from 0 to 0xFFFF, and `#|` comments nested at most 8 deep. Its
  recursion is as deep as the caller's shape, whatever the file holds.
- **Information flow between groups** is cut by construction (invariant
  R6). Residual: two groups share one clock and one bundle, so a group's
  timing is visible to the other, as `design-partitions.md` accepts.

## 11. Verification and testing

### 11.1 Map

| Requirement or invariant | Tests |
|---|---|
| F1, F2, R5, R6 | cube unit tests; groups property (11.4) |
| F3 | NEWS loop pinned test; post-load unit tests |
| F4, R7 | register write-read per kind; schema coverage |
| F5 | stage unit tests; TMC's testers (11.3); quiet-ROUTE property (11.4); cold-boot replay and the send and get oracle (11.5) |
| F6, R3 | value-hook unit tests; decode-table declaration tests |
| F7, R4 | view unit tests; eager-reference property; fusion suite |
| F8, R8 | schema round trip, refusal and reset tests |
| F9 | inference recording tests |
| R9 | ejector unit tests (11.2); ejector property (11.4); TMC's ejector tester (11.3); the send oracle (11.5) |
| N1, R1, R2 | determinism, shard and section suites; the router's traffic on the one pass (11.2) and one pass against the step bus by bus (11.4) |
| N3 | `cm2-bench` (section 12.4) |

### 11.2 Unit tests

- **Cube wires:** each code from 1 to 7 on a 2-chip, 4-chip and
  64-chip machine; one driver, none, both ends (conflict when latched, no
  stop when not), a chip latching its own drive under codes 5 and 6,
  absent dimensions, `first_chip` 32 and 512, unclocked sections and
  groups; the order of section drives permuted; the sending set, with a
  section whose group latches sending and a section of another group,
  which latches nothing, driving nothing and raising nothing, a reserved
  Which-Dims-Send among its codes.
- **Post-load:** a STORE that loads Cube-Sel 5 sends R[5]; a LOADB that
  loads R sends the loaded value; WDR 29 in LOADA, WDR 30 in STORE.
- **Registers:** each router register written and read back on each
  kind; unused bits; the `power-up-zero` records; register 1 on the
  plane; a STORE to flag 6 loading R whatever COND, its carry table and
  what a LOADA with BSEL put in B (`request-write`), and a send's
  message injected and delivered after its llsr's STORE to flag 6
  under COND 0, as the 1991 send issues it; register
  26 under WDS 19 and the stop under 18.
- **Pending field and view:** a LOADA, a STORE and both between router
  actions, two STOREs with different CUBE fields, and a RUG read of
  register 28 between them; `router_view()` for every pending value,
  against the eager copies.
- **Stages:** the decision rule exhaustively over 7-row and 5-row
  columns; modes, merge, valve, release and wires on single messages,
  forward and backward; the a_0 example of section 6.8 and the wire
  example of section 6.9; checker codes and snarf 4's stop; latch
  empty-p's formula on the snarfifier tester's cases, and latch deliver
  leaving `empty_p`; the order of section 6.4's steps, with a match at
  cycle 43 between messages for processors 0 and 8 of one chip, which
  must not fold, a ROUTE that latches message-present leaving every box
  at 1, and the ROUTE that matches writing the unfolded output; the
  boxes frozen from the match to the next latch message-present, with
  two messages that agree through the match and differ after it and the
  boxes read back through register 2 where the 1991 forward pass saves
  them, the test also computing the boxes a comparison that went on
  would leave and requiring them to differ from the expected ones, so
  that the case fails that reading; folds derived from boxes the
  comparisons load and from boxes a register write loads, chains of
  K − 1 steps among them;
  `msgp_out`; combiner functions on 2 and 3 rows, the add carry across
  ROUTEs; the backward entry fanning a reply out to folded rows; the
  backward exit mapping with `inject_p` 0; a get's reply that waits a
  petit cycle in a buffer reaching its requester intact beside one
  fetched from R, under TMC's backward router tester's schedule, with
  its parity commands, and the 1991 get's (section 6.9, *The buffer
  loop*), and on a 4,096-chip
  machine a reply that crosses wire 11 from a buffer doing so from an
  even sender and from an odd one; wire 11 backward on a 4,096-chip
  machine, every chip sending bit B − 1 of RBP, or of the output-end
  unit's first latch under a select already in force, whether before
  the LOADA or after it; every parity code; codes 8 to
  15 acting as their CUBE<2:0> (a ROUTE after a STORE with CUBE c + 8
  leaving router state and errors as one after CUBE c, for each c below
  8, on random routers in both directions; the STORE 0x6917 of
  `SPRINT-DELIVERY-PHASE-1-PHASE-2-NO-COMBINING`'s cycle-1 llsr making
  the forward ROUTE after it clear the input-end unit's first latch;
  `router-parity-cube3` recorded under 8 and above, in a ROUTE and in a
  backward wire read, and not below, and strict mode stopping on it);
  and the backward limits stopping.
- **Ejector and route bus** (section 6.12): a single bit that leaves
  the heart in some ROUTE reaching B first at the LOADAs after the
  fourth ROUTE that follows, no LOADA before them loading it and every
  LOADA between that ROUTE and the next loading it alike, since the bus
  does not change between ROUTEs, with RUG writes of unrelated
  registers, LLS bundles and extra LOADAs between the ROUTEs leaving the
  count alone; a LOADA whose bus value the test computes from the stages
  as section 6.12 gives them, against `value(ROUTE_BUS)`; the OR of two
  rows naming one processor; rows K and above never reaching a stage; a
  latch deliver presenting the deliver-p before it until the next ROUTE,
  to two LOADAs alike, and dropping the bit in `eject_stage[1]`; the
  1991 receive of section 6.12's table, llsrs 43 to 48 with the bits
  and deliver-p values the table names, and the llsr of cycle 63
  receiving data bit 4 of a 32-bit send across phase 4's repeated
  cycle 48; SPRINT's
  three phase-3 schedules, with no index bits, 3 and 7, each delivering
  its message-present bit and data on the llsrs the schedule receives
  them on; a forward read raising no stop and recording `router-eject`,
  with deliver-p set by a latch deliver or by a RUG write of register
  28, and under WDS 18 before the chip's WDS became 19; a backward ROUTE
  shifting the stages and the backward bus ignoring them.
- **Parity check** (section 6.13): a check under code 5 raising the
  error where the second latch is 1 under a set `fwd_msgp` bit, and not
  where heart-out is 1 and the second latch 0, which is the 1991 send's
  cycle-24 state of research survey §48, finding 6, so the case fails
  the reading that XORs the checking ROUTE's bits; the same under code 6
  backward with `bwd_msgp`; the parity bit of a message reaching the
  check through the first latch, a LOADA and the second.
- **Decode tables:** every router value read is declared in its cycle;
  LOADA without BSEL and STORE declare no router use; ROUTE's two entries
  drive the halves `odd` names.
- **The router's traffic on the one pass** (`design-array.md` §6.12):
  from the state the router's `router-wires` workload builds, a heart
  whose valving rows hold messages, where a spy on the value hook
  confirms that some wire output is not 0, and from the cold-boot
  set-up's state, the 1991 llsr's four bundles run on the packed engine with
  `array-chips-alone` on and off and on the reference engine, forward
  and, from a router turned backward, backward, on a Beta and a Boxer
  machine of 64 chips and on a 4,096-chip machine, whose wire 11 is
  joined; the LOADB and the STORE take the one pass, the ROUTE does not,
  and after every bundle the three runs agree on the router's state,
  Cube-In, the inference record and every output. One case puts a
  chip's WDS at 19 and its far chip's at 18 under codes 5 and 6 across
  two sections of one group, so that a wire with a router's drive at
  one end and R at the other conflicts, and the stop is the same on
  the three runs. A latching RUG write of a router register, under
  code 2, takes the one pass and changes the router's state in its
  receive as on the step bus by bus.

### 11.3 Pinned tests from TMC's testers

`tests/test_router_testers.c` reads each tester's patterns and lists at
run time from `CM2_CMSS61_OPTIONAL_DIR`, drives the bundle sequences the
tester issues, and reads registers and memory back as the tester does:

- heart: the hold-merge, desperation and all-bad-wire patterns (decision
  rule, and the LOADA copy into RBI, section 6.5), the column test, and
  the forward and backward switch tests with their flushes and their
  recorded cube-out, heart-out and delivered lists (data paths and
  wires). The forward switch test issues only even cycles, so no
  column releases in it; the release complement is pinned by the unit
  test of the forward wire outputs (`test_wire_output_forward`) alone;
- grant and injector; snarfifier; match box; backward router;
- function box: the combined value in the buffer word of the ROUTE
  right after each heart-out write, which places the stages after the
  combiner;
- ejector: each cell-address and deliver-p pattern read back through a
  LOADA with BSEL after the tester's four ROUTEs. The tester's read
  fails a model with a stage too many, whose last stage still holds the
  state before the write. A check the tester does not make covers the
  other side: for each combining row, delivering alone to a processor
  of its own, a send of a 0 in that row with the tester's four ROUTEs,
  then a send of a 1 read after three ROUTEs, which must still show the
  0, and after a fourth, which must show the 1, so a model with a stage
  too few fails. One row and one deliver-p make the two sends' bus
  values differ; complementary patterns over several rows naming one
  processor need not, since the bus ORs them;
- message parity: forward parity, backward message-present and parity
  errors, with the tester's pump of a ROUTE and a LOADA before each
  checking ROUTE.

Each case cites its tester file. A failing case is a design question,
not a tuning knob: the reading it contradicts is revised in this
document first. The three research scripts (`heart-decision.rb`,
`heart-switch.rb`, `heart-backward.rb`) stay the reference readings, and
each heart test compares the C model with the lists the scripts check.

### 11.4 Property and differential tests

- **Eager reference** (R4): random streams of LOADA, STORE, ROUTE, RUG
  and flag-6 bundles against a model that applies each LOADA and STORE
  effect in its own bundle, comparing every chip's view and every getter
  after every bundle.
- **Groups** (R6): a machine of two groups against two machines, in
  state, errors and stops, with cube codes drawn per group, among them
  bundles in which one group only sends, with reserved Which-Dims-Send
  values, while the other latches.
- **Sections:** a four-section machine with agreeing records against a
  one-section machine of the same chips, cube transfers included.
- **Shards and fusion:** router streams at every shard count, and fused
  against unfused, comparing router state and the pending field.
- **One pass and the step bus by bus:** the router streams of this
  section, the groups property's streams among them, run on the packed
  engine under the default set and with `array-chips-alone` off and
  must agree bit for bit with each other and with the reference engine;
  the run counts the latching bundles the one pass takes in which some
  sending chip under WDS 19 drives a nonzero wire output, as a spy on
  the router's value hook sees it without a guest operation
  (`design-array.md` §11.4), and requires at least 100 of them.
- **Ejector** (R9): random streams of LOADA with and without BSEL,
  LOADB, STORE, RUG writes of registers 15, 16 and 28 and ROUTEs with
  every snarf code but 4, forward and backward, checking after every
  bundle that the stages changed only in ROUTE bundles, that each ROUTE
  shifted them as `eject_shift` gives from the state before it, and that
  every forward bus value is the OR of `eject_stage[2]` by cell address. The
  streams also run on the reference and packed engines, sharded and
  single-thread, fused and unfused, and their router states, stages
  included, must match bit for bit. A LOADA with BSEL declares no stop,
  so outside strict mode its bundles carry no `may_stop` mark
  (`design-array.md` §7.3), and the streams also run under the
  sequencer's run-ahead against lockstep.
- **Quiet ROUTEs:** random states meeting section 6.17's condition; a
  ROUTE changes only RBP, `last_cycle` and, under snarf 5, `matched`.
- **Determinism:** two runs of one send leave identical router state at
  every petit cycle (manual §7.2).

### 11.5 End-to-end

`tests/test_router_send.c` runs Paris sends and gets through the 6.1.04
image's router routines on the native API, as `tests/test_paris_smoke.c`
does, and checks delivery against a message-level oracle: each destination
receives the combination of the messages addressed to it under max, add
and OR, one of them under overwrite, and each requester of a get its
value, two requesters of one address among them. It runs with the chips'
error enables set and fails on any message-parity error, on a Beta
machine and on a Boxer machine, at 8,192 processors and at 65,536, the
only size whose chips join wire 11. The get loads its replies into R
from SPRINT's transposer A, so its oracle depends on the transposer
model (section 7.8).

The oracle tests what the 1991 software exercises and the switch tests
do not: the backward fan-out and exit mapping, wire 11, the entry from
RBI, and messages longer than the switch patterns. Two of its cases are
built to tell readings apart, and each checks that it does:

- **Buffered messages** (latch deliver, section 6.10). A send in which
  no chip has more than I senders, so that every message is injected in
  the first petit cycle and no processor requests after it, to
  destinations that leave messages waiting in the buffers for later
  petit cycles, with 32-bit values whose bits 26 to 31, the data bits
  that enter the heart after cycle 44, are not all 0. Between bundles
  the test reads the router's state and fails unless, at the latch
  deliver of cycle 44 in some petit cycle, a row whose `empty_p` is
  clear, so that its buffer is still feeding a message, gets 1 from
  latch empty-p's formula. Under the reading in which latch deliver
  loads `empty_p`, that row's input is 0 from cycle 45, since no
  processor requests, so the bits of the waiting message that enter
  after cycle 44, which are not all 0, become 0, and the oracle or the
  parity check fails: the case fails that reading by construction.
- **Two requesters of one address** in a get. The case checks the
  fan-out and the exit mapping. It does not test whether the match boxes
  stop comparing, since the two requests carry the same bits; the unit
  test of section 11.2 pins that reading (section 6.11).

The oracle checks the ejector's delay and the presentation after a
latch deliver against the 1991 send's receive schedule, and the
second-latch parity check against its check of cycle 24: a model one
stage off delivers every value shifted, and the XOR check raises the
message-parity error from the second petit cycle on (sections 6.12,
6.13; research survey §48, findings 5 and 6). It cannot tell apart the
places the gate may sit, which every TMC sequence meets alike, nor the
old deliver-p from the latched one, since the send latches one value
twice (section 6.12). It cannot settle two further readings. The
backward parity codes: no 1991 get runs a backward check with a
message-present bit set (section 6.13). The Boxer
erratum: the model does not implement it (section 6.13). The cold-boot
replay (`tests/test_coldboot_replay.c`) passes its router and cube lines
with both parts modeled, the error register ending as step 7 wrote it.

### 11.6 Fuzzing and sanitizers

The bundle fuzzer generates ROUTE and cube codes, both directions and
every parity code. The router's generated parser gets a fuzz target.
Every suite runs under `check-asan` and `check-ubsan`; the sharded router
suite under `check-tsan`.

## 12. Performance

### 12.1 Cost model

A latching bundle costs one resolution, 12 lookups per chip, and one wire
output per sending chip, built from the chip's view. A ROUTE costs one
router advance per chip; the router output is computed twice, by the
chips' `value(ROUTER_OUTPUT)` and by the receive, from one view
(section 6.4). LOADA, STORE and the other LLS bundles cost the router
nothing. In the 1991 llsr every bundle involves a part: the LOADB and the STORE
latch, the LOADA reads the route bus under BSEL and the ROUTE is the
router's. None fuses, and each runs on the serial path. The packed
engine takes the LOADA in one pass, and the LOADB and the STORE in one
pass beside the cube bus, the chips' sends and the resolution chip by
chip; the ROUTE keeps the step bus by bus (`design-array.md` §6.12; *The
router's traffic on the packed engine*, below). A forward petit cycle of a 32-bit message is about
80 llsrs (estimated from the message format of manual §7.2, 52 bits from
the present bit to the parity bit, and the heart's latency of 24 llsrs
of section 6.8).

The ejector adds to each ROUTE, per chip, four loads (`output`, two
stages and `deliver_p`), two ANDs (the K mask and the gate), a compare
and select on the snarf code and three stores, about ten operations
against the advance's 300 (estimated, section 6.18), and to each
forward read of the route bus a loop over the K rows of
`eject_stage[2]` in place of the loop over `output` and `deliver_p`,
which costs the same. Both
engines and every path share that code through the part hooks, so the
packed engine pays the same per chip as the reference engine and gains
nothing to vectorize. At 4,096 chips the shift costs a few microseconds
per ROUTE (estimated: about 41,000 operations at the stand-in's rate
of section 12.2, about 84 operations per chip in 33 µs), against the 0.84
to 0.85 ms per ROUTE that `router-route` measured at that size on a
workload that drew snarf codes 4 and 7 as 0, and 0.83 to 1.09 ms on one
that drew latch deliver too (Apple M3 Max, Apple clang 21.0.0, `-O2 -g`,
median of five; `TODO.md`, the ROUTE cost item). Memory: the stages
add three bytes per chip to each router state, 12 KiB per state and 24 KiB for the two at
4,096 chips, and 12 KiB to a snapshot. A LOADA with BSEL declares no
stop, so outside strict mode its bundle carries no `may_stop` mark; it
still declares the router's values, so it neither fuses nor leaves the
serial path (section 7.4).

**The router's traffic on the packed engine.** Host measurements §27
classified the bundles that ten recorded sessions at 8,192 processors
step bus by bus. Bundles that latch take 42.8% of that slow path's host
time and ROUTEs 33.0%. In sessions X3, X5, B and Y, 83 to 99.8% of the
latching time is the router's wire sends under WDS 19; in F, 89% is
sends under another WDS, 84% of its latching bundles sending along a
dimension, as in NEWS, and 7.7% under WDS 18. On the step bus by bus
(`design-array.md` §6.1):

- *A bundle that latches* (a NEWS STORE, a cube swap's NOP, the llsr's
  LOADB under code 2 or its STORE under code 3) pays the step's frame:
  the drives, slot clearing, driver checks and chip-by-chip resolution
  of the memory lanes, the instruction bus and the global lines, and
  the chips' receive gathering the resolved lanes. Then the cube bus:
  each sending chip computes the latches its cycle leaves and drives
  its pins by its WDS, under WDS 19 through `value(WIRE_OUT)`, which
  builds the chip's view and walks the twelve columns' valves
  (section 6.8); the cube-wire part resolves every chip's twelve pins
  (section 6.1); and in the chips' receive each latching chip loads
  Cube-In by its WDR. The router does not act; its only hook called is
  `value`.
- *A ROUTE* pays the frame, with the chips driving one half of the
  buffer word with `value(ROUTER_OUTPUT)`, the check lanes with the
  parity of the resolved word and the global pins with
  `value(MESSAGE_PRESENT)`. Then the router's receive, chip by chip:
  the view, the ejector's shift and the forward or backward advance
  (section 6.4); and the chips' receive, which checks the buffer word.

Subtracting the frame that host measurements §25 measured on bundles
that differ from these only in the cube bus or the router
(`design-array.md` §12.1) splits their cost, at 8,192 processors on one
shard:

| Bundle | Measured (host measurements §27) | Frame (estimate) | Cube bus (estimate) | Router (estimate) |
|---|---|---|---|---|
| NEWS STORE | 25.6 µs | 17 µs | 8.6 µs | none |
| cube swap NOP, WDS 18 | 28.4 µs | 19 µs | 9.4 µs | none |
| LOADB under WDS 19 | 38.2 µs | 19 µs | 19 µs, of which the wire outputs 5.0 µs (measured, below) | none beside the wire outputs, which the cube bus holds |
| ROUTE | 76 to 88 µs | 19 µs | none | 57 to 69 µs: about 50 µs of the router's advance, the rest its values in the chips' drives and the buffer word's check |

Host measurements §29's profile of the WDS-19 LOADB measured the wire
outputs at 5.0 µs of its cube bus at 8,192 processors:
`forward_wires()` 3.55 µs and the value hook's per-call checks and
records 1.46 µs. The router's advance is the ROUTE cost item's
breakdown in `TODO.md`, about 400 µs at 4,096 chips, measured at master 5c094ce under host loads of 40 to 120 and
kept in no dated record, scaled to 512 chips; it is the least certain
entry.

Of these costs, the router's per-chip advance is the model itself: each
router is node-local and advances from its own view (invariant R2), so
only a faster reference, the refactors the ROUTE cost item lists, or a
second, bit-sliced definition shrinks it. The wire outputs are values
of the router's state before the step, one per sending chip, and each
chip's is read once per llsr, the even chips' in the LOADB and the odd
chips' in the STORE, so a cache of them would move the work to the
ROUTE, not save it. The resolution and the latch are per chip by
definition (sections 6.1, 6.2). The frame is the step's general
overhead, the same in every bundle the step bus by bus takes. The one
pass removes it from the bundles that latch, since nothing in them
needs the memory lanes resolved chip by chip before the receives, and
runs their cube bus through the step bus by bus's own function
(`design-array.md` §6.12, *Bundles that latch*). A ROUTE needs the
frame: its chips drive the lanes with the router's values and the
router's receive reads the resolved lanes, so they resolve, chip by
chip, before the receive. The router's message delivery therefore
takes no fast-path form for the bundles that latch, whose sends change
no router state and read the router through the hook they already use;
only a fast path for ROUTE would need the router's advance in such a
form (section 15).

Against the step bus by bus with the lanes' fill (*SPRINT's loads
from memory*, `design-array.md` §12.1), the one pass saves 15.2 µs a
NEWS STORE, 8.7 to 9.0 µs a cube swap's NOP and 7.8 to 8.7 µs a send
under WDS 19 at 8,192 processors, and 121 to 124, 63 to 69 and 63 to
64 µs at 65,536 (host measurements §29). On the one pass those
bundles cost 9.7, 9.5 to 9.8 and 19.5 µs at 8,192 processors, 95 to
98, 87 to 89 and 166 to 171 µs at 65,536, within section 12.3's
budgets. Four of
§27's sessions were replayed at 8,192 processors, once on each build;
every bundle §27 counted as latching with no other refusal took the
one pass, and B 720 more:

| Session | Bundles moved | Replay before and after (s) | Saving (s), share of replay | Per bundle moved | §27's bound |
|---|---|---|---|---|---|
| F | 1,883,566 | 167.08, 137.79 | 29.29, 17.5% | 15.6 µs | 19.9% |
| X5 | 359,735 | 39.32, 34.08 | 5.24, 13.3% | 14.6 µs | 31.7% |
| B | 603,495 | 65.63, 58.01 | 7.62, 11.6% | 12.6 µs | 29.9% |
| Y | 3,908,241 | 426.15, 363.19 | 62.96, 14.8% | 16.1 µs | 31.6% |

The bound is §27's saving if those bundles cost a one-pass step. The
one pass takes about nine tenths of it in F, whose sends go along a
dimension, and 39 to 47% in the sessions whose latching is the
router's wire sends, whose cube bus is larger. X2, X3 and B5, whose
latching bundles are 7.4 million, 26,000 and 1.2 million, and D, X and
V, with 24,572 between them, were not replayed. The 2,727,202 latching
bundles of §27 in which SPRINT also reads the lanes take the one pass
only where no driver declares a memory lane. No recording of 65,536
processors replays, so at that size the benchmarks are the measure:
`news-shift` takes 55 to 57% less there, `cube-swap` 42 to 44% and
`router-wires` 27 to 28%.

What remains after it is the cube bus, 95% of a latching bundle on
the one pass, 9.05 µs of a NEWS STORE and 19.1 µs of a send under WDS
19 at 8,192 processors (host measurements §29), and the ROUTEs. The
ROUTEs' cost is the router's advance and the frame, which refactors of
the reference cut, the ROUTE cost item's for the router and the
reference engine's B4 item's per-range lanes for the frame
(`TODO.md`). The same switch decode that cuts the heart also cuts
the wire outputs, which `forward_wires()` decodes from the dimension
registers on every read, 3.55 µs of a send under WDS 19. A packed cube
bus and a bit-sliced router are weighed in section 15.

### 12.2 Numbers

Measured on the primary host (host measurements §8; Apple clang 21.0.0,
`-std=c17 -O2 -g`, 4,096 chips, three runs at a one-minute load average
of about 58): per-chip resolution 33.1 to 33.3 µs of CPU per bundle;
resolution a dimension at a time 20.0 to 20.5 µs, plus 22.4 to 22.5 µs
to rebuild its masks of joined wires whenever the clocked mask or the
groups change; the wire outputs of the 2,048 sending chips 14.9 to 15.8
µs per latching bundle; the router stand-in 32.7 to 33.6 µs per ROUTE.
The chips' chip-by-chip path costs about 430 to 510 µs per bundle at
65,536 processors and 43 to 90 µs at 8,192 (host measurements §6, load
about 65, the columns without `array-chips-alone`).

Estimated from those, with the full router at two to three times the
stand-in: one llsr at 65,536 processors costs about 1.9 to 2.2 ms on one
thread, four bundles of the chips' serial work, two resolutions with
their wire outputs and one ROUTE, and a forward petit cycle about 150 to
180 ms; at 8,192 processors about 15 to 30 ms. The chips' serial work is
about nine tenths of it, so the router's own budgets are not what limits
a send.

Measured with the full router (host measurements §27; Apple M3 Max,
Apple clang 21.0.0, `-O2 -g`, `cm2-bench -r 5`, one shard, two passes,
load averages 7 to 8), on the step bus by bus: a latching LOADB under
WDS 19 costs 38.2 µs at 8,192 processors and 309 µs at 65,536 in four
sections, a ROUTE 87.9 µs and 0.70 ms, and `router-llsr` 44.4 µs and
358 µs a bundle, 177 µs and 1.43 ms an llsr. In the recorded sessions
of §27 a ROUTE took 76 to 88 µs and a latching bundle under WDS 19 36
to 39 µs at 8,192 processors. The llsr thus costs somewhat less than
the estimate above, and the step's frame, the router's advance and the
wire outputs dominate it, not the resolution (section 12.1).

### 12.3 Budgets

At 4,096 chips on one thread: 40 µs per latching bundle for the
resolution, 20 µs per latching bundle for the sending chips' wire
outputs, 120 µs per ROUTE. Fused LLS and LILS runs cost what they cost
without the router. If the resolution misses its budget, two fast paths
are held in reserve, each with an off switch and defined as equal to the
per-chip loop: resolution a dimension at a time, and a sharded
resolution between two barriers.

On the packed engine's one pass, on one shard, a latching bundle costs
at most 12 µs for a NEWS STORE or a cube swap's NOP and 25 µs for a
send under WDS 19 at 8,192 processors, and at most 100 µs and 195 µs at
65,536 in four sections. These are section 12.1's estimates with a
quarter added; `news-shift`, `cube-swap` and `router-wires` check them.

### 12.4 Benchmarks

`cm2-bench` has, at 8,192 and 65,536 processors: `cube-swap` (32 bits),
`news-shift` (one NEWS shift of a 32-bit field), `router-wires` (LOADBs
under WDS 19 with a busy heart: resolution and wire outputs, µs per
latching bundle), `router-wires-backward` (the same with the busy
router turned backward, each wire through the entry's folds),
`router-route` (ROUTEs with a busy heart, µs per ROUTE), `router-llsr`
(the 1991 llsr's four bundles from a state in which no row delivers,
reported per bundle, a quarter of an llsr, which checks the estimate of
section 12.2),
`router-llsr-deliver` (the same from a state in which every combining
row delivers, so that each forward read runs over set stages) and
`router-send` (a Paris send of a 32-bit field to random destinations,
messages per second), the median of five runs against the parent
commit. `router-route` draws latch deliver among its snarf codes and so
covers both branches of the ejector's shift. `router-llsr` keeps its
workload whatever the ejector's model, so it compares a change to the
ejector before and after; `router-llsr-deliver` measures the read with
rows delivering.

The one pass for bundles that latch (`design-array.md` §6.12) is judged
by `news-shift`, `cube-swap`, `router-wires` and `router-llsr` at both
sizes on one shard, under the default set and with `array-chips-alone`
off, two passes alternating before and after, against section 12.1's
estimates and section 12.3's budgets; by profiles of `router-wires`
and `news-shift` before and after it (`research/arrayprof/xprofile.sh`)
that split the one-pass step, the fill, the cube pins' slot clearing
and driver check, the chips' sends, within them the value hook's
checks and records apart from `forward_wires()`, the resolution and
the latch; and by replays of sessions F, X5, B and Y of host
measurements §27 before and after, with the `chips-alone-bundles`
counter, each of which must save at least half the low end of its
estimate in section 12.1, F 6% and X5, B and Y 7% of its replay time
(`design-array.md` §12.4). The results go into host measurements §29,
and section 12.1 is restated from them.

## 13. Portability

No platform API: the parts are plain C17 loops, so the Linux port needs
nothing.

## 14. Dependencies

No dependency is added: the router's schema uses the state-schema generator
(`design-state-schema.md`), and the research scripts use only Ruby's
standard library.

## 15. Alternatives considered

- **A message-level router.** It lost because guests read the router's
  registers and trace, and TMC's tools expect identical state at every
  petit cycle.
- **The router drives buses.** It lost: a drive hook adds declarations
  and a second driver of the data lanes and pins, with no gain.
- **LOADA and STORE as router actions.** It lost: no LLS run fuses, and
  every NEWS loop would call the router for nothing.
- **Readers that apply the pending field themselves.** Each getter and
  stage would combine the stored latches with the pending field, and
  exactness would rest on every reader doing so. It lost to the view,
  which one function builds and which the stage functions take in place
  of the chip (section 6.5).
- **A model limited to cold boot's ROUTE,** stopping on every other
  ROUTE. It lost: the full model makes cold boot's ROUTE a quiet ROUTE,
  a property it tests (section 6.17), so the limited model is a stage of
  the roadmap, not a design of its own.
- **Folds latched at the match beside boxes that go on comparing.** It
  lost for simplicity alone: it behaves as the model does in every 1991
  send and get, since a get's requests for one address carry the same
  bits, but it keeps a fold field and a relation between that field and
  the boxes, where boxes that stop at the match leave the folds a
  derived fact (section 6.11).
- **Latch deliver loading empty-p,** as the snarfifier tester's comment
  says. It lost: a 1991 send's messages that wait in a buffer would lose
  the bits that enter after the latch deliver of cycle 44 (section 6.10).
- **RBO as BETA draws it.** It lost for simplicity alone: nothing
  observed separates it from the direct write, and it makes every STORE
  a router reader or the pending field record where each LOADA fell
  (section 6.14).
- **Backward wire 11 carrying the view's RBI,** so that an even chip,
  which sends before the llsr's LOADA, sends the word before the one an
  odd chip sends. It lost: replies crossing dimension 11 from an even
  chip's buffer arrive one llsr late, which the full system measured at
  65,536 processors; carrying RBP, the bit the next ROUTE enters, needs
  no latch of its own (section 6.9).
- **Parity commands applied at the STORE.** It lost: a clear at the STORE
  and an XOR at the next ROUTE give the same result only while every
  ROUTE has its own STORE, and the testers' select reads the generator's
  value at the ROUTE; acting in ROUTE needs no extra case.
- **Reproducing the Boxer parity erratum.** It lost for simplicity, by
  the decision of section 16.4: it makes every LOADA, LOADB and STORE on
  a Boxer machine a router reader, which stops fusion there, to
  reproduce a fault the 1991 software guards against (section 6.13).
- **The 1991 backward code's reading of the parity codes.** It lost, by
  the decision of section 16.4: TMC's testers ran as diagnostics against
  chips and agree with each other (section 6.13).
- **Cut by register 2's machine-size code.** It lost: it needs the DIM
  PAL's equations, which no drawing gives.
- **No cut between groups.** It lost: it breaks D25's guarantee that a
  group behaves as a machine of its own.
- **A stop for every pin whose far end is cut.** It lost: the 1991
  software latches all twelve pins in every llsr and cube swap (section
  6.1).
- **Resolution a dimension at a time as the one algorithm.** It lost to
  the per-chip loop, which meets the budget with no cached masks to
  invalidate (section 12.2).
- **Exact power-up tracking per latch.** It lost: a loaded bit per hidden
  latch changes nothing strict mode stops, since every ROUTE rests on the
  heart's inferences (section 6.16).
- **Ungated stages with the gate at the bus.** The stages carry the
  router output ungated; the bus ANDs `eject_stage[2]` with the current
  `deliver_p`; and a latch deliver saves the deliver-p it replaces in a
  field of its own, with a flag that makes the next forward read show
  that saved value instead. It fits every TMC sequence as the model
  does. It lost for simplicity alone: five fields where the model has
  three, a relation between the flag and the saved value that a
  snapshot must check, and a bus that reads three fields, where the
  model's presentation falls out of the two-phase rule (section 6.12).
- **A stop narrowed to the reads the readings disagree on.** The model
  would keep, per stage, the deliver-p and cell addresses each bit
  passed, and stop a read whose bit saw them change. It lost: the list
  of what may change grows with each reading, the record costs state in
  every snapshot, and decision D7 treats a data gap as a labelled
  inference rather than a stop (section 6.12).
- **Stages clocked by every instruction, or by LOADA.** It lost: the
  1991 send keeps one delay across RUG cycles and LLS runs between its
  llsrs, which would shift the stages under either clock, and a LOADA
  that moved the stages would make every LOADA a router action, which
  stops fusion (section 6.12; the entry on LOADA and STORE above).
- **Stages before the combiner.** It lost: the function-box tester
  expects the combined value in the buffer word of the ROUTE right
  after its write, and the message-parity tester checks heart-out bit by
  bit, so neither path can pass through extra stages (section 6.12).
- **A parity check of the second latch XOR the checking ROUTE's bits.**
  It lost: under it every 1991 send raises the message-parity error from
  its second petit cycle on, and it leaves the 1991 microcode's account
  of the Boxer's false error without a cause (section 6.13).
- **Injection one ROUTE later, or only from cycle 0,** which would leave
  heart-out 0 at the check of cycle 24 and let the XOR check pass. It
  lost: the Boxer note's false error needs a bit there, and the grant
  tester and the 1991 schedule fit the grant of section 6.6. Injection
  only after a latch empty-p is ruled out by the injector tester
  (section 6.13).

The router's traffic on the packed engine had four other forms beside
the one pass for bundles that latch (section 12.1; `design-array.md`
§6.12), from the cheapest:

- **Only the resolution, a dimension at a time,** over the chips' packed
  lanes. It lost as a first step: the resolution is about 4 µs of a 25
  to 38 µs latching bundle at 8,192 processors (host measurements §8,
  scaled), and it stays held in reserve (section 12.3).
- **A cache of the wire outputs,** computed in each ROUTE's receive for
  the next state. It lost: each chip's wire output is read once per
  llsr, so the cache moves the work into the ROUTE, adds derived state
  to the schema and its snapshots, and saves only the value hook's
  per-call checks, which a range form of the hook would also save.
- **A packed cube bus:** the sends by WDS, a range form of the router's
  value hook for WDS 19, the resolution a dimension at a time and the
  latch by WDR, each over packed chip lanes, a fast path with its own
  off switch whose reference is the per-chip cube bus. It would take
  the cube bus toward a few microseconds. On the one pass the cube bus
  is 95% of a latching bundle: 9.05 µs of a NEWS STORE and 19.1 µs of a
  send under WDS 19 at 8,192 processors, of which the chips' send takes
  5.75 µs, the wire outputs 5.0 µs (`forward_wires()` 3.55 µs), the
  latch 3.69 µs, the resolution 3.21 µs and the cube pins' driver check
  1.34 µs; at 65,536 the one pass of those bundles costs 87 to 171 µs
  (host measurements §29). At those costs the cube bus is about a
  fifth of X5's, B's and Y's replays at 8,192 processors after the one
  pass and about an eighth of F's
  (estimate: the benchmarks' costs times the sessions' latching
  bundles), so it could save up to 15 to 19% of the first three, and
  more at 65,536. It is deferred, not rejected: it is a second
  definition of every WDS and WDR case, of the stops and of the
  undriven, cut and conflicting pins, with a range form of the router's
  value hook and its own differential suite. The switch decode of the
  ROUTE cost item comes first, since it cuts `forward_wires()`'s part
  without a second definition; a profile after it decides the packed
  cube bus.
- **A ROUTE on the one pass, or a bit-sliced router.** A ROUTE's chips
  drive the lanes with the router's values and the router's receive
  reads them resolved, so the one pass could take a ROUTE only with a
  packed second definition of its chip side and a router that reads
  the stored half of the buffer word through an accessor of its own;
  that saves the frame, about a fifth of a ROUTE, which a per-range
  resolution of the step bus by bus also cuts without a second
  definition. The rest
  of a ROUTE is the router's advance, which only a bit-sliced router
  across chips, every stage of sections 6.6 to 6.14 defined a second
  time, would take off the per-chip loop. It lost for its cost: the
  refactors of the reference that the ROUTE cost item lists come first,
  and the model a bit-sliced router would duplicate rests on
  inferences, each of whose revisions it would make twice.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| the backward parity codes follow the 1991 code, not the testers | medium | backward parity differs for software that checks backward with message-present set; no 1991 routine does | none within the model; section 6.13 names what would settle it |
| deliver-p acts on the ejector elsewhere than at the last stage's input | low | software that latches cell addresses, writes register 15, 16 or 28, or latches deliver with another value while a bit it keeps is in the stages gets other bits; no TMC routine does | none within the model: `router-eject` in a run's record names every forward read that rests on the reading, but strict mode gains nothing from it, since every ROUTE and router read already records `power-up-zero` and the heart's inferences and strict mode stops at the first; section 16.3, question 1, names what would settle it |
| the route bus needs time after a ROUTE that the model does not count | low | a LOADA too soon after a ROUTE reads zeros on the hardware where the model delivers, as a comment in SPRINT's phase 4 reports for software that leaves out a register computation | none within the model, which gives the router no modeled time; SPRINT as shipped keeps the computation (section 6.12; research survey §49) |
| the ejector's stage count or clocking is wrong for some chip | low | every delivered value shifted, or receives across RUG cycles off by a bit | the ejector tester and its three-ROUTE complement; the send oracle on a Beta and a Boxer machine (sections 11.3, 11.5) |
| CUBE<3> acts on the router, or codes 12 to 15 differ from 4 to 7 | low | parity differs for software that routes after a STORE with CUBE 10 to 15, or for SPRINT's overwrite send if 8 or 9 does more than 0 or 1; no ROUTE of the 6.1.04 image follows 10 to 15 within six words of its STORE in its routine, but a host-issued ROUTE can follow any STORE | `router-parity-cube3` names every ROUTE and wire read that rests on the reading, and strict mode stops there; section 6.13 names what would settle it |
| the parity check also XORs the checking ROUTE's bits, and the router injects nothing at cycle 63 | low | parity errors differ for software that checks with heart-out set and the second latch clear; the 1991 send passes either way | the parity unit test that fails the XOR reading; the send oracle (sections 6.13, 11.2) |
| combiner fold timing off by a ROUTE | medium | wrong combined values | function-box tester; send oracle |
| the chips latch the folds and the boxes go on comparing | low | register 2 read after a match whose messages differ after it shows other boxes; sends and gets behave alike | none in the 1991 software; the unit test of section 11.2 pins the model's reading |
| latch deliver also loads empty-p | low | messages that wait in a buffer lose the bits that enter after cycle 44 | the send oracle's buffered-message case, which fails that reading by construction (section 11.5) |
| the backward exit mapping uses inject-p or an earlier empty-p | medium | gets deliver to the wrong processors | get oracle |
| backward wire 11 carries another bit than the one the sender's next ROUTE enters, outside the llsr whose STORE changes the select | low | replies crossing dimension 11 from a buffer arrive shifted on 4,096-chip machines | the unit test of an even and an odd sender; the get oracle at 65,536 processors |
| a backward case the switch test does not exercise (entry from RBI, buffer write) | medium | wrong get replies | the buffer-loop unit tests under TMC's two schedules; backward router tester; get oracle |
| an undriven pin reads other than 0 | low | bits enter the bottom rows of the absent dimensions' columns on machines below 4,096 chips, wires marked bad included (section 6.1) | the send oracle at 8,192 processors |
| post-load is wrong for some cycle | low | NEWS or swaps wrong | NEWS loop pinned test |
| cold boot raises a router error that traps | low | boot fails | worked example; the replay checks the error register |
| the llsr's four serial bundles dominate sends at 65,536 processors | high | about 1.4 ms per llsr and 115 ms per forward petit cycle on one thread (`router-llsr`, section 12.2), most of it the step's frame and the router's advance | the one pass takes the LOADA, about 10% of the llsr (measured, host measurements §25), and the LOADB and the STORE beside their cube bus, 14 to 15% of what remains (measured, host measurements §29); the ROUTE cost item's refactors and the per-range resolution of the step bus by bus (`TODO.md`) cut the ROUTE |
| latching bundles on the serial path at 64K | medium | slow NEWS and sends | the one pass with the cube bus (section 12.1); budgets; the two reserved fast paths; the packed cube bus of section 15, which a profile after the ROUTE cost item's switch decode decides |

### 16.2 Readings of the sources

| Inference | Statement | Evidence |
|---|---|---|
| `cube-cntl-pins` | CUBE-CNTL's signals reach SendR and LatchR | names; design §7 |
| `cube-pin-undriven` | an undriven pin reads 0 | none; the least surprising value; load-bearing, since the bottom rows of the absent dimensions' columns merge Cube-In even where the wire is marked bad (section 6.1) |
| `cube-group-cut` | a wire to another group or to an unclocked section carries nothing | the DIM PAL, presumably, for groups; D25 |
| `cube-transfer-post-load` | transfers see the cycle's loads | BETA pp. 24-25; the NEWS loop |
| `cube-out-register` | register 26 shows the wire output under WDS 19 | the heart switch tests read it under WDS 19 |
| `request-write` | a STORE to flag 6 loads REQUEST from R in every processor, whatever COND | BETA p. 5 (the strobe); the 1991 llsr macro and send set-up, whose flag-6 writes run under COND 0 |
| `router-transfers` | LOADA loads RBI from RBP, latches the exit bits into heart-out and copies the parity latches; STORE loads RBI and the parity command | the heart tester's flush and hold-merge sequences and their comments; its switch lists for heart-out; the function-box tester's comment; the message-parity tester (research survey §40.1, finding 11) |
| `router-heart-decision` | the decision rule; strong | research survey §40, finding 1; §40.1, findings 11 and 12 |
| `router-heart-path` | the forward data path of section 6.8 | 1,536 recorded values, nine variants failing; research survey §40, finding 2; §40.1, finding 11 |
| `router-heart-backward` | the backward data path of section 6.9: its core, the fan-out, the exit mapping, the router output as the bits leaving column 0 in the ROUTE, wire 11 carrying the bit the next ROUTE's entry takes, and every column shifting whatever the last cycle field | 1,584 recorded values for its core; the trace table, BWD-INIT and BWD-ROUTE for the rest (research survey §40.1, finding 14); for the output's timing, the buffer words of TMC's backward router tester and of the 1991 get (BWD-LLSR, DO-PETIT-CYCLE), and for it and wire 11's RBP the full system's gets at 8,192 and 65,536 processors (research survey §59); none for wire 11 under a select or in the llsr whose STORE changes it, or for the columns shifting after a cycle field under which a forward ROUTE holds |
| `router-grant` | row assignment, flag-6 value, REQUEST unchanged in ROUTE | grant tester, whose read of REQUEST after its ROUTE expects the written value; router microcode |
| `router-snarf` | the checks' accumulation and the bits they read; latch empty-p's formula; latch deliver leaving empty-p; what latch message-present loads | the snarfifier tester's expected values; the 1991 schedule (section 6.10) |
| `router-combine` | fold order and timing; the boxes stopping at the match; folds derived from them; the combiner latches holding while `matched` is clear and across a write that changes the classes; a class of one leaving them alone | manual §7.2; testers; for the boxes stopping, simplicity alone (section 6.11); for the latches holding, none, and no register shows them: only a combination reads them, and only a match, which resets them, sets `matched` |
| `router-eject` | three ROUTE-clocked stages after the combiner, shifted in both directions; deliver-p gating the last stage's input; a latch deliver loading that stage with the deliver-p it replaces; the bus the OR of the last stage by cell address | manual §7.2; the 1991 send's and SPRINT's receive schedules, which put a bit on the bus five llsrs after it leaves the heart; TMC's comment on latch deliver; ejector and function-box testers; for the gate's place and the backward shift, simplicity alone (section 6.12) |
| `router-parity` | parity units, latches, commands, coverage, mask; the check reading the second latch alone | BETA p. 21; testers; router microcode; for the check, the 1991 check position, the Boxer note and the message-parity tester's pump (section 6.13) |
| `router-parity-boxer` | every kind checks in ROUTE | the router microcode's erratum note |
| `router-parity-cube3` | the parity command is CUBE<2:0>; CUBE<3> does nothing to the router | TMC's eight-entry table; SPRINT's overwrite send, whose STOREs before its ROUTEs carry CUBE 8 and 9 with CUBE<3> as SPRINT's post-add bit, and whose check needs 9 to act as 1 (section 6.13; research survey §51) |
| `router-buffer-write` | ROUTE writes the router output; no RBO or EMPTYP | simplicity alone; nothing observed separates it from BETA's RBO (section 6.14) |
| `router-message-present` | the global term is the OR of `fwd_msgp`, in either direction | BETA p. 9, which names no direction; none for the backward ROUTE taking `fwd_msgp` over `bwd_msgp` |
| `route-memory-check` | the stored check bit 0 against the parity of the resolved lanes | BETA p. 21 |

### 16.3 Open questions

1. *Where does deliver-p act on the ejector's stages, and does a
   backward ROUTE move them?* The stage count, their place after the
   combiner, their clocking by ROUTE and the old deliver-p a latch
   deliver presents rest on TMC's send schedules and testers (section
   6.12; research survey §49). Recommended: the gate at the input of the
   last stage, a latch deliver loading that stage with deliver-p, and
   every ROUTE shifting the stages, as section 6.12 has them, for
   simplicity. The evidence bounds the gate to the input of `eject_stage[1]`,
   that of `eject_stage[2]` or the bus, and no TMC sequence tells these apart:
   each changes deliver-p and the cell addresses only while no bit it
   keeps is in the stages, and keeps nothing it reads in the llsrs after
   the router turns forward. What would settle it: a schematic of the
   ejector, a TMC routine that latches deliver once or writes register
   15, 16 or 28 while it receives, or a record of the chips' route bus
   around such a write.
2. *Does latch deliver also load empty-p?* Recommended: no (section
   6.10). The send oracle's buffered-message case tests it (section
   11.5).
3. *Do the match boxes stop comparing at the match?* Recommended: yes,
   for simplicity (section 6.11). No 1991 routine tells it from folds
   latched beside boxes that go on comparing, since a get's requests for
   one address carry the same bits; a read of register 2 after a match
   whose messages differ after it would.
4. *Which empty-p and inject-p does the backward exit mapping use?*
   Recommended: the replayed empty-p, every injector row enabled. The get
   oracle tests it; TMC's trace checkers in `simulate-trace` are a lead
   (research survey §40.1).
5. *What does the selection table describe?* Recommended: a research
   item reading it against the cell's multiplexers; the recorded lists
   already settle the data paths.
6. *What does `xor` do?* Recommended: nothing in the model; in the 1991
   schedule it names the dimension whose window the cycle opens or
   closes, and no recorded output separates the two readings.
7. *Does register 2's code cut wires?* Recommended: keep the group cut
   until a drawing of the DIM PAL appears.
8. *Does ROUTE change REQUEST?* Recommended: no. BETA says route
   operations may load it [BETA p. 15]; the grant tester writes REQUEST,
   routes, and by default reads REQUEST back expecting the value it
   wrote (`grant-tester.lisp`; research survey §49), which settles it
   for the ROUTEs the tester issues. A ROUTE with fields the tester
   never uses could still load it; no 1991 routine reads REQUEST after
   such a ROUTE.
9. *Does the parity check read the second latch alone, and what does
   cycle 63's remark mean?* Recommended: the second latch alone, as
   section 6.13 has it. The 1991 check position, the Boxer note and the
   message-parity tester's pump fit it, and the other reading fails
   every 1991 send from its second petit cycle on (research survey §48,
   finding 6; §49). The reading rests on the router entering the send
   flag in a granted row at cycle 63, as section 6.6's grant gives it;
   a grant one ROUTE later, or injection only from cycle 0, would make
   both readings pass the 1991 send but leave the Boxer note
   unexplained. TMC's label of the cycle-63 llsr, which sends the send
   flag "(router sends parity)" (`router-uc.lisp`, phase 1), is not
   explained by any reading. What would settle it: a schematic of the
   parity checker, a record of the chips' behavior, or a TMC routine
   that checks with a 1 in heart-out and a 0 in the second latch.

### 16.4 Decisions on readings the sources leave open

Four questions the sources leave open are decided as product choices,
and no test within the model can settle any of them (sections 6.12,
6.13):

| Decision | Rationale | What would settle the alternative |
|---|---|---|
| Backward, the message-parity codes act as TMC's testers use them, not as the 1991 backward microcode issues them | the testers ran as diagnostics against chips, and the backward router tester uses the codes as the message-parity tester predicts | a record of the chips' behavior or a source naming the codes' backward use; no 1991 routine runs a backward check with a message-present bit set |
| The Boxer's parity-check erratum is not reproduced: every kind checks in ROUTE, and `router-parity-boxer` is recorded in every Boxer ROUTE that checks | the same error from the same second latch and mask, a bundle apart, for software that cancels the enable as the 1991 software does; reproducing it would make LOADA, LOADB and STORE router readers on a Boxer machine and stop fusion there; the note's account of the false error still serves as evidence for the second-latch check | software that enables the check without the 1991 guards, run on a Boxer; the model does not implement the erratum |
| The ejector's open points take the simplest reading that meets every TMC sequence, and no forward read of the route bus stops: deliver-p gates the input of the last stage, a latch deliver loads that stage with deliver-p, every ROUTE shifts the stages, and every forward read records `router-eject` | one mechanism gives the gating and the presentation, with no saved deliver-p, flag or relation; a stop narrowed to the reads the readings disagree on would keep per-stage history whose list grows with each reading; decision D7 makes a data gap a labelled inference, which strict mode turns into a stop | a schematic of the ejector, or a routine that changes deliver-p or a cell address while it receives (section 6.12; question 1) |
| The parity command is CUBE<2:0> for every CUBE field, 8 to 15 acting as 0 to 7, and `router-parity-cube3` is recorded wherever a result rests on CUBE<3> being ignored | one rule with no enumerated case; the evidence (TMC's eight-entry table, SPRINT's overwrite send) speaks for 8 and 9, and the same decode is the simplest reading for 10 to 15; decision D7 makes the gap a labelled inference, which strict mode turns into a stop. Rejected: decode 8 to 11 as 0 to 3, the values `store-to-TA` can make, and keep 12 to 15 as `part-unmodeled`, which keeps a stop no scanned routine reaches and an enumerated special case | a schematic of the router's parity decode, or a record of the chips routing under CUBE 8 to 15 (section 6.13) |

## 17. References

- BETA: Thinking Machines, "CM-2 chip specification", revision 139,
  1987-01-19, pp. 4-5, 7-9, 15-17, 21, 23-25.
- CMIS: as the manual's references give it, p. 42.
- SEQSCH: the sequencer schematics, sheets 6 (register 2's latch) and
  34 (the DIM PAL), as the manual's references give them.
- P235: US Patent 4,984,235, cols. 12-19; text kept at
  `historical/scratch/2026-10-21/settle-diag/router/us4984235-cols.txt`.
- RTR89: Brewster Kahle, Bradley C. Kuszmaul and W. Daniel Hillis, "The
  Connection Machine Message Router", draft, April 1989, pp. 9 and 13,
  as the manual's references give it (the CM-1 router).
- ARC61 tape 2 (`historical/archive/cmss61-zip/x-optional/`):
  `paris/hardware/router/f6102/router-uc.lisp`, `backward.lisp`,
  `router.lisp`, `sprint-router.lisp`, `router-fe.lisp`;
  `defs/beta/f6101/router-utils.sbin4`, `constant.lisp`;
  `diagnostics/router/component/f6101/*-tester.lisp`;
  `paris/hardware/mechanisms/f6101/cube-ops-uc.lisp`;
  `paris/hardware/common/f6101/common-ucode-interface.lisp`,
  `common-news-router.lisp`, `execute-nano-instr.lisp`;
  `paris/hardware/news-scan/f6100/news-uc.lisp`. The SHA-256 of each is
  in research survey §§40, 40.1, 48 and 49; §49 also reads, and gives
  the SHA-256 of, the eighteen compiled files of
  `diagnostics/router/beta/f6102/`: test generators, a message-level
  tracing simulator, trace checkers and router-state tests (among them
  `nrt-ejectors.sbin4`, `simulate-trace.sbin4` and
  `extended-tests.sbin4`), which hold no gate-level model and give no
  bit-level timing.
- The cold-boot table, `historical/fixtures/coldboot-macros-6104.txt`,
  entries 16 to 64; its SHA-256 is in research survey §22.
- Manual §§4.3, 7.1-7.4, 16.4, 22; companion §3.11; research survey
  §§16, 22, 34, 36, 40, 40.1, 48, 49; host measurements §§6, 8.

# SPRINT part design

Every node of a CM-2, 32 processors on two processor chips, has one
SPRINT chip between its memory and an optional Weitek floating-point
unit, a WTL3132 or a WTL3164 (manual §6.3). SPRINT turns fieldwise data
into 32-bit words for the FPU through its transposers, moves
untransposed words through its bypass register, forms per-node memory
addresses for indirect addressing, and reports memory, bounds and
floating-point errors. Paris meets it before any floating point: 32-bit
constants and the default processor read go through it, and cold boot
probes its revision and the FPU type through it. This document specifies
the array part `sprint`, which models every node's SPRINT chip and FPU
in the array's frame (`design-array.md` §7.2): SPRINT itself, its
transposers and the part's interfaces. [design-fpu.md](design-fpu.md)
specifies the two FPU models the part runs. The key idea is that a
node's SPRINT and FPU are one node-local machine: every SPRINT action
touches only its own node's memory word, registers and FPU; the float
bus and the FPU's status lines are internal to the part; and the FPU's
pipeline runs on the section's clock and is settled lazily, so the part
does nothing in the bundles it does not act in.

Decisions every reader must know:

- **One part models SPRINT and its node's FPU.** The float bus and the
  status lines run between two chips of one node, so they are internal
  to the part, and the FPU fields of the bundle belong to SPRINT
  (sections 3.1, 7.3). The FPU models are `design-fpu.md`'s; the part
  calls them through one interface (section 6.9).
- **Every SPRINT action is node-local.** The transposer cube swap moves
  data between nodes through the processor chips' cube wires, not
  through SPRINT (manual §6.2).
- **SPRINT reads INSTR.** Its operations take their controls from
  INSTR<15:0>, the bits the processor chips read (section 6.1).
- **Two phases inside the part.** Reads see the state before the step
  and writes set the state after it. Only an operation that writes one
  storage element twice, and encodings no source defines, stop at decode
  (section 6.1).
- **SPRINT's stores carry the chips' check bits, and its loads are
  checked.** The array derives SPRINT's check lanes as the ECC of its
  data lanes (inference `sprint-check-bits`; section 6.7).
- **Errors as detected, the global one cycle late.** SPRINT's error
  joins the error line in the detecting bundle through the array's part
  error code; its global follows the sticky VP and floating-point bits in
  SOP and ISOP words, one cycle later than a STORE's (section 6.7).
- **Marks are narrowed by SPRINT's armed state and one array fact,**
  whether the lanes may fail a check (section 6.11).
- **Control is per section, data per node.** SPRINT's adjacent-word
  facts, its addresses in flight and the FPU's latches and work in
  flight are kept once per 1,024-processor block; registers, devices and
  FPU data are per node (section 3.1; `design-fpu.md` §3.1).
- **The part keeps time by the section's clock.** Work in flight is
  applied when the part next acts, by the per-cycle rules an eager model
  applies every cycle (section 6.8).
- **Machine identity is configuration.** Cold boot's probes answer from
  the configured variant through the modeled hardware (sections 5.1,
  6.12).
- **A cold-boot subset stands alone,** with the full model's state and
  formats (section 1.5).

## 1. Context

### 1.1 The problem

The array models the processor chips and their memory and gives every
other array-side part a frame: one step per bundle, buses resolved in
one place, declared actions, two phases (`design-array.md` §§3.1, 6.1,
7.2). Without a SPRINT part, a bundle that issues a SPRINT operation
stops as `part-unmodeled`. Three users need the part:

- **Cold boot.** `coldboot-paris` resets and configures SPRINT, probes
  its revision and the FPU type, sets its error mode and sets it up for
  the router (manual §16.4, steps 6 to 8). Plan gate G2b needs cold boot
  to complete on the first target machine, which has no FPUs, and to
  report the SPRINT revision and the FPU probe's answer.
- **Ordinary Paris.** A 32-bit constant and the default processor read
  go through SPRINT's bypass register and transposers
  (`tests/test_paris_smoke.c`; research survey §34).
- **Floating point.** Paris's floating-point operations, CMIS and the
  slicewise model run on the FPUs through SPRINT; on a 65,536-processor
  machine one FPU instruction is 2,048 operations, one per node (manual
  §§6.3, 6.5).

The sources are uneven. SPRINT's encodings, registers and devices come
from TMC's 1991 definitions, microcode and diagnostics, and from TMC's
1987 user's manual for SPRINT and the WTL3132 [VAS87], which predates
the shipped chips (manual §6.2). The design models what the sources give
and stops or labels what they do not. Research survey §44 holds the
evidence behind each reading; this document keeps the rules, their
citations and the inference entries.

### 1.2 Where it sits

The part is one of the array side's parts (design §3, decision D22). It
reads the bundle through its decode hook, drives and reads the memory
lanes through the step, raises errors and records inferences through
the step's funnels, and keeps its own state, declared in the state
schema (`design-state-schema.md`, decision D27). Each node's FPU runs
inside the part, through the models of `design-fpu.md`, which the part
calls in its receive and in settling (section 6.9).

| Design reference | What this document settles |
|---|---|
| design §4.2 | narrowing the error mark with SPRINT's state (section 6.11) |
| design §5.1, §5.2 | SPRINT's node words and per-node addresses through the row accessor (sections 6.3, 6.5) |
| design §6 | the SPRINT model and the part that carries the FPU models (sections 6.1 to 6.9; the models are `design-fpu.md`'s) |
| `design-array.md` §7.2 | the part's hooks and declarations, which that document defines for every part (section 7.2) |
| `design-snapshot.md` §5.4 | the part's saved form, which rides in the array's section through the part interface (sections 5.5, 7.1) |
| manual §22, questions 16 and 20 | the no-FPU probe answer and the source of SPRINT's check bits, as labelled readings (section 16.3) |
| `design-router.md` | the interface the router's SPRINT routines meet this part through (section 7.9) |

### 1.3 Terms

- **Node:** processor chips 2n and 2n + 1, their memory, SPRINT chip n
  and FPU n. A node's **word** at row a is bits 32n to 32n + 31 of the
  row, the even chip's 16 data bits in bits 15:0 (`design-array.md`
  §5.5).
- **Memory bus (MB)** and **float bus (FB):** SPRINT's two 32-bit data
  buses, to the node's memory and to its FPU. **Status lines:** the
  FPU's status outputs into SPRINT (manual §6.2).
- **Device:** what an MB or FB transfer reads or writes: the sink, the
  bypass register, the status transposer, transposers A to D, or the
  condition register. **Pointer:** a transposer's 5-bit row index;
  **pointer control:** nop, post-add or post-clear.
- **Row write, column read:** a transposer write fills row p, p its
  pointer, with the bus word; a read returns column p, bit r of the bus
  from bit p of row r (section 6.3).
- **MB write** and **MB read:** a transfer into SPRINT from the memory
  bus, and out of SPRINT onto it, as the encodings name them. **FB
  read** drives the float bus; **FB write** latches it.
- **Companion:** transposer C for A and A for C, D for B and B for D.
- **Static** and **dynamic** instruction: the FPU's 9-bit function and
  24-bit register and transfer parts (manual §6.3).
- **Section clock:** the number of bundles that have clocked a section
  (`design-array.md` §5.6).
- **Armed:** a condition whose error SPRINT's configuration enables.

### 1.4 What it builds on

- The array's frame: decode, issue, rows, drive, receive, commit and
  discard hooks; action declarations, from which the marks are derived;
  the raise, error and record funnels; the lane rule (`design-array.md`
  §§6.1, 7.2, 7.3).
- The write funnel and the deviation store, which keep check bits and
  make clean memory free, and the row accessor and board wiring through
  which per-node addresses reach memory (`design-array.md` §5.5;
  `design-sequencer.md` §6.7).
- The sense pipelines and the error latency of 3 (`design-array.md`
  §§5.6, 6.10).
- The state schema and its generator (`design-state-schema.md`), and
  the array's part interface, through which a part's schema state
  enters snapshots (`design-snapshot.md` §5.4).
- The FPU models and their interface (`design-fpu.md` §7.1).
- The fast-path registry with its off switches (`src/core/fastpath.c`)
  and the inference registry (`src/core/inference.c`).

### 1.5 Scope

The document specifies the full part: SPRINT version 1 (three
transposers) and version 2 (four), indirect addressing, the narrowed
marks, sharding and the transfer fast paths, and the part's side of the
WTL3132 and WTL3164 models, which `design-fpu.md` specifies.

**The cold-boot subset** is what cold boot and the Paris smoke test
need, and is closed on its own: SOP, LBL, LBH and SPRINT-RUG with every
device, address formation and the RAS/CAS pipeline (sections 6.3 to
6.5), the float bus and status lines of a node without an FPU (section
6.6), check bits, errors and outputs (section 6.7), the section clock
(section 6.8) and the state schema (section 5.5). A build of the
subset:

- stops an ISOP at decode as `part-unmodeled`, naming `isop`, and has no
  rows hook;
- has no FPU model and refuses a configuration with FPUs when the part
  is created, with `CM2_ERR_UNSUPPORTED`, so no run reaches an FPU field
  it cannot model. The machine then installs SPRINT unmodeled
  (`design-array.md` §7.2), so a machine with FPUs still resets, loads
  its microcode layout and runs to its first bundle that uses SPRINT or
  an FPU field, which stops naming `sprint`;
- keeps the full model's canonical state, so a snapshot it saves
  restores into a full build;
- keeps the late global, the part error code and the issue hook. On a
  machine without FPUs they carry only zeros in cold boot, but deferring
  them would need a receive-time stop and a second shape of the array's
  output element; keeping them costs three small functions and keeps one
  format (section 7.2).

A static walk of the 6.1.04 image, following fall-through, branch and
call targets from the first word of each routine cold boot issues
(manual Appendix E) and of the two Paris routines, reaches 1,086 words
from 79 starting points, and meets no edge it cannot follow. None is an
ISOP, none takes its next address from the dispatch or counter register,
and none of the 178 literal SOPs among them stops at decode on a
version-2 SPRINT. On version 1, two do, both in `MB-WRITE-TD`, for
naming transposer D, and cold boot issues that routine only on a
four-transposer SPRINT (manual §16.4); none of the 178 writes
transposer B from the float bus, so none meets the `sprint-companion-d`
stop of section 6.1, which stops 172 literal SOPs elsewhere in the image
on version 1 (host measurements §§9, 9.1, 9.2; research survey §44,
findings 15 and 19). The walk starts from every
routine Appendix E lists, so it cannot see that choice, nor anything
else decided at run time: the 14 reached SPRINT words whose INSTR comes
from the Y bus, two of them SPRINT-RUG words whose register and
direction the caller supplies; register values; trap handlers; and
routines cold boot calls that Appendix E does not list. The G2b run
checks those, since every stop names the action and the field.

**Not in scope.** The FPU models (`design-fpu.md`); the processor chips,
memory and the matrix board (`design-array.md`); the router and cube
wires (`design-router.md`), though section 7.9 states what the router's
SPRINT routines need from this part; the cost model, which reads no
array data (design §4.2); the SunOS layer's SPARC FPU, a different
device (design §10.4).

## 2. Requirements

### 2.1 Functional

- **F1. SPRINT's operations.** Execute SOP, ISOP, SPRINT-RUG, LBL and
  LBH as the 1991 definitions encode them, on every device, with pointer
  controls, conditional float-bus transfers and status capture (manual
  §6.2).
- **F2. Registers.** Model the ten registers SPRINT-RUG reaches, with
  their widths, write masks and read-only fields, for both versions.
- **F3. Memory transfers.** Drive and read the node's word through the
  array's memory lanes, under the lane rule, with check bits on stores
  and checking and correction on loads.
- **F4. Indirect addressing.** Form each node's address from an offset,
  the base, bound and scratch registers and the condition bit, and reach
  memory through the row accessor and the board wiring (manual §6.4).
- **F5. Errors and global.** Latch single-bit, double-bit, bounds and
  floating-point errors in the status register; report each detection on
  the error output under the configuration's enables, and drive the
  global output from the latched bounds and floating-point bits.
- **F6. FPUs.** Run each node's FPU through the model of its configured
  type (`design-fpu.md`): carry the FPU fields, the float bus and the
  status lines between SPRINT and the model, and keep the model's
  control and node state in the part's state.
- **F7. Cold boot.** Answer the revision probe with the configured
  version and the FPU probe with the configured FPU type, through the
  modeled hardware, with no special case.
- **F8. Machine identity.** Take the SPRINT version and the FPU type
  from the configuration; refuse a snapshot or test of another variant.
- **F9. Gaps.** Stop with `part-unmodeled`, naming the action or field,
  on every encoding or state whose meaning no source gives, or that the
  model does not implement, when no 1991 software path needs it; give
  every other gap a labelled rule, recorded in the inference registry
  where a result depends on it.

### 2.2 Non-functional

- **N1. Bit-exactness.** Every engine pair the part takes part in
  matches bit for bit at every observable boundary, modeled time and the
  inference record included: the reference and the fast paths, the
  serial and the sharded paths, eager and lazy settling (design §12).
- **N2. Off switches.** Every fast path is registered with an off switch,
  and the suite runs with fast paths toggled.
- **N3. Performance.** The part's own host work for a single-precision
  Paris add, subtract or multiply at VP ratio 1, the FPU model's work
  included, is at most the operation's modeled time, on 8,192 processors
  with one thread and on 65,536 processors with the array's default
  shard count. The array's frame has its own budgets (`design-array.md`
  §12.3). Section 12 estimates that N3 is likely missed in the densest
  routine shape and names the kernels to tune.
- **N4. Memory.** The part's memory, state and caches together, the FPU
  models' included, is at most 2 KiB per node, 4 MiB on 65,536
  processors, charged to the machine's budget at creation (section 5.5).
- **N5. Safety.** No guest action, microcode word or snapshot causes host
  undefined behavior, a crash, or an access outside memory the emulator
  owns (section 10).
- **N6. Portability.** The part's reference paths are portable C17, and
  its vector kernels sit behind the platform layer (section 13).

### 2.3 Non-goals

- **Documented chip bugs.** TMC's software works around several SPRINT
  and FPU bugs: status reads after an MB write on early chips, indirect
  offsets read twice, the even/odd control, and an extra NOP before load
  pipes on WTL3132 revision A [ARC61 tape 2, cm-optional
  `cmis/uc/f6101/mi-ia.lisp`,
  `paris/hardware/sprint/f6100/basic-ecc-and-errors.lisp`,
  `cmis/uc/f6101/mi-fpu-pipes.lisp`; VAS87 pp. 22, 29]. The model is the
  chip the workarounds aim at. The WTL3132 boards' stall timing, which
  TMC also calls a bug, is the exception: the shipped microcode depends
  on it, so the FPU model implements it as the labelled rule
  `wtl3132-stall` (`design-fpu.md` §6.1).
- **Parametric and functional test modes.** Configuration bits 9 and 10
  have no described behavior outside TMC's diagnostics; a write that
  sets one stops (section 6.4).
- **The AMD29326.** Cold boot clears a flag for a third FPU type that no
  other source names (manual §6.3); there is no such configuration.
- **Mixed FPU populations.** Design §9.4 reserves the syntax; every node
  has the same FPU type.
- **Timing of SPRINT words.** Cycle lengths belong to the cost model
  (`design-timing.md`); the part changes no modeled time.

## 3. Design overview

### 3.1 The core idea

The part models up to 2,048 node machines, one per 32 processors, each a
SPRINT chip and, by configuration, a WTL3132, a WTL3164 or no FPU. Five
ideas shape it.

1. **A node's SPRINT acts only on its node.** Its memory transfers move
   its own node's word, its float bus and status lines reach only its
   own FPU, and its error and global pins report its own state (manual
   §6.2). Every action the part declares is node-local, so the array's
   parallel path runs it shard by shard, and a read beyond the range
   fails loudly (`design-array.md` §7.2).
2. **Control is per section, data per node.** Every SPRINT and FPU of a
   section sees the same fields in the same cycles, so what follows from
   fields and time alone is the same in every node of the section:
   SPRINT's record of its last word, its addresses in flight and when
   they land, and the FPU's latches, mode and work in flight
   (`design-fpu.md` §3.1). The part keeps that *control state* once per
   block, computes it in a receive from the decoded fields, the section
   clock and the previous control alone, never from node data, and
   writes it into every block of the range, so every block holds equal
   control by construction (invariant I4).
3. **Time is the section clock, and work in flight waits for the part's
   next action.** Every piece of work in flight carries the section
   clock at whose end it takes effect. When the part acts at clock c, it
   first *settles*: it applies all the work due before c, in clock
   order, by the per-cycle rules an eager model applies every cycle. A
   bundle the part does not act in changes no part state, so the part is
   idle for quiescence and idle skipping (invariant I5).
4. **The FPU models stand behind one interface.** The receive hands the
   node's FPU model the latched fields, the float-bus word and the
   section clock, and takes back loads as effects, results and stores in
   the fixed stages of its control state, and the status lines SPRINT
   captures (section 6.9). Each model's arithmetic, its labelled rules
   and its host fast path are `design-fpu.md`'s, so SPRINT's rules and
   the Weitek parts' rules change independently.
5. **The array's funnels carry every effect.** SPRINT drives the data
   lanes through its drive hook, declares its check lanes as their ECC,
   reads the lanes through the step, raises stops, its error and its
   global only through the step's funnels, and narrows its error at
   issue from per-block summaries of its armed state and one fact the
   array derives about the lanes (invariant I7).

### 3.2 Diagram

One node, and where each path leaves it:

```text
  memory: chip 2n and chip 2n+1, 16 data + 6 check bits each, at the
  cycle's row or, in an ISOP, at SPRINT's own row for the node
        |   data and check lanes, resolved by the array
        v
  +--------------------------------------------------------------+
  | SPRINT n                                                     |
  |  devices: sink . bypass . status transposer . TA TB TC [TD]  |
  |           . condition register                               |
  |  SPRINT-RUG registers 0-9 . RAS/CAS pipeline                 |
  |  ECC: check bits on stores, check and correct on loads       |
  |  status register --> error output, global output             |
  +--------------------------------------------------------------+
        |  float bus, 32 bits            ^  status lines:
        v                                |  FPEX, S0-S3, decoded
  +--------------------------------------------------------------+
  | FPU n: WTL3132, WTL3164 or none (design-fpu.md)              |
  |  registers . temporaries . flags . status registers          |
  +--------------------------------------------------------------+
```

The part in the array's step (`design-array.md` §6.1):

```text
  cm2_array_issue(bundle)
    decode   once per group of agreeing sections: the slot and one
             action declaring what the part can do (section 6.1)
    issue    once per clocked section: which declared errors stay
             (section 6.11)
  step(bundle), for each range of a clocked section where the part acts
    rows     ISOP only: each node's row, from its landed RAS/CAS
    drive    data lanes: SPRINT's word (the array derives the check lanes)
    receive  settle: control from the range's first block, work before c
             the SOP, ISOP, SPRINT-RUG, LBL or LBH into the effect buffer
             the FPU word, through the FPU model (section 6.9)
             status updates, error and late global
    commit   effects into node state; control into each block of the range
```

### 3.3 Data flow

Follow one product of TMC's multiply pass `TA*REGS->REGS`, which
computes R_k := TA[k] x R_k for k = 0 to 31 on a WTL3132 [ARC61 tape 2,
cm-optional `paris/hardware/fp/wtl3132/f6101/wtl3132-uc.lisp`]. Before
it, 32 SOPs have written 32 slices of the operand into transposer A's
rows through the memory lanes.

1. **Issue.** The word that issues element k carries an FPU dynamic
   instruction (fmac under the static multiply, Aadd = Badd = Cadd = k,
   fload) and an SOP that reads TA onto the float bus with post-add.
   Decode makes an action that declares no memory lane and the part
   error only if the word captures status. Issue finds no armed
   condition on clean memory, so the bundle carries no mark and runs
   ahead on the parallel path.
2. **Step at clock c.** Each range's receive settles: the results due
   before c are applied, among them the product of the element issued
   four words earlier, due at c − 1. The SOP reads column p of TA in
   each node onto the float bus, and the pointer advances by an effect.
   The FPU model forms instruction I_c, with the float-bus word as its
   fload data and R_k as its operand, captured into the operand bank
   the next control state makes live. Whether I_c executes depends on
   word c + 1 (`design-fpu.md` §6.1).
3. **Bundle c + 1**, the next dynamic, decides I_c: it executes. The
   fload's register write goes into the model's load list; the product,
   rounded by the reference or the fast path, takes the result stage due
   at c + 3, with its flags, which the status capture four words after
   element k sees (section 6.6).
4. **Store.** A later pass stores R_k with an fstore; SPRINT's FB write
   two words later latches the word into transposer C's row p, and 32
   SOPs then store TC's columns through the memory lanes, each with ECC
   check bits, so the processor chips read the products back clean.

### 3.4 Where the pieces live

```text
src/sprint/
  sprint.h            the part's types and its hooks for the array (7.1)
  sprint.c            the hooks; the owning file of the part's private
                      state and of its generated restore (5.5)
  sprint_alloc.c      the part's heap, the one source and sink of its
                      blocks, alone so a test can refuse a chosen block
  state.schema        the part's state schema, the FPU models' state
                      included (5.5)
  sprint_state_gen.inc, sprint_state_types_gen.h, sprint_state_gen.h,
  sprint_state_gen.c  generated from state.schema
  sprint_instr.c      SPRINT's INSTR layouts and the 1987 chart: the only
                      place their bit positions are written
  sprint_decode.c     decode: the slot, the action, decode-time stops
  sprint_xfer.c       SOP, SPRINT-RUG, LBL and LBH on node state; effects
  sprint_indirect.c   address formation, the RAS/CAS pipeline, ISOP rows
  sprint_status.c     load checks, the status register, outputs, arming
                      summaries, written bits
  sprint_fast.c       transfer fast paths: uniform pointers, column cache
src/fpu/              the FPU models (design-fpu.md §3.4)
tests/test_sprint_*.c                       unit, pinned, differential
tests/sprint/*.cm2t                         test programs
tests/fuzz/fuzz_sprint.c                    bundle and state fuzzer
research/sprint-fpu/                        the measurements of section 12
```

## 4. Invariants

Each invariant gives its statement, why it holds, what would break it
and how a test detects the break. The FPU models' own invariants are
`design-fpu.md` §4's.

**I1. Every SPRINT action is node-local.** An action of node n reads and
writes only node n's memory word at the row it uses, node n's SPRINT and
FPU state, and the control state of its range's blocks. *Holds:* the
hooks index node state by the nodes of their range and reach memory only
through the step for chips 2n and 2n + 1; an ISOP's per-node rows name
node n's own word; no slot field names another node. *Broken by:* an
operation modeled in SPRINT that moves data between nodes. *Checked:*
`array_step_read()` refuses a read outside the range in a node-local
cycle (`design-array.md` §7.2); the sharded suite splits every pair of
neighbouring nodes under ThreadSanitizer (section 11.4).

**I2. Two phases inside the part.** A drive reads only the state before
the step; a receive writes only the effect buffer, the FPU model's load
list, the next control state and the slots of stages and operand banks
the current control state leaves empty, apart from settling; commit
makes them current. An operation whose active transfers write one
storage element twice, or move one pointer two ways, stops at decode;
every other operation is defined by that order. *Holds:* drive hooks
take `const` state; the receive works on a view whose node state is
`const` and whose only writable parts are the effect buffer, the next
control state and the FPU's load list and free slots, so its writes go
to storage that only commit or the next control state makes live
(section 5.3), the FPU models'
writes included (`design-fpu.md` invariant I2); decode computes each
transfer's write set from the fields (section 6.1); settling applies
only work due in earlier cycles (I5). *Broken by:* a receive that writes
node state in place. *Checked:* a decode test walks all 65,536 INSTR
values under each SPRINT-OP against the write-set rule; unit tests of
every pair of devices an SOP can name; a test that stops a step after an
FPU decision and compares the state with the state before it.

**I3. Decode depends on fields and configuration only.** *Holds:*
`sprint_decode()` takes no state argument, and its tables are indexed by
field values, one entry for every value. *Broken by:* a declaration that
depends on a register, a pointer or the FPU's latched static. *Checked:*
the array's decode tests, and a test that decodes every SPRINT encoding
twice around a random state change.

**I4. Every block of a section holds the same control state,** after
every step, restore and reset. *Holds:* control changes only in a
receive, which computes it once per range from the range's first block,
the decoded cycle and the section clock, and in commit, which writes it
into every block of the range; the ranges of a section partition its
blocks, start equal and see equal inputs. No control value comes from
node data: SPRINT's facts come from its fields, the FPU's control from
instruction fields and the clock, and the WTL3164's timing settings
and code register bytes, which come from node data, are held uniform by
a stop (`design-fpu.md` invariant I1). The written bits of the FPU's
classes are FPU control too, since every FPU write covers its section
(`design-fpu.md` §5.2). *Broken by:* control derived from a node's data;
a write into one block only; an FPU written bit kept per block.
*Checked:* `sprint_check_control()` compares the blocks of each section
after every bundle in the sharded and differential suites; the saved
form holds one control element per section, whose writer sets every
block of it, so no snapshot can give two blocks of a section different
control.

**I5. Settling late equals settling every cycle.** After settling at
clock c, the part's state equals that of an eager model that applies
all work in the cycle it is due and acts in every bundle. *Holds:*
settling lands SPRINT's addresses by their clocks and runs the FPU
model's settle over the cycles since the part last acted, in clock
order (section 6.8); a skipped bundle carries no SPRINT operation and no
FPU field, and what the FPU does in such a cycle is a closed function of
its latches (`design-fpu.md` invariant I4). *Broken by:* a result whose
effect depends on the order in which settling visits nodes; a
skipped-cycle rule that reads a field the bundle did not carry.
*Checked:* with `sprint-lazy` off the part acts and settles in every
bundle, through a `settle_only` action that consumes no bundle field
(`design-array.md` §7.2), so the eager run records exactly what the
lazy run records, and the differential suite compares canonical states
and inference records after every bundle (section 11.4).

**I6. SPRINT's stores carry ECC check bits.** Every word SPRINT drives
onto the memory lanes carries, on each half's check lanes, the
processor chips' ECC check bits of that half, so a full SPRINT store
leaves zero deviation. *Holds:* the part supplies no check-lane value;
its action declares `ecc_check_lanes`, and the array's resolver defines
the check lanes as `ecc_check_bits()` of the resolved data lanes
(`design-array.md` §6.6). *Broken by:* a resolver that took the part's
check lanes from a hook. *Checked:* a test stores through SPRINT and
loads through the chips in ECC mode with no error and no deviation
stored.

**I7. A mark is never narrower than the truth:** SPRINT raises its error
only in a bundle marked `may_raise_error`. *Holds:* the error output
reports only the bundle's own detections (section 6.7); issue keeps the
part error when the section's committed arming summary arms a condition
whose detector can fire in the cycle, judged for a load check by the
array's own test of the lanes, or when the action or a queued bundle
writes the enables (section 6.11); the one function that writes the
configuration register recomputes the summaries. *Broken by:* a stale
summary; a load-check rule that lists the lanes' drivers itself.
*Checked:* the array's raise funnel refuses an unmarked part error,
always on; random streams store through parity-mode chips, inject
deviating words and toggle every enable (section 11.4).

**I8. Machine identity is checked, not assumed.** *Holds:* the version,
the FPU type, the node count and the section count are parameter fields
of the schema, which a restore compares with the machine's and refuses
with `CM2_ERR_MISMATCH` (decision D10). *Broken by:* a field that depends
on the variant without the parameter that names it. *Checked:* restore
tests across every pair of variants.

**I9. Every gap is a labelled rule, recorded where a result uses it.**
*Holds:* each rule is one function or one table entry, which records its
entry where it applies the rule (section 16.2; the FPU models' entries
are `design-fpu.md` §16.2's). *Broken by:* a default that silently stands
in for a source. *Checked:* a test per entry exercises it and expects
the record.

**I10. Guest values index host memory only through masks or checks.**
*Holds:* pointers are 5 bits, register numbers 4 bits with 10 to 15
stopping at decode, devices 3 bits; per-node rows pass
`memory_row_index()`; the FPU models index their state through masked
fields (section 10; `design-fpu.md` invariant I7). *Broken by:* an
unmasked offset used as an index. *Checked:* the bundle and state fuzzer
under AddressSanitizer and UndefinedBehaviorSanitizer (section 11.5).

**I11. A valid column cache holds the transpose of the stored rows** in
every node of its block. *Holds:* one function writes transposer rows
and clears the block's validity; one function fills the cache and alone
sets it. *Broken by:* a row written by another path. *Checked:* the
differential suite with `sprint-column-cache` on and off.

**I12. Written bits never claim more than the truth.** A block's written
bit for a class of SPRINT state is set only when the whole class has
been loaded in every node of the block since power-up. *Holds:* a load
sets the bit only when its extent covers the block, the array's
coverage rule (`design-array.md` §6.4); pointers that differ between a
block's nodes set nothing. The FPU has no per-node write enable, so an
FPU write fills its class in every node of its section, and the FPU's
bits are the section's, in its control state (invariant I4). *Broken
by:* a bit set by a load of some nodes. *Checked:* tests load a class
under differing pointers and expect the power-up record on a later
read; a sharded run from a restored state in which a section has
written some FPU classes and not others records `fpu-power-up-zero` at
the serial run's cycle (section 11.4).

## 5. Data model

### 5.1 Configuration and machine identity

The part's configuration is the machine's variant and the build's
models; decode reads nothing else (I3). The variant types are
`include/cm2/config.h`'s `cm2_sprint_t` (`CM2_SPRINT_VERSION_1`, three
transposers, `CM2_SPRINT_VERSION_2`, four) and `cm2_fpu_t`
(`CM2_FPU_NONE`, `CM2_FPU_WTL3132`, `CM2_FPU_WTL3164`).

```c
/* What the part is created with; constant for the machine's life. */
typedef struct sprint_config {
	cm2_sprint_t		version;	/* configuration key sprint */
	cm2_fpu_t		fpu;		/* configuration key fpu */
	uint32_t		nodes;		/* processors / 32 */
	uint32_t		blocks;		/* 1,024-processor blocks */
	uint32_t		sections;	/* 1, 2 or 4 */
	uint32_t		memory_bits;	/* bits per processor */
	bool			fpu_model;	/* false: cold-boot subset */
	bool			isop_model;	/* false: cold-boot subset */
	cm2_fastpath_set_t	fastpaths;	/* the machine's set */
} sprint_config_t;
```

`version` and `fpu` come from design §9.4's keys `sprint` and `fpu`. The
schema keeps them, with `nodes` and `sections`, as parameter fields, so
a snapshot or test program of another variant is refused before any
element is read (invariant I8). Cold boot learns the variant only
through the modeled hardware (section 6.12). `fpu_model` and
`isop_model` are properties of the build; `sprint_create()` refuses an
FPU configuration when `fpu_model` is false (section 1.5).

### 5.2 The decoded slot

Decode turns the fields `bundle_fields.c` lists for SPRINT, `sprint_op`,
`instr`, `fp_instr`, `fp_ld_stat` and `fp_dynamic`, into a slot. The
array keeps a part's decoded fields in 128 bits of its slot
(`array_part_cycle_t.decoded`), so the slot holds the raw fields, 45
bits, and `sprint_cycle_unpack()` in `sprint_instr.c`, the one reader of
SPRINT's INSTR layouts, turns them into this structure for decode and
every hook:

```c
/* SPRINT-OP, microword bits 87:85 [research/microword-fields.txt]. */
typedef enum sprint_op {
	SPRINT_OP_NOP, SPRINT_OP_SOP, SPRINT_OP_LBL, SPRINT_OP_LBH,
	SPRINT_OP_RUG, SPRINT_OP_ISOP		/* 6 and 7 stop at decode */
} sprint_op_t;

/* What a transfer names, by the 1991 device decoding. */
typedef enum sprint_device {
	SPRINT_DEV_SINK, SPRINT_DEV_BYPASS, SPRINT_DEV_STATUS,
	SPRINT_DEV_TA, SPRINT_DEV_TB, SPRINT_DEV_TC, SPRINT_DEV_TD,
	SPRINT_DEV_CONDITION
} sprint_device_t;

/* Pointer control; the value 3 is reserved and stops at decode. */
typedef enum sprint_pc {
	SPRINT_PC_NOP, SPRINT_PC_POST_ADD, SPRINT_PC_POST_CLEAR
} sprint_pc_t;

/* One bus transfer of an SOP or ISOP. */
typedef struct sprint_transfer {
	bool		active;		/* moves data or a pointer (6.1) */
	bool		drive;		/* SPRINT drives the bus (a "read") */
	sprint_device_t	device;
	sprint_pc_t	pc;
} sprint_transfer_t;


/* One decoded word: the operation's own fields, then the FPU's. */
typedef struct sprint_cycle {
	sprint_op_t	op;
	union {
		struct {			/* SPRINT_OP_SOP */
			sprint_transfer_t mb, fb;
			bool		sb_write;	/* capture status */
			sprint_pc_t	sb_pc;		/* status pointer */
		} sop;
		struct {			/* SPRINT_OP_ISOP */
			sprint_transfer_t mb;
			sprint_transfer_t offset;	/* offset bus read */
			bool		odd;		/* EVEN-ODD */
		} isop;
		struct {			/* SPRINT_OP_RUG */
			uint8_t		reg;		/* 0 to 9 */
			bool		read;		/* register to bypass */
			bool		mb_enable;
		} rug;
		uint16_t	data;		/* SPRINT_OP_LBL and _LBH */
	} u;
	bool		unused_set;	/* the layout's unused bits were set */
	fpu_fields_t	fp;		/* the FPU fields: design-fpu.md 7.1 */
} sprint_cycle_t;
```

The union holds only the fields of `op`'s layout, so no hook can read a
field the operation does not have; a flat structure would let an ISOP's
hook read an SOP's float-bus transfer. The slot also holds the one
`array_action_t` that declares what the part can do in the cycle
(section 6.1).

### 5.3 SPRINT state

Each per-node field is an array over the machine's nodes, laid out
*block-major*: the block is the outermost index and its 32 nodes the
innermost, so `rows` is `[b][d][r][j]` for row r of transposer d in node
32b + j. A range's state is contiguous, a block's transposer is one
4 KiB run, and a row written in every node of a block is a 128-byte copy
from the memory row's block, which has the same shape
(`design-array.md` §6.12). Filling every column of a transposer for
2,048 nodes costs 16.0 to 16.1 ns per node block-major against 46.5 to
47.8 ns with one plane per row (host measurements §9). The order of the
middle indices, and the status transposer's representation, are the
implementer's to tune (section 12.1).

| Field | Per node | Holds | Source |
|---|---|---|---|
| `vp_base`, `vp_size`, `vp_scratch` | 20 bits each | registers 0, 1, 2: the indirect-address base, bound and scratch address | 1991 SPRINT definitions [ARC61 tape 2, cm-optional `defs/beta/f6101/sprint-chip-specification.sbin4`; CMIS pp. 23, 38] |
| `status` | 18 bits | register 3: SBE-low, SBE-high, DBE-low, DBE-high, FLOAT-EXCEPTION, VP-ERROR, the low and high syndromes in bits 11:6 and 17:12 | same |
| `config` | 19 bits, bits 15:12 never stored | register 4: the enables, memory size, test modes, EVEN-ODD, the conditional bits 18:16; bits 15:12 read from the version (section 6.4) | same; CMIS p. 23 |
| `ptr[4]` | 5 bits each | register 5: the pointers of transposers A to D (D's absent on version 1) | same; CMIS p. 26 |
| `status_ptr` | 5 bits | register 6 | same |
| `ras_cas` | 20 bits | register 7 as landed: column in bits 9:0, row in 19:10 | same; manual §5.3 |
| `ras_cas_flags` | 4 bits | how the landed address was formed: out of range, offset equal to the bound, offset-source reading applied; and whether it landed over a register-7 write (`sprint-ras-cas-order`) | sections 6.4, 6.5 |
| `fb_low`, `fb_high` | 16 bits each | registers 8 and 9 | same |
| `bypass` | 32 bits | the bypass register, one word deep | P547 col. 7 |
| `condition` | 32 bits | the condition register | CMIS p. 9; P547 col. 7 |
| `rows[4][32]` | 32 bits each | transposers A to D | CMIS p. 8; P547 col. 6 |
| `slices[13]` | 32 bits each | the status transposer: slice j holds status bit j of up to 32 captures (`sprint-status-slices`) | CMIS pp. 9, 37; P547 col. 7 |
| `ia_addr`, `ia_flags` | 20 bits, 3 bits | the formed address not yet landed, and how it was formed | section 6.5 |

Registers are kept per node because each SPRINT chip has its own: a
SPRINT-RUG write copies each node's own bypass. The 1991 software keeps
them equal, and the fast paths of section 6.10 test that rather than
assume it.

**Control state.** One `sprint_control_t` per block, equal in every
block of a section (invariant I4):

```c
/* What the last SPRINT word did, for the adjacent-word rule (6.3). */
#define SPRINT_LAST_MB_TA	0x01	/* an MB write of transposer A */
#define SPRINT_LAST_MB_TB	0x02	/* of transposer B */
#define SPRINT_LAST_MB_TC	0x04	/* of transposer C */
#define SPRINT_LAST_MB_TD	0x08	/* of transposer D */
#define SPRINT_LAST_MB_COND	0x10	/* of the condition register */
#define SPRINT_LAST_RUG_WRITE	0x20	/* a SPRINT-RUG write */
#define SPRINT_LAST_SOP		0x40	/* an SOP or ISOP */

/* What every node of a section shares; kept once per block (3.1). */
typedef struct sprint_control {
	uint64_t	settled;	/* section clock settled up to */
	uint64_t	last_word;	/* clock after the last SOP, ISOP,
					   SPRINT-RUG, LBL or LBH; 0 before
					   any */
	uint8_t		last_facts;	/* SPRINT_LAST_ bits of that word */
	bool		captured;	/* a status capture has run since
					   power-up (6.6) */
	uint64_t	ia_clock;	/* the clock at whose end the
					   address in flight lands; 0 when
					   none is in flight (6.5) */
	fpu_control_t	fpu;		/* design-fpu.md 5.1 */
} sprint_control_t;
```

The facts and the capture bit come from the decoded fields alone, so
they are control state like the rest. `fpu_control_t` is the FPU model's
control state: its latches, mode, pending instruction, stages of work
in flight and the section's written FPU classes (`design-fpu.md` §5.1).

**Block facts.** Per block, beside the control state:

- `written[3]`, 192 bits, canonical: the written bit of each class of
  SPRINT state (invariant I12; section 6.7). A class is what one load
  fills whole: registers 0 to 4 and 7 to 9, each pointer of register 5
  and the status pointer, each half of the bypass, the condition
  register, each transposer row (128) and each status slice (13), 157
  in all. The FPU's classes are the section's, in `fpu_control_t`
  (`design-fpu.md` §5.2).
- `armed`, a byte: the arming summary of section 6.11, derived from the
  nodes' configuration registers, rebuilt by restore, never saved.
- `column_valid`, 4 bits: transposer d's column cache in this block
  holds its transpose (invariant I11); derived, never saved.

**Caches.** `columns`, block-major like `rows`: the transposers'
columns, filled by the column-cache fast path; a cache, not state.

**Next state.** A receive writes the bundle's changes to node state as
*effects* into a buffer the part allocates at creation. Each effect
names one per-node field and gives the range's next values for it,
either as values, one per node, or, for a pointer, as the pointer
control, which commit applies to each node's pointer. The effects an
operation makes at most come from one table in `sprint_xfer.c`, and
`SPRINT_EFFECTS_MAX`, the largest row's sum, is checked against it by a
static assertion:

| Operation | Effects at most |
|---|---|
| SOP | 2 bus transfers, each a device write or, for an FB read, the formed address (section 6.5); 4 pointers: the MB transfer's, the FB transfer's, the companion's under an FB write, the status pointer; 1 status capture, all 13 slices at the status pointer; 1 status register |
| ISOP | 1 device write; 2 pointers, the MB transfer's and the offset's; 1 status register; 1 formed address |
| SPRINT-RUG | a write's register, its bypass under MB-ENABLE and its status register; a read's bypass |
| LBL, LBH | 1 bypass |
| NOP | none |

The SOP row gives `SPRINT_EFFECTS_MAX` = 8, so the buffer is at most
8 x 4 bytes per node. The FPU word's loads, the registers it writes from
the float bus in the step, go into the model's own load list instead
(`design-fpu.md` §5.3). The receive keeps the next control state, and
beside it the load list and the floating-point operations `fpu_word()`
returned (section 6.9), in a scratch element of its range's first
block. Commit applies the effects in order, commits the FPU model's word
through `fpu_commit()`, which on a WTL3164 applies the results landing
at the end of the word before the loads (`design-fpu.md` §5.3),
installs the next control state in every block of the range and counts
the operations; discard drops them all.

Two kinds of write bypass the buffer, and neither can leave a stopped
step's state changed. Settling rewrites the committed representation in
place, the range's node state and the settled control of every block of
the range together, and changes no canonical value (I5), so a discard
after it leaves a consistent, settled state. FPU results and captured
operands go into the slots of stages and operand banks that only the
next control state makes live (`design-fpu.md` §5.1), so a discarded
step leaves values only in free slots, which the canonical state, the
saved form, the digest and the comparison all read as zero (section
5.5).

### 5.4 FPU state

The FPU models' state is part of the part's state; `design-fpu.md` §5
defines it. `fpu_control_t`, the FPU's latches, mode, pending
instruction, code register, stages of work in flight and written
classes, sits in each block's control state (section 5.3). The per-node
registers, temporaries, flags and status registers, and each stage's and
operand bank's slot, are node arrays the part allocates beside SPRINT's,
for the configured model only. The part reaches them only through the
model interface (section 6.9), keeps them in its schema (section 5.5)
and gives each range scratch for the model's load list, the loads of the
step. The stages are fixed places, three result, two long and three
drive stages and two operand banks, each selected by the clock of the
work it holds; static assertions derive their sizes from each model's
latency table, so the stage a receive writes is always free
(`design-fpu.md` §5.1, invariant I5).

### 5.5 The state schema

The part's state is declared in `src/sprint/state.schema`
(`design-state-schema.md`; decision D27). The root is a private owner
whose owning file is `src/sprint/sprint.c`, so a restore writes the
part only through its own writers. The root holds three arrays of
nested public owners, one element per section, per block and per node,
each array's live count the machine's number of those; every other
array lies inside one of these owners with a fixed count, all of whose
elements are in use. A node's transposer rows, its status slices, its
FPU's registers and its stages' slots are therefore saved, compared and
digested whole for every node the machine has, by construction: no
live count multiplies a node count by a field's shape. The root's
access hooks gather an element from the block-major arrays of section
5.3 and scatter it back, so the saved form is per node while the
storage stays block-major. An excerpt:

```text
output src/sprint/sprint_state_types_gen.h src/sprint/sprint_state_gen.h src/sprint/sprint_state_gen.c src/sprint/sprint_state_gen.inc
owning src/sprint/sprint.c
include fpu/fpu.h
uses sprint/sprint.h
context sprint_context_t

owner sprint struct=private hooks=relations,live
	means Every node's SPRINT chip and FPU, each block's written bits and
	means each section's control.
member control_storage type=sprint_control_t*
	means storage of the field control, one element per block
member armed type=uint8_t*
	means not state: each block's arming summary, rebuilt by restore
field version u1 role=parameter
	means the SPRINT version every node has, a cm2_sprint_t value
field fpu u2 max=2 role=parameter
	means the FPU type every node has, a cm2_fpu_t value
field nodes u32 max=2048 role=parameter
	means the machine's nodes, processors / 32
field sections u3 max=4 role=parameter
	means the machine's sections
field control owner:sprint_control count=4 live role=canonical
	means each section's control state; set writes every block of it
field block owner:sprint_block count=64 live role=canonical
	means each block's facts
field node owner:sprint_node count=2048 live role=canonical
	means each node's SPRINT and FPU, gathered from the node arrays

owner sprint_block
	means One block's written SPRINT classes (5.3).
field written u64 count=3 role=canonical
	means a bit per class, 157 in use

owner sprint_node hooks=live
	means One node's SPRINT chip and its FPU.
field vp_base u20 role=canonical
	means SPRINT-RUG register 0
field ptr u5 count=4 role=canonical
	means register 5: the pointers of transposers A-D
field rows u32 count=128 role=canonical
	means transposers A-D: row r of transposer d at 32d + r
field slices u32 count=13 role=canonical
	means the status transposer's slices
field ia_addr u20 role=canonical
	means the formed address not yet landed
field wtl3132 owner:wtl3132_node count=1 live role=canonical
	means the node's WTL3132, in use on a WTL3132 machine
field wtl3164 owner:wtl3164_node count=1 live role=canonical
	means the node's WTL3164, in use on a WTL3164 machine
# ... one line per field of section 5.3's table
```

The private root has no reset kinds: its owning file builds the power-up
state, every element zero (inference `sprint-power-up-zero`), and its
storage members point to arrays the part allocates for the machine's
nodes when it is created. The nested owners are public. The part's
`sprint_control`, `sprint_block` and `sprint_node` and the FPU's
per-node `wtl3132_node` and `wtl3164_node` are generated:
`sprint_control_t` is the sketch of section 5.3 and the control's
storage, and the others are transfer forms. The FPU's control owners,
`fpu_control`, `fpu_pending`, `fpu_result` and `fpu_drive`, the structs
of `design-fpu.md` §5.1, are generated too: a declared struct must hold
its fields unpadded, and their 64-bit clocks beside narrow fields pad.
The generated types header holds them, and `src/fpu/fpu.h`, which it
includes, holds the constants the models and the schema share, so the
models include only the types header, never the part's generated code.
The live hooks hold two rules. The
root's gives the section count for `control`, the block count for
`block` and the node count for `node`. The node owner's gives 1 for the
configured FPU model's owner and 0 for the other, so a machine without
FPUs saves neither.

**Gathering and scattering.** The root's `get` hook for `node` builds
node n's element from the arrays at block n / 32 and lane n mod 32, and
its `set` hook, during a restore only, writes the element back through
the part's writers. The FPU's part of the gather reads the node's
section's control: a stage that control holds empty, and the operand
bank no pending instruction names, give 0 for their slots, whatever the
arrays hold, which is what `design-fpu.md` §5.4 saves. The `get` hook
for `control` copies the section's first block's control state, and its
`set` hook writes the element into every block of the section (invariant
I4). Encode, whose output the digest hashes, and comparison both read
through these hooks, so they agree on every byte by construction.

**Relations.** The root's relation hook checks what the element checks
cannot, against each section's count of clocked bundles N, which the
part's restore hook receives from the array with the restored clocks
(`design-array.md` §7.8) and passes in the context:

- on version 1, which has no transposer D: its pointer zero, its rows
  zero in every node, its classes' written bits clear, and no record of
  an MB write of it in any section's last-word facts;
- each section's control settled to N; its address in flight, if any,
  landing at N, with `ia_clock` N, and none in any node when `ia_clock`
  is 0; the clock after the last SPRINT word at most N, and no facts of
  a last word when there is none;
- every block's written bits beyond SPRINT's 157 classes clear;
- through `fpu_check_state()`, for each section, the FPU's control
  state, its stages, the slots of its nodes and their timing bits
  against N (`design-fpu.md` §5.4).

The array restores its own state, the clocks included, before the
parts (`design-array.md` §7.8; `design-state-schema.md` §6.3). A
machine fresh from power-up, at N = 0, passes, as does every canonical
state a run reaches.

The saved form is the canonical state of section 6.8. Every reader
takes the part from the array's funnel, which settles it first
(section 6.8), and the FPU's slots save by the rule above, so the saved
form does not depend on which free slot a step took, and lazy and eager
settling save the same bytes.

**In a snapshot.** The part's form rides in the array's section, after
the canonical walk, in part order (`design-snapshot.md` §5.4; decision
D28). The part fills the part interface's state hooks from its generated
code: `settle` from the settling of section 6.8, `encode`, `differs`
and `restore` from the schema's encode, comparison and checked
restore, `layout` from its root owner's layout lines, which enter the
snapshot's layout digest, and `max_bytes` from the generated
bound for the machine's context, about 1.9 MiB at 2,048 nodes
(estimated from the saved fields: 604 bytes of SPRINT state and at most
387 of a WTL3164's per node, about 200 of control per section and 24
per block). Section 7.1 gives the functions behind the hooks.

**Memory.** Per node: transposers 512 bytes, column cache 512, status
slices 52, registers, bypass, condition and the indirect pipeline 47,
the effect buffer 32, and the step's other scratch 28: the resolved
lanes 4, the load check 8 and syndromes 2, an ISOP's selection 1, and
the float bus, the FPU's drive word and lines and the offset bus's word
13; 1,183 in all. The FPU models add 204 bytes for a WTL3132 and 399
for a WTL3164, their load values included (`design-fpu.md` §5.3). The
largest node is the WTL3164's, 1,582 bytes, within N4's 2 KiB; 65,536
processors take 3.1 MiB. Control and block facts add under 1 KiB per
block. The part charges all of it to the machine's budget when it is
created, so a run never fails partway for part memory (design §2.4).
Creation, the return to power-up and destruction walk one list of the
part's arrays, the FPU model's node arrays among them, each taken from
`sprint_alloc()` and given back through `sprint_free()`, so none is
missed by any of the three.

## 6. Algorithms and behavior

Each labelled rule below names its inference entry; section 16.2 lists
every entry with the condition under which the part records it.

### 6.1 Decode

`sprint_decode()` turns the part's fields into the slot of section 5.2
and one `array_action_t`, from the fields and the configuration alone
(invariant I3); each table it uses has one entry for every value of its
index.

**SPRINT-OP.** Values 0 to 5 are NOP, SOP, LBL, LBH, SPRINT-RUG and ISOP
[ARC61 tape 2, cm-optional `paris/hardware/sprint/f6100/instr-bits.lisp`;
`defs/beta/f6101/sprint-chip-specification.sbin4`;
`research/microword-fields.txt`].

**Layouts.** SPRINT takes its controls from INSTR<15:0>: its instruction
lines are the chips' [VAS87 pp. 5, 25] (`design-array.md` §5.2).

| Operation | Bits | Fields |
|---|---|---|
| SOP | 0; 1; 3:2; 6:4; 8:7; 9; 10; 12:11; 15:13 | FB read (1) or write (0); SB-WE; SB-PC; FB device; FB-PC; unused; MB read (1) or write (0); MB-PC; MB device |
| ISOP | 0; 3:1; 6:4; 8:7; 9; 10; 12:11; 15:13 | EVEN-ODD; unused; offset device; its pointer control; unused; MB read or write; MB-PC; MB device |
| SPRINT-RUG | 0; 4:1; 5; 15:6 | read (1) or write (0); register; MB-ENABLE; unused |
| LBL, LBH | 15:0 | data |

The layouts are the 1991 definitions' field lists [same specification],
which the 1987 opcode table repeats [VAS87 p. 12] and the 6.1.04 image's
SPRINT words match (research survey §44, finding 1). A device is 0 the
sink, 1 the bypass, 2 the status transposer, 3 to 6 transposers A to D,
7 the condition register; a pointer control is 0 nop, 1 post-add, 2
post-clear and 3 reserved. "Read" and "write" are SPRINT's view: an MB
read drives SPRINT's word onto the memory lanes, an MB write latches the
memory word into a device. A set unused bit is ignored
(`sprint-unused-bits-ignored`).

**Active transfers.** A transfer whose device is the sink, whose
direction is a write into SPRINT and whose pointer control is nop
latches no word, checks nothing and moves no pointer. It is the zero of
each field group, which an SOP that uses one bus carries on the other,
and it is not *active*. That a memory-bus write into the sink loads and
checks nothing is part of `sprint-sink-device`.

**Write sets.** Each active transfer writes a set of storage elements,
derived from its fields by the rules of section 6.3: an MB or FB write
of a transposer writes its row p, p its pointer; an MB or FB write of
the bypass, and an MB write of the condition register, write that
register; an MB write of the status transposer writes its slice p, p
the status pointer, and a status capture writes bit p of every slice;
an FB transfer of the status transposer or the condition register
writes nothing (`sprint-fb-no-path`). A pointer control other than nop
writes its device's pointer: the status pointer for an MB transfer of
the status transposer and for SB-PC, transposer A's pointer for the
sink, and nothing for the bypass and the condition register, which have
no pointer; an FB write of a transposer also writes its companion's
pointer with the same control, and an FB write of the sink has no
companion. A read writes nothing but its pointer. Decode compares write
sets by the fields alone, never by a pointer's value: two writes of one
transposer's row p meet, and so do an MB write of the status transposer
and a status capture, which share bit p of slice p whenever the status
pointer is below 13.

**Decode-time stops.** These stop as `part-unmodeled`, naming the
action:

- encodings no source defines: SPRINT-OP 6 and 7, pointer control 3,
  SPRINT-RUG registers 10 to 15, and a transfer naming transposer D on
  version 1 [same specification];
- on version 1, an FB write of transposer B, whose companion is
  transposer D: no source says what the write does without it, so it
  stops naming `sprint-companion-d` rather than guess (an inference);
- an operation two of whose active transfers write one storage element,
  except a pointer that equal controls reach, which moves once
  (`sprint-pointer-once`): the two phases give a double write no
  meaning;
- an ISOP beside a processor-chip action that loads from memory or
  drives the memory lanes, since that action would use the cycle's row
  while the ISOP takes the memory port at the nodes' rows; the write
  enable is no such action, since it stores the lanes the ISOP drives at
  the nodes' rows. The array's decode raises it, naming `sprint-isop`,
  since only it sees both actions (`design-array.md` §7.2);
- a word with both `fp_ld_stat` and `fp_dynamic` set, which only a test
  program can form (`design-microword.md` §7.8);
- with `isop_model` false, an ISOP, naming `isop` (section 1.5).

Every other operation is defined by the two phases: each read sees the
state before the step and each write sets the state after it (invariant
I2). That includes the pairs TMC's July 1987 chart of SOP encodings
calls undefined, apart from its double writes [VAS87 p. 28]: an SOP
whose two active transfers form such a pair executes by the two-phase
rule and records `sprint-chart-undefined`. `sprint_instr.c` holds the
chart as one table of 256 cells indexed by the two transfers'
directions and devices, transcribed with its citation; the cell for an
FB read of transposer C with an MB write of the condition register,
faint in the scan where the other transposers' cells hold an X, is
marked (research survey §44, findings 3 and 17). The 1991 code
relies on the two-phase result in charted pairs, among them the bypass
written from one bus while it is read onto the other, which CMIS calls a
one-cycle pipeline [CMIS p. 33] (research survey §44, finding 3). The
chart describes SOPs only, so an ISOP records nothing under it.

**The FPU fields.** `fp_ld_stat` loads the static latch with
`fp_instr<8:0>` and `fp_dynamic` loads the dynamic latch with
`fp_instr<23:0>` (`design-microword.md` §7.8). On a machine without FPUs
they act on nothing. FPU field values do not stop at decode, since cold
boot's FPU probe runs each chip's code on the other chip (section 6.12);
each FPU model gives reserved values a labelled rule instead, except a
WTL3164 dynamic word that may stop in the receive: a status load, which
may select another timing, and a code register load, whose bytes may
differ between the nodes of a section (`design-fpu.md` §6.2). Decode
asks the configured model's `fpu_may_stop()`, which names the work a
dynamic word may stop on (`design-fpu.md` §7.1).

**The action.** The declaration is a function of the slot:

| Member | Value |
|---|---|
| `name` | `sprint-sop`, `sprint-isop`, `sprint-rug-read`, `sprint-rug-write` (`sprint-rug-write register 4` for register 4, section 6.4), `sprint-lbl`, `sprint-lbh`; `fpu` for a word with FPU fields only; for a word whose FPU work may stop, that name, `+` and the name of the `fpu_may_stop_t` work `fpu_may_stop()` gives, as in `sprint-sop+wtl3164-status-load`, from one table of the part's names indexed by the base action and that work, whose size static assertions check |
| `use` | observable for SOP and ISOP, which drive the global output, for a word that declares the part error, and for a SPRINT-RUG read with MB-ENABLE, which drives memory lanes; internal otherwise |
| `stops` | `part-unmodeled` for a SPRINT-RUG write of register 4, whose value the receive checks (section 6.4), and for a word whose FPU work `fpu_may_stop()` names (`design-fpu.md` §6.2); every other stop is raised at decode |
| `errors` | the part error, `ARRAY_ERROR_PART`, for a word that can detect a condition (section 6.7): an active MB write, a SPRINT-RUG write with MB-ENABLE, an ISOP, or an SOP with SB-WE |
| `late_global` | true for SOP and ISOP (section 6.7) |
| `drives` | the memory lanes, data and check, for an active MB read and a SPRINT-RUG read with MB-ENABLE |
| `ecc_check_lanes` | true whenever `drives` names the check lanes |
| `node_local` | true |
| `reads` | memory, for an active MB write and a SPRINT-RUG write with MB-ENABLE |
| `node_rows` | true for ISOP (section 6.5) |
| `arms` | true for a SPRINT-RUG write of register 4, the only writer of the enables (section 6.11) |
| `reads_instr` | true exactly when the operation has a layout in `sprint_instr.c`'s table, which the decode reads it from: SOP, ISOP, SPRINT-RUG, LBL and LBH; false for NOP, for the settle-only action and for a word with FPU fields only, whose instruction is `fp_instr` (`design-array.md` §5.2) |

An active MB transfer uses MADDR's row in an SOP and the node's own row
in an ISOP; either way the cycle counts as using MADDR, so the step
driver records MADDR's inferences for it (`design-array.md` §5.2), which
for an ISOP is more than a result needs (section 16.2).

### 6.2 The step and the hooks

The part runs inside the array's step (`design-array.md` §6.1), in this
order for a bundle at section clock c:

1. **Issue**, once per clocked section, before the bundle is queued:
   which of the action's declared errors the section can raise (section
   6.11).
2. **Rows**, for an ISOP only, on the serial path, after the array has
   settled the part through its settle funnel: each node's row, from
   the RAS/CAS value landed by the end of cycle c − 1 (section 6.5).
3. **Drive**, the data lanes, for an action that declares them: SPRINT's
   word of each node from the state before the step, bits 15:0 to chip
   2n and 31:16 to chip 2n + 1. The check lanes have no drive hook: the
   array derives them (section 7.2).
4. **Receive**, per range, before the chips' receive:
   1. take the control state of the range's first block and settle it,
      with the range's node state, to clock c (section 6.8);
   2. form each node's float-bus word and read its status lines (section
      6.6);
   3. compute the SPRINT operation's effects on the range's nodes,
      reading the state before the step and, for an MB write, the
      resolved lanes through `array_step_node_words()` (sections 6.3 to
      6.5);
   4. run the FPU word through the model: latch the fields, decide the
      instruction pending from cycle c − 1, form the instruction of
      cycle c and put its results and stores in their stages (section
      6.9);
   5. update each node's status register from the word's load checks,
      ISOP address and status capture; compute its error and global
      outputs and raise them per section half (section 6.7);
   6. record the inferences the range exercised.
5. **Commit**, per range: apply the effects, commit the FPU model's word
   (`fpu_commit()`), install the next control state in every block
   of the range, and update each block's written bits, arming summary
   and column-cache validity.
6. **Discard**, after a stop: drop the effects, the FPU model's load
   list and the next control state.
7. **Idle** returns true: the part changes nothing in a bundle it does
   not act in, so it never holds the array back from quiescence
   (`design-array.md` §6.15).

On the parallel path each shard calls the hooks for its own blocks of
each clocked section. Every SPRINT bundle is eligible except an ISOP,
whose per-node rows the array cannot know before the step, and a bundle
marked `may_stop` (`design-array.md` §6.13).

### 6.3 SOP: devices, pointers and transfers

An SOP makes up to three transfers in one word, on the memory bus, the
float bus and the status lines. Each reads the state before the step,
each write takes effect at commit, and a pointer control acts after the
transfer that names it.

**Transposers.** Transposers A to D are 32 x 32 bit arrays, written by
row and read by column through one 5-bit pointer each [CMIS p. 8; P547
col. 6; HA88 p. 13]. A write at pointer p sets row p to the bus word,
bit c of row p from bus bit c; a read at pointer p drives bus bit r from
bit p of row r. Memory-bus bit c is processor c of the node, bits 15:0
the even chip's [ARC61 tape 2, cm-optional
`paris/hardware/sprint/f6100/basic-accessors.lisp`; VAS87 p. 3]. So 32
MB writes of the slices at rows a to a + 31 leave in row k, bit c, the
bit of processor c at row a + k, and a read at pointer p returns
processor p's 32-bit field. The Paris constant routine's documented
result pins the orientation and the processor read's the bit numbering
(section 6.13). The 1987 manual names the transposition the other way
round [VAS87 pp. 6, 15]; the names are a convention, defined in section
1.3.

**Pointers.** Post-add sets the pointer to p + 1 modulo 32 after the
access, post-clear to 0 [ARC61 tape 2, cm-optional
`diagnostics/sprint/f6100/pointer-tests.sbin4`]. An FB write moves the
pointer of its transposer's companion with its own, in every mode [CMIS
pp. 9, 28]; an FB read and an MB transfer move only the accessed
transposer's pointer. The sink's pointer control acts on transposer A's
pointer [pointer tests, the sink tests]; the 1987 manual lists the sink
among the devices whose pointer control is ignored [VAS87 p. 12], and
the model follows the 1991 tests. The bypass and the condition register
have no pointer, and a pointer control naming them changes nothing
(`sprint-pointerless-pc`, which the 1987 manual's list supports [VAS87
p. 12]; research survey §44, finding 2).

**Devices.** What each transfer does in one node, p being the accessed
pointer before the access:

| Device | MB write (memory to SPRINT) | MB read (SPRINT to memory) | FB write (bus to SPRINT) | FB read (SPRINT to bus) |
|---|---|---|---|---|
| sink | nothing | transposer A's pointer, zero-extended | nothing | transposer A's pointer, zero-extended |
| bypass | bypass := word | the bypass | bypass := bus | the bypass |
| status | slice p := word; nothing for p of 13 or more | slice p; 0 for p of 13 or more | nothing | nothing |
| A to D | row p := word | column p | row p := bus, or the companion's column at its pointer under a 0 condition bit | column p, or the bypass under a 0 condition bit |
| condition | condition := word | the condition register | nothing | nothing |

Sources: the 1991 device access table [same specification]; the bypass,
one word deep [`basic-sop-uc.lisp`; P547 col. 7]; the condition register
[CMIS p. 27]; the status transposer [CMIS pp. 9, 37-38; P547 col. 7].
Three entries are labelled:

- `sprint-sink-device`: a read of the sink drives transposer A's
  pointer, zero-extended, which is what the sink supplies as an
  indirect-address offset [ARC61 tape 2, cm-optional
  `diagnostics/sprint/f6100/indirect-address-tests.sbin4`, the
  sink-pointer test]; nothing gives the data it drives on the buses;
- `sprint-status-slices`: the status transposer holds 13 slices of 32
  bits, slice j bit p being status bit j of the p-th capture, so one
  pointer serves as the capture index and the slice index [CMIS p. 37;
  P547 col. 7]; slices 13 to 31 read as 0 and take no write. TMC's
  status read takes 16 slices [`basic-sop-uc.lisp`];
- `sprint-fb-no-path`: the status transposer and the condition register
  have no float-bus path in the device access table, so an FB transfer
  naming them latches nothing, drives nothing and moves no pointer
  (research survey §44, finding 4).

**Conditional transfers.** With configuration bit 18 set, an FB read of
a transposer whose condition bit is 0 drives the bypass instead of the
column. With bit 17 set, an FB write into a transposer whose condition
bit is 0 writes row p with the companion's column at the companion's
pointer instead of the bus word. The condition bit is bit p of the
condition register, p the accessed transposer's pointer [CMIS pp. 9, 23;
same specification]. The bypass is never conditional. With the pointers
moving together, the companion's column gives each processor whose
condition bit is 0 its original value [P547 col. 6; HA88 p. 15].

**Memory words.** An MB write latches the corrected word of section 6.7
from the resolved lanes of chips 2n and 2n + 1, whoever drives them:
memory, the chips, or another part. An MB read drives the device's word
through the drive hook, a chip that reads memory in the same word takes
it, and memory is written only where the cycle's write enable selects
it, by the array's memory port with SPRINT as the driver
(`design-array.md` §6.6). The array's one lane model covers every word
in which SPRINT and the chips meet on the lanes, the cube swaps and the
router's routines among them (manual §6.2; section 7.9). SPRINT's
memory-bus device lies in INSTR bits 15:13, where the chips have their
PMODE bit and must-be-zero bits; where SPRINT's fields set those, the
chips ignore them and record `instr-unused-bits-ignored`
(`design-array.md` §5.2).

**Status capture.** An SOP with SB-WE sets bit p of slice j, p being the
status pointer, to status line j, for j from 0 to 12, from the lines as
they stand at the end of the previous cycle (section 6.6). SB-PC then
acts on the status pointer, whether or not SB-WE is set
[`basic-sop-uc.lisp`, the status macros]. An ISOP never touches the
status pointer or the status transposer [VAS87 p. 13].

**Adjacent words.** The 1987 manual forbids, for timing, a read of a
transposer in the word after an MB write of it, a read of the bypass
onto one bus in the word after a write of it from the same bus, and a
transfer conditioned on the condition register in the word after an MB
write of it [VAS87 pp. 15, 28-29]. The 1991 code reads the bypass in the
word after writing it and uses what it reads, so that rule is stale; it
keeps the other two in all but a few pairs (research survey §44, finding
6). The model gives every such word its two-phase result, the next word
seeing the committed write, and records `sprint-turnaround` when a node
reads a transposer, from either bus or as an ISOP's offset, in the word
after an MB write of it, or uses its condition bit, in a conditional FB
transfer or an address formed under configuration bit 16, in the word
after an MB write of the condition register. The control state keeps the
clock after the last SPRINT word and its `SPRINT_LAST_` bits, so each
check compares a clock and tests a bit.

### 6.4 LBL, LBH and SPRINT-RUG

**LBL and LBH** load bits 15:0 and 31:16 of the bypass from INSTR<15:0>
and leave the other half [ARC61 tape 2, cm-optional
`paris/hardware/sprint/f6100/transposer-utils-uc.lisp`, the constant
routine; P547 col. 7; `cmis/uc/f6101/mi-sprint.lisp`]. Two TMC comments
call LBH's target the low half; the code and every use load the high
half [`paris/hardware/sprint/f6100/rug-accessors.lisp`].

**SPRINT-RUG write.** Register r takes bypass bits 19:0 under r's write
mask, the bits the definitions do not type as status, error or spy:
0xFFFFF for registers 0 to 2 and 7; 0x3FFFF for 3; 0x70FFF for 4;
0xFFFFF for 5 on version 2 and 0x07FFF on version 1, which has no
pointer D; 0x1F for 6; 0xFFFF for 8 and 9 [ARC61 tape 2, cm-optional
`defs/beta/f6101/interpret-rug.lisp`; same specification]. The bypass
is the registers' only way in and out [VAS87 p. 9]. With MB-ENABLE set,
the register takes the old bypass and the bypass latches the memory
word in the same word [`mi-sprint.lisp`;
`paris/hardware/sprint/f6100/diag-rug-accessors.lisp`; VAS87 pp. 9, 13].
Particular registers:

- **Register 4.** A value that sets bit 9 or 10, the test modes, or
  memory size 3, which the definitions reserve, stops as
  `part-unmodeled`, naming the register: the action of every
  register-4 write is named `sprint-rug-write register 4` and declares
  the stop; the 1991 code issues them only while setting modes up.
- **Register 3.** A write replaces the status register with the masked
  value. Software writes only 0 [ARC61 tape 2, cm-optional
  `hardware/error/f6101/find-cm-error.lisp`]; a nonzero write records
  `sprint-status-write`.
- **Register 7.** A write sets the RAS/CAS register and clears its flags;
  an address in flight that lands at the end of the word lands over it
  (section 6.5). No source orders the two loads of one word, so the
  order is a labelled reading, `sprint-ras-cas-order`: the landed
  address carries a flag for it, and a word that uses the address
  records the entry, as for the formation readings of section 6.5.
- **Registers 8 and 9** hold what is written; what they hold outside
  functional test mode is unknown (`sprint-fb-registers`).

A write takes effect at the end of its word. When a written value
becomes visible to an SOP or ISOP is unknown, and TMC never issues one
in the word after a SPRINT-RUG write [`mi-sprint.lisp`, its change log];
the 1987 manual leaves the error pin undefined in the word of a write
that changes the enables [VAS87 p. 10]. In the model the next word sees
the write, and an SOP's error output takes the enables as they stand
after its own word. An SOP or ISOP in the word after a SPRINT-RUG write,
and a SPRINT-RUG write of register 4 in the word after an SOP or ISOP,
record `sprint-turnaround` (research survey §44, finding 7).

**SPRINT-RUG read.** The bypass takes the register's value, bit i in bit
i, usable in the next word [`rug-accessors.lisp`; CMIS p. 24]. Bits 31:20
of the bypass become 0 (`sprint-rug-read-high`: TMC clears the bypass
before such a read in one routine and not in another). With MB-ENABLE
set, SPRINT also drives the old bypass onto the memory lanes in the same
word [`diag-rug-accessors.lisp`; VAS87 p. 13]; without it there is no
memory transfer, which the 1991 code calls the fix of a bus fight [ARC61
tape 2, cm-optional `paris/hardware/sprint/f6100/indirect-address.lisp`].
Read values:

- register 4, bits 15:12: the serial number, 0 on version 1 and 1 on
  version 2 (`sprint-serial-number`, from the field's name and TMC's
  initialization);
- register 5 on version 1: bits 19:15 read 0, by the write mask; TMC's
  initialization comment gives 0x7FFFF, and the revision probe tests
  bits 19:15 together, so the two readings agree (`sprint-version-1`);
- register 7: the RAS/CAS value as landed (section 6.5).

### 6.5 Indirect addressing and ISOP

**Address formation.** Every SOP that reads a device onto the float bus,
and every ISOP, drives the device's word onto SPRINT's offset bus, and
SPRINT forms an address from it in every node [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-ia.lisp`; `indirect-address.lisp`]. An ISOP's read
goes to the offset bus only [`instr-bits.lisp`; VAS87 p. 14]. With o the
offset's bits 19:0 and the condition bit taken at the source's pointer,
the address of each node is:

1. VP-SCRATCH, with no error, when configuration bit 16
   (AB-CONDITIONAL-SCRATCH) is set and the condition bit is 0;
2. otherwise VP-SCRATCH, flagged bad, when o ≥ VP-SIZE;
3. otherwise VP-SCRATCH, flagged bad, when o + VP-BASE carries out of
   bit 19;
4. otherwise o + VP-BASE.

[ARC61 tape 2, cm-optional
`diagnostics/sprint/f6100/indirect-address-tests.sbin4`, the comparator,
adder and conditional tests; CMIS p. 38.] The RAS/CAS value is the
address rearranged by the memory-size setting, configuration bits 8:7:
the column in bits 9:0 and the row in bits 19:10, with bits 18:10 taken
from address bits 16:8, 17:9 or 18:10 under the 64K, 256K and 1M
settings [same tests; manual §5.3]. That rearrangement and the board's
wiring live in one function, `memory_sprint_lines()` in
`src/array/decode.c`, which the part shares. Two readings label the
formation, and the landed address carries a flag for each, so a word
that uses it records them: an ISOP, and a SPRINT-RUG read of register
7, which hands the address to the bypass and from there to memory:

- `sprint-bound-compare`: the diagnostics treat an offset equal to the
  bound as out of range, while CMIS says an error occurs when the offset
  "exceeds" the bound [CMIS p. 38]; the limits the 1991 software loads
  fit the diagnostics [ARC61 tape 2, cm-optional
  `paris/hardware/sprint/f6100/aref-aset-uc.lisp`];
- `sprint-offset-source`: offset bits 31:20 are ignored; for the sink
  and the bypass the condition bit comes from transposer A's pointer, as
  the sink-pointer test shows for the sink; the offset is the device's
  own word even where a conditional FB read would drive the bypass.

**The pipeline.** An address formed in cycle c lands in the RAS/CAS
register at the end of cycle c + 1, so a SPRINT-RUG read at c + 2 sees
it and an ISOP at c + 2 uses it [`indirect-address.lisp`;
`indirect-address-tests.sbin4`, the pin test; VAS87 p. 13]. Each word
forms at most one address, and commit lands the address due at the end
of the word, after the word's own writes, before the word's own address
enters, so between words at most one address is in flight in a
section: the one its last clocked word formed. The control state holds
the clock it lands at, 0 when none is in flight. Settling only moves
forward: the array refuses a restore that takes a section's clock back
while it models a part that settles (`design-array.md` §7.1), and a
receive whose clock the pipeline does not expect fails the array rather
than run on a pipeline the step cannot hold. CMIS reads
each offset twice, citing an address-pipeline bug of old SPRINTs
[`mi-ia.lisp`; `cmis/uc/f6101/mi-cmf-ia.lisp`]; the model is the chip
without the bug, and the second read lands the same address again.

**ISOP.** A node's SPRINT is *selected* for an ISOP when the ISOP's
EVEN-ODD bit equals configuration bit 11 [VAS87 p. 13]. An ISOP at clock
c:

1. gives each node's row through the rows hook:
   `memory_row_index(memory_bits, lines)` of the RAS/CAS value landed by
   the end of cycle c − 1, so a guest address reaches memory only
   through the row accessor, with its aliasing record
   (`design-array.md` §5.5), selected or not [VAS87 p. 13]. The array
   settles the part through its settle funnel before the step
   (`design-array.md` §6.1), and settling only lands what is due, so
   the hook, which reads the part as `const`, finds the landed value in
   RAS/CAS;
2. in a selected SPRINT, makes its MB transfer as an SOP does, at the
   node's row. In a deselected one, an MB read drives the bypass
   whatever device it names, an MB write latches nothing, and the MB
   pointer control does nothing [VAS87 p. 13]. The records the
   transfer's reads rest on come from the selected nodes alone, and a
   deselected node's MB read rests on its bypass. An MB write of the
   status transposer checks the word into register 3 but writes no
   slice, and an MB pointer control on it moves nothing: the manual has
   the MB transfer run as an SOP's and the status transposer and its
   pointer untouched by any ISOP [VAS87 p. 13], and the model reads the
   two together (`sprint-isop-status`);
3. in a selected SPRINT, sets VP-ERROR where the landed address is
   flagged bad, whatever the enables [`indirect-address-tests.sbin4`,
   the ISOP error test; VAS87 pp. 11, 13];
4. reads its offset device, with its pointer control, to form the next
   address, selected or not [VAS87 p. 14]. The offset bus is the float
   bus's read path, so an offset read of the status transposer or the
   condition register forms no address and moves no pointer
   (`sprint-fb-no-path`);
5. leaves the status pointer and the status transposer alone.

TMC sets every chip odd, citing an indirect-addressing chip bug, and
issues only odd ISOPs, so the 1991 code never deselects a SPRINT [ARC61
tape 2, cm-optional `paris/hardware/sprint/f6100/sprint-init.lisp`;
research survey §44, finding 8]. The model follows the 1987 manual for a
deselected SPRINT (`sprint-even-odd`). The ISOP's eight-tick cycle and
the RAS/CAS cycle that follows it are the cost model's
(`design-timing.md`).

### 6.6 The float bus and the status lines

**The float bus.** In each node and word the float bus carries:

- SPRINT's word, in an SOP that reads a device onto it (section 6.3);
- the FPU's word, when a store's data is due in the word, which the
  model reports (section 6.9; `design-fpu.md` §§6.1, 6.2);
- all ones when nothing drives it (`float-bus-undriven-ones`, as the
  array's instruction bus reads an undriven READ; `design-array.md`
  §6.8);
- SPRINT's word when both drive it (`float-bus-conflict`).

SPRINT's FB write latches the bus in its word; an FPU load takes the bus
in the word of its dynamic instruction; a store's data is on the bus two
words after its dynamic instruction, where SPRINT latches it [ARC61 tape
2, cm-optional `paris/hardware/sprint/f6100/basic-sop-uc.lisp`, the
float-bus routines; `paris/hardware/sprint/f6100/wtl3132-init-uc.lisp`;
`paris/hardware/sprint/f6100/wtl3164-init-uc.lisp`; CMIS p. 33]. A bus
that held its last driven word would be the other reading of an
undriven bus; it changes cold boot's answer on a machine without FPUs
(section 6.12).

**The status lines.** Thirteen lines enter the status transposer: FPEX,
the four status lines S0 to S3, and an eight-bit form SPRINT decodes
from them [CMIS p. 9; P547 col. 7]. The FPU model gives the outputs its
chip drives (section 6.9); how they reach the lines is the board's
wiring, below:

| FPU | Line 0 | Lines 1 to 4 | Reading |
|---|---|---|---|
| WTL3132 | the FPEX pin as driven: Status with M8 set, its inverse with M8 clear | ZERO, FPCN, 0, 0 | `wtl3132-status-wiring` |
| WTL3164 | FPEX: 1 in the word after an enabled exception: the issue word of a source exception, the landing word of a result exception | S0 to S3 | sourced: VAS87 p. 3; WTL3164 pp. 71-75; `mi-w64-pipes.lisp` |
| none | 0 | 0 | `fpu-absent-inputs` |

Line 0 carries the WTL3132's FPEX pin at the level the chip drives it,
without inversion on the board: active high under M8 and active low
otherwise [WTL3132 p. 28], so with M8 clear it reads 1 while Status is
clear, at power-up and while M5 holds Status clear among those times.
No source shows whether the board inverts the pin, and the reading is
part of `wtl3132-status-wiring`. The production mode sets M8, so a
capture after cold boot's fmode takes Status as it is.

Paris reads slice 0 of a WTL3132's captures as FPEX, slice 1 as the zero
flag and slice 2 as FPCN [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3132/f6101/wtl3132-vp-macros.lisp`], and its
comparisons depend on that order [`wtl3132-uc.lisp`]; the WTL3164 code
reads slices 1 to 4 as that chip's status bits 0 to 3
[`mi-w64-pipes.lisp`]. TMC's documents put the WTL3132's FPCN on status
pin 0 and its zero output on pin 1, and leave pins 2 and 3 unconnected
[VAS87 p. 3; CMIS p. 37]: if the lines took the pins in order on both
boards, Paris would read FPCN as the zero flag. The model follows the
1991 code and gives the unconnected lines 0 (`wtl3132-status-wiring`;
manual §6.3; research survey §44, finding 5). No source gives the
decoding into lines 5 to 12, which read 0 for every FPU
(`sprint-decoded-status`). The routines that test captured bits read
slices 0 to 4 at most, while time sharing's save and a diagnostic copy
slices 5 to 12 to memory (research survey §44, finding 5), so the
reading is recorded rather than stopped. Each reading is recorded where
a slice that depends on it is read after the section's first status
capture, which the control state keeps as the bit `captured`.

A capture also takes what the FPU's lines rest on, which
`fpu_status_lines()` returns with them (`design-fpu.md` §7.1): it
records `fpu-power-up-zero` when a line reads a class its section has
not written, the WTL3132's flags or mode or the WTL3164's status code,
and on a WTL3164 `wtl3164-status-lines` when the code landed more than
one word before. A word that captures nothing records
neither.

**Capture timing.** A capture takes the lines as they stand at the end
of the previous cycle. The WTL3132's flags change at the start of an
instruction's fourth cycle and hold for one cycle [WTL3132 p. 28,
Fig. 34a], so a capture in word w + 4 takes the flags of the instruction
issued in word w, the latency TMC's pipes use [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-fpu-pipes.lisp`]; the WTL3164's status is captured at
w + 3 (`design-fpu.md` §6.2).

### 6.7 Check bits, errors and outputs

**Check bits on stores.** Each half of a word SPRINT stores carries the
processor chips' ECC check bits of that half, `ecc_check_bits()` of its
16 bits (`design-array.md` §5.5; `sprint-check-bits`). SPRINT has six
check-bit pins per half, each half's check bus joins the ECC pins of the
processor chip on that half [ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`, the pinout; VAS87
p. 3], it checks its loads with the same code, and the 1991 code has the
chips load SPRINT-driven lanes, and SPRINT latch chip-driven lanes, in
ECC mode (research survey §44, finding 10). Manual §5.5 states the
reading as an inference, and manual §22, question 20, keeps open who
drives the bits; the model needs only the code they carry. The part
computes no check bits: its action declares `ecc_check_lanes` and the
array derives them (invariant I7).

**Checks on loads.** For each half h of a word SPRINT latches from the
lanes, by an MB write or a SPRINT-RUG write with MB-ENABLE, with D the
half's data lanes and K its check lanes, the syndrome is s = K XOR E(D),
which `array_step_node_words()` gives for the lanes whoever drove them:

| s | Data used | Status |
|---|---|---|
| 0 | D | unchanged |
| the column of data bit i, E(1 << i) XOR E(0) | D with bit i inverted | SBE-h set; syndrome h := s |
| one bit set | D | SBE-h set; syndrome h := s |
| anything else | D | SBE-h and DBE-h set; syndrome h := s |

[ARC61 tape 2, cm-optional `diagnostics/sprint/f6100/ecc-tests.sbin4`,
the single-bit and double-bit tests; `defs/beta/f6101/ecc.lisp`;
`find-cm-error.lisp`, which decodes SPRINT's syndromes with the chips'
table.] The ten odd-weight syndromes that match no column count as
uncorrectable, as for the chips (`design-array.md` §6.6). Flags and
syndromes are recorded whatever the enables and are sticky
[`ecc-tests.sbin4`, the sticky-syndrome test; VAS87 p. 10]. A later
error sets its flags and replaces its half's syndrome, the halves are
independent, and a SPRINT-RUG write with MB-ENABLE checks its word as an
MB write does (`sprint-load-check`). SPRINT has no parity mode: no field
selects one [`sprint-chip-specification.sbin4`], and TMC's routine that
sets the error mode skips SPRINT's error enables when the machine runs
in parity mode [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-interface.lisp`].

**VP-ERROR and FLOAT-EXCEPTION.** VP-ERROR is set by an ISOP that uses a
bad address in a selected SPRINT, and by nothing else [VAS87 pp. 11, 13;
`indirect-address.lisp`]. FLOAT-EXCEPTION is set by an SOP with SB-WE
whose captured line 0, FPEX as the board wires it (section 6.6), is 1,
when configuration bit 6 (SIGNAL-FLOAT-EXCEPTION) is set [VAS87 p. 10;
ARC61 tape 2, cm-optional
`diagnostics/sprint/f6100/status-transposer-tests.sbin4`]; on a machine
without FPUs line 0 reads 0, so no capture sets it. Both are sticky
until a SPRINT-RUG write of register 3 clears them [VAS87 pp. 10-11].
Under SIGNAL-FLOAT-EXCEPTION line 0 decides the flag, set or not, so
the one function that turns a captured line 0 into FLOAT-EXCEPTION
records the reading the line rests on (section 6.6):
`wtl3132-status-wiring` on a WTL3132 board, `fpu-absent-inputs` without
an FPU, nothing on a WTL3164, whose FPEX is sourced.
An SOP forms each node's status once: the load check over it where the
word loads, then FLOAT-EXCEPTION where its capture detects the
condition. One status effect carries the result for the range, added
only when the word loads or some node's capture detects the condition,
so a word that does neither leaves register 3 and its written bit
untouched.

A word *detects* a condition in a node when its own check sets the
condition's flag there: a load check that finds a single-bit or
double-bit error, a selected ISOP's bad address, or a status capture of
FPEX under SIGNAL-FLOAT-EXCEPTION, whether or not the flag was set.

**Outputs.** With the configuration as it stands after the word:

```text
error  = ERROR-EN and ((ERR-ON-SBE and an SBE detected in this word)
                    or (ERR-ON-DBE and a DBE detected in this word)
                    or (ERR-ON-VP  and a VP error detected in this word)
                    or (ERR-ON-FE  and a float exception detected in this word))
global = GLOBAL-EN and (VP-ERROR or FLOAT-EXCEPTION), in SOP and ISOP words
```

The error output strobes once per detection, under ERROR-EN and the
condition's own enable [VAS87 p. 10]; the global follows the sticky VP
and float-exception bits in SOP and ISOP words under GLOBAL-EN alone
[VAS87 pp. 11-13]. The error joins the CM error line of the node's
section half in the detecting bundle, as a chip's error pin carries its
bundle's errors, through `array_raise_error()` with the part error code,
which enters no chip's error register [VAS87 p. 10; BETA pp. 21, 29;
`find-cm-error.lisp`, which reads SPRINT's status separately]. The
global joins the half's late global line, which the global sample takes
three cycles after the SPRINT word, one more than a STORE's
(`design-array.md` §6.10). Inference `sprint-outputs` covers the strobe,
which the 1991 material cannot tell from a level held in SOP and ISOP
words, and the late global's latency (research survey §44, finding 11).

**Written bits.** A class of part state is written in a block when an
operation has loaded it in every node of the block since power-up
(invariant I12). SPRINT has no reset pin and no source gives its
power-up contents [same specification, the pinout], so a read of a
SPRINT class unwritten in some block of the range records
`sprint-power-up-zero`. The FPU's classes are written section-wide, and
a read of one its section has not written records `fpu-power-up-zero`
from the section's one set of bits in the FPU control state
(`design-fpu.md` §5.2), so every shard count records it at the same
cycle.

### 6.8 Time: the section clock and settling

**The clock.** The part's time in a section is the section's count of
clocked bundles c (`array_step_section_clock()`, section 7.2). An FPU
stage with clock t takes effect at the end of cycle t, so the word at
t + 1 sees it: a register or temporary result with its flags, or a
store's word on the float bus in cycle t + 1. SPRINT's addresses in
flight sit in the indirect pipeline with the clock they land at.

**Settling to c.** When the part acts at clock c in a range settled to
s ≤ c, it lands in RAS/CAS the address in flight if it is due by clock
c − 1; calls the FPU model's settle to c (`design-fpu.md` §6.5), which
applies the results due before c and the FPU's rule for the cycles in
which the part did not act; and sets the settled clock to c. Addresses
and FPU stages touch disjoint state, so their order does not matter.
The cost is one pass over at most one address and the FPU's 14 stages
and at most two instruction steps over the range's nodes; the
number of bundles since s does not enter, which lets the array skip
idle bundles in constant time (`design-array.md` §6.15).

**Why it equals stepping (invariant I5).** An eager model lands, in each
cycle t from s to c − 1, the addresses due and steps the FPU, and does
nothing else, since a bundle the part does not act in carries no SPRINT
operation and no FPU field. An address lands at its clock whenever
settling reaches it, and the FPU model's settle equals stepping it
cycle by cycle (`design-fpu.md` invariant I4).

**Records.** Settling records no inference and raises nothing. An
instruction records the readings its operands and result rest on in the
receive of the dynamic word that decides it, in which the part acts
under both settings; a cancelled instruction records nothing. So lazy
and eager runs record the same entries at the same cycles, and in
strict mode stop at the same bundle.

**Canonical state.** The part's canonical state between bundles c − 1
and c is its state settled to c: the addresses due by c − 1 landed in
RAS/CAS, later ones in flight, and the FPU settled to c, which
`design-fpu.md` §6.5 defines (every result with clock at most c − 1
applied, a drive with clock c − 1 kept for word c's bus, the WTL3132's
instruction of cycle c − 1 pending, later stages kept).

**Readers settle through one funnel.** The part's `settle` hook settles
every range of every section to that section's count of clocked
bundles, which the array passes it; it runs between bundles, never
during a step, changes no canonical value and does nothing the second
time. Its one caller is the array's funnel, `array_part_settled()` and
`array_part_settled_at()` for a view, which calls it before handing the
part out (`design-array.md` §7.8). Every reader of canonical state takes
the part from that funnel: the snapshot writer, the state digest and the
engine comparison through the part's state hooks, and `sprint_read()`
and `sprint_transposer()` through a view (section 7.1). No reader takes
a part pointer any other way, so none can see a representation that
lags the canonical state, after bundles the part did not act in or
after the array skipped idle bundles in constant time. Settling writes
only the part, never the array, so the view stays `const`.

**The reference.** With `sprint-lazy` off, the part declares an internal
action in every bundle and settles each cycle: the eager model, against
which the differential suite compares canonical states after every
bundle (section 11.4).

### 6.9 The FPU models

The part runs each node's FPU through the model of the configured type,
the WTL3132's or the WTL3164's, behind one interface, `src/fpu/fpu.h`
(`design-fpu.md` §7.1). A machine without FPUs has no model: the FPU
fields act on nothing, no FPU drives the float bus and the status lines
read 0 (section 6.6). The model owns the FPU's rules; the part owns the
storage, the clock and the order of the calls:

| Where | The part | The model |
|---|---|---|
| decode | builds the slot and the action; asks `fpu_may_stop()` (section 6.1) | says whether a dynamic word may stop in the receive |
| settling | lands SPRINT's addresses; calls `fpu_settle()` to c (section 6.8) | applies its results due before c and its rule for the cycles in which the part did not act |
| receive, before SPRINT's operation | calls `fpu_bus_drive()` and `fpu_status_lines()` | gives each node's word on the float bus in word c, if a store's data is due, and its status outputs as they stand at the end of cycle c − 1 |
| receive, after SPRINT's operation | calls `fpu_word()` with the decoded FPU fields, each node's float-bus word and who drove it | latches the fields, decides or issues, forms and schedules; writes its loads into its load list and its results and stores into their stages; records its readings; raises its stops |
| commit | applies its effects, calls `fpu_commit()`, installs the next control state | on a WTL3164 applies the results landing at the end of the word, then installs its loads |
| discard | drops the effects, the load list and the next control state | nothing |

The bus word `fpu_word()` receives is the one section 6.6 defines:
SPRINT's word in an SOP that reads a device onto the float bus, the
model's own drive otherwise, and all ones when neither drives it; the
part passes who drove it, so the model can record the bus readings for
its loads. SPRINT's FB write latches the same word, and a status
capture takes the lines `fpu_status_lines()` gave, so SPRINT and the
FPU see one bus and one set of lines in every word.

The model reaches only what the range view `fpu_range_t` gives it: the
range's FPU node arrays, the current and next FPU control state, its
load list, the step, for its records and its stops, the part's action,
and the configuration. It never reaches the array, memory or SPRINT's
own state. Node locality (invariant I1), the two phases
(invariant I2) and equal control (invariant I4) therefore hold for the
model by the same construction as for SPRINT, and SPRINT's rules and the
Weitek parts' rules change independently.

The issue hook narrows the part error without asking the model: a
status capture can detect a floating-point exception only on a machine
with FPUs, and the enables are SPRINT's (section 6.11). The model's
FPEX output reaches SPRINT's status register only through a capture
(section 6.7).

**Floating-point operations.** `fpu_word()` returns how many
floating-point operations each FPU of the range performs in the
instruction the word executes: 0, 1 or 2, by the table of
`design-panel-page.md` §5.4, which each model computes where it decides
what executes, so an instruction the model does not execute counts
nothing (`design-fpu.md` §7.1). The receive keeps the number with the
range's pending effects (section 5.3); `sprint_commit()` adds it times
the range's node count to the part's slot for the range's first block,
`fpu_operations[first_block]`, as it applies the rest, and
`sprint_discard()` drops it with them, so a step that stops counts
nothing. The slots, one `uint64_t` per 1,024-processor block, are
counted by cm2 and not state (design D37): allocated and charged with
the part, outside its schema (section 5.5), so no snapshot, digest or
comparison of state reaches them, and read by no step. A shard commits
only its own blocks, so the shards write disjoint slots, and the drain
before every read orders their writes before it; the slots of a
section sum to the same total however shards divide it.
`sprint_read_fpu_operations()` sums a section's slots through a view
(section 7.6). The count is the same with every fast path on and off:
an instruction is decided or issued only in a word with FPU fields, in
which the part acts under both settings of `sprint-lazy` (section 6.8,
"Records"), and the transfer fast paths and `fpu-host` equal their
references in the words that decide and issue (sections 6.10, 6.11;
`design-fpu.md` §6.4).

### 6.10 Transfer fast paths

Two fast paths speed up SPRINT's transfers, each defined as equal to the
per-node reference loop of section 6.3 and registered with an off switch
(section 7.7). Neither changes what a transfer records: the inferences
and written bits come from the same function on both paths.

**`sprint-uniform-pointer`.** A transposer access in a block where every
node's accessed pointer is equal moves the block's 32 words at once: an
MB write at pointer p copies the block's 128 bytes of the memory row into
row p of the block's 32 nodes, an FB write copies the 32 float-bus words,
and a pointer control updates 32 equal pointers. Uniformity is derived,
never kept: the receive compares the block's 32 pointers, two 16-byte
comparisons, before each access, so no restore, register write or
pointer control can leave a stale fact. A block whose pointers differ
takes the reference loop.

**`sprint-column-cache`.** The reference builds each node's column word
from its 32 rows with `sprint_column()` (section 7.1), about 5.2 to 5.5
ns per node, while a 32 x 32 transpose of a whole transposer, nodes in
NEON lanes, costs 14.4 to 16.1 ns per node, the price of three column
reads (host measurements §9). TMC's routines read all 32 columns of a
transposer after writing its rows (sections 3.3, 6.13), so the cache
transposes once and serves the reads from the result:

- one function writes transposer rows, and it clears the block's
  `column_valid` bit for the transposer;
- a column read in a block whose bit is clear fills the block's cache for
  the whole transposer and sets the bit; that function is the only
  setter;
- a read in a block whose bit is set copies the column from the cache.

The bits are derived state: restore clears them, and snapshots omit them
(invariant I11). A program that alternates one row write with one column
read pays a fill per read, three times the reference's cost.

### 6.11 Sharding and narrowed marks

**Sharding.** Every SPRINT action is node-local (invariant I1), so a
SPRINT bundle is eligible for the array's parallel path whenever the
array's own conditions hold: its marks say it cannot stop, and it writes
no per-node row (`design-array.md` §6.13). Each shard calls the part's
hooks for its own blocks, and the part computes everything a range needs
from the range's own nodes and the control state of its first block:

- the FPU's arithmetic, reference or fast path, runs on the shard's
  thread; SoftFloat's state is thread-local and each wrapper sets it on
  every call (`design-fpu.md` §6.3), and the fast path sets and
  restores the thread's floating-point controls (`design-fpu.md`
  §6.4);
- settling writes the range's nodes and every block of the range, so each
  shard settles the blocks it owns;
- the effect buffer is indexed by node and the next control state kept
  per block, so shards write disjoint memory;
- the error and late global go into the shard's partial outputs through
  the step, and the step driver ORs them per section half after the
  barrier (`design-array.md` §6.13);
- the inferences a shard records go into its slot, and the driver keeps
  the earliest cycle, so the order of shards does not matter
  (`design-array.md` §7.4).

A range computes the same control state whatever its blocks (invariant
I4), so results do not depend on the shard count.

**Narrowed marks.** SPRINT declares the part error in every word that
can detect a condition (section 6.1), and in a floating-point loop most
SOPs can: every load from memory and every status capture. Left as
declared, each would carry `may_raise_error`, the sequencer would
inspect the array within three cycles of each one, and no run of
floating-point work would reach the parallel path (`design-sequencer.md`
§6.14). The part's issue hook narrows the declaration from what the
error formula can yield.

The error output of a node is 1 only when the word detects a condition
there and ERROR-EN and that condition's enable are set after the word
(section 6.7). Each condition has one detector:

| Condition | Enable | Detector | Can it fire in this cycle? |
|---|---|---|---|
| single-bit memory error | ERR-ON-SBE | a load check (section 6.7) | the action loads the lanes and the array's fact says the lanes may fail a check |
| double-bit memory error | ERR-ON-DBE | a load check | the same |
| VP error | ERR-ON-VP | a selected ISOP (section 6.5) | the action is an ISOP |
| floating-point exception | ERR-ON-FE, with SIGNAL-FE | a status capture (section 6.7) | the action captures status and the machine has FPUs |

The table has one row per error enable of register 4, a layout the
hardware fixes; the implementation indexes it by the enables, with a
static assertion that ties it to the register layout in
`sprint_instr.c`. Each block keeps one derived byte, `armed`, bit i set
when some node of the block has ERROR-EN and row i's enables set. The
one function that writes a node's configuration register recomputes the
byte, for the commit of a register-4 write and for restore alike.

The load check's row asks the array, not the part, whether the lanes may
fail: `array_issue_facts_t.lanes_may_fail_check` is the test the array
uses for the chips' own memory-check mark, true when parity mode is
possible on some chip of the section, when the cycle's rows may hold a
deviating word, or when a part may drive the lanes (`design-array.md`
§7.3). The array knows every driver of the lanes, the chips' stores and
register reads in parity mode and ROUTE among them, so the part lists
none, and a driver the array adds is covered without a change here.

At issue, for each clocked section whose action declares the part error,
the hook keeps it when either holds:

1. the action declares `arms`, or a queued bundle does;
2. some block of the section has a condition `armed` whose detector the
   table says can fire in this cycle.

*Queued arming.* Only a SPRINT-RUG write of register 4 changes the
enables, and its decode declares `arms`. The array counts such bundles
per part, over the machine, from issue until they execute or are
discarded, as it counts queued status writes for parity, and passes
whether the count is nonzero (`design-array.md` §7.3).

*Why the mark is never narrower than the truth (invariant I7).* Suppose
bundle k raises the part error in node n. Then k detects some condition
i in node n, and after k node n has ERROR-EN and i's enable set. The
enables change only by a register-4 write, which declares `arms`, and by
a restore, which rebuilds `armed` before any issue. If k declares `arms`,
or such a bundle was queued at k's issue, rule 1 kept the error.
Otherwise the enables after k are those committed at k's issue, and
`armed` had bit i in n's block. Since k's detector fired, its condition
held: a load check finds an error only in lanes whose check bits are not
the ECC of their data, which the array's fact admits whenever any driver
or stored word can produce them; a VP detection needs an ISOP; a float
exception needs an FPU. So rule 2 kept the error.

After cold boot, register 4 arms only the double-bit condition (section
6.12), so on clean memory in ECC mode no SOP keeps its error and
floating-point loops run ahead and in parallel; an armed floating-point
exception makes every status capture keep it, which the 1991
float-global routines avoid by clearing ERR-ON-FE while they set
SIGNAL-FE [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3132/f6101/wtl-float-globals.lisp`]. Narrowing is
the fast path `sprint-narrow-marks`; with it off every action keeps
every error it declares. A mark only steers where work runs, so the two
settings give the same results, records and modeled time.

### 6.12 Cold boot, worked through

This section follows `coldboot-paris`'s SPRINT and FPU work (manual
§16.4, steps 6 to 8, which lists them) on the first target machine, an
8,192-processor CM-2 without FPUs, and notes where a machine with FPUs
differs.

**Reset, configuration and device clear.** SPRINT-RUG writes, each fed
through the bypass by LBL and LBH, reset registers 9 to 0 and configure
register 4, and two read-modify-writes of register 4 read it through a
SPRINT-RUG read and a bypass store that the host reads; the store
carries SPRINT's check bits, so the host's read finds a clean word. MB
writes from a cleared 32-word block load the bypass, the condition
register, the status transposer and transposers A to C, which sets the
written bits of every class they name before anything reads it
(invariant I12).

**The revision probe.** A SPRINT-RUG write puts 0xFFFFF in register 5,
and a read stores it as one slice. Version 1 drops bits 19:15 under its
write mask (section 6.4), so the load-load-stores that compare the slice
with 0xF8000 leave a nonzero global exactly on version 1, and
READ-SAVED-GLOBAL answers from the configured version.

**The FPU probe** on a machine without FPUs:

1. The WTL3132 test's bypass round trip loads the bypass with 1,234,567
   and drives it on the float bus in the word of its dynamic load; the
   FB write two words after the dynamic store latches the bus, and an MB
   read stores the bypass. Nothing drives the bus at the latch, so the
   bypass takes all ones (`float-bus-undriven-ones`) and the comparison
   fails, as it does again for 1,233,567.
2. The WTL3164 test latches the undriven bus twelve times, and the
   twelve words of all ones match none of the three mode words
   0x48000000, 0x01000000 and 0x28000000.
3. Both tests fail, so `coldboot-paris` takes the "mixed" row of its
   table: neither FPU flag, its mixed-types flag and a warning (manual
   §16.4).

Any reading under which the undriven bus keeps one value across the
latches gives the same answer, since one value cannot match two
different constants. A reading under which the bus holds the last word
driven on it does not: the round trip then returns the word SPRINT drove
two words before the latch, the WTL3132 test passes, and the answer is
WTL3132. So the answer plan gate G2b expects, the configured revision
and "mixed", rests on `float-bus-undriven-ones` (manual §22, question
16; section 16.3).

On a WTL3132 machine the round trip comes back intact, the WTL3164
test's dynamics decode as WTL3132 loads (`wtl3132-reserved-op`,
`design-fpu.md` §6.1) while nothing drives the bus at SPRINT's latches,
and the answer is WTL3132. On a WTL3164 machine the WTL3132 code's
dynamics load X from the bus, the WTL3132 test's latches find an
undriven bus, and the WTL3164 test reads back the three mode words: the
answer is WTL3164. Nothing in the probe can stop on either machine. The
WTL3132 code's statics have bit 8 clear, so on a WTL3164 they are FUNC
0 to 15, and the probe's are FUNC 8 and 11 with every select 0, a
concurrent DFMUL and DFADD and a DFMUL: listed rows, never MONADIC, so
none of the WTL3132 code's words is a status or code register transfer
(research survey §62.3). The WTL3164 test's status loads carry cold
boot's constants, the same in every node, which select the modeled
timing (`design-fpu.md` §6.2). The probe test of section 11.3, item 2,
runs the probe on both machines.

**The error mode and the router.** The reset, configuration and device
clear run again, with transposer D on version 2, and a WTL3132 machine
gets its set-up again, mode 0x5B8 included. Step 7 leaves register 4
with error reports enabled, the double-bit and floating-point exception
conditions enabled and the floating-point exception signal off, so only
the double-bit condition is armed. It builds the chip-wise self and NEWS
addresses with the Paris constant routine and a transpose through
transposer A, whose first column store follows its last row load in the
next word and records `sprint-turnaround`; the routine stores that
column again over the same destination, so the addresses do not depend
on the rule (research survey §36, finding 5). Step 8 sets SPRINT up for
the router: the VP base, scratch address and size, pointer 0 and
configuration bit 11, then clears transposers A and B. The router's own
initialization routine issues no SPRINT word (research survey §44,
finding 15).

### 6.13 The Paris constant and the processor read

Two Paris routines stop at SPRINT in the integer spike (research survey
§34, finding 3). Both run inside the cold-boot subset.

**MOVE-CONSTANT-ALWAYS** puts a 32-bit constant K in a field of every
processor. LBL 0 and a SPRINT-RUG write of register 5 make transposer
B's pointer zero; LBL and LBH load K into the bypass; an SOP stores the
bypass at a scratch address, so processor c of each node holds bit c of
K there; 32 MB writes with post-add copy that slice into every row of
transposer B; and 32 MB reads with post-add store column p at the
field's address plus p. Column p's bit r is bit p of row r, which is bit
p of K, so every processor's field holds K, the documented result
[PARIS60 pp. 374-375]. Had reads returned rows, processor r would hold
bit r of K in every bit of its field, so the result pins that writes
fill rows and reads return columns.

**PHYSICAL-UNSIGNED-READ-PROCESSOR-N** reads one processor's field.
Thirty-three MB writes into transposer A, one with post-clear and 32 with
post-add, leave the field's slices in rows 0 to 31; LBL and a SPRINT-RUG
write of register 5 make the processor's index within its node transposer
A's pointer; an MB read stores column p, whose bit r is bit r of
processor p's field; and two READs bring the selected node's word to the
host. Processor 37, the spike's target, is processor 5 of node 1, and
the documented result, the named processor's field [PARIS60 p. 482],
0x001233 for the spike's operands, pins that memory-bus bit c is
processor c of the node, the even chip's pins in bits 15:0.

Both routines start from whatever SPRINT holds. After the spike's subset
of cold boot, which leaves SPRINT at power-up, the pointer register and
the bypass's high half are read before any write and record
`sprint-power-up-zero`; after a full cold boot nothing is read unwritten.

## 7. Interfaces

### 7.1 The part's API and hooks

`src/sprint/sprint.h` is the part's whole interface to the rest of
libcm2:

```c
typedef struct sprint sprint_t;		/* private to sprint.c */

/* What the part is created with; constant for the machine's life. */
typedef struct sprint_config {
	cm2_sprint_t		version;	/* configuration key sprint */
	cm2_fpu_t		fpu;		/* configuration key fpu */
	uint32_t		nodes;		/* processors / 32 */
	uint32_t		blocks;		/* 1,024-processor blocks */
	uint32_t		sections;	/* 1, 2 or 4 */
	uint32_t		memory_bits;	/* bits per processor */
	bool			fpu_model;	/* the FPU models are built */
	bool			isop_model;	/* ISOP and the rows hook are */
	cm2_fastpath_set_t	fastpaths;	/* the machine's set */
} sprint_config_t;

/*
 * The part's hooks, for cm2_array_params_t.part_ops (7.2): the step's
 * hooks, settle, and the state hooks of the part interface, all static
 * functions of sprint.c over its generated code (5.5; design-snapshot.md
 * 5.4). The array calls settle only from array_part_settled(), encode
 * and differs only on a part that function has settled, and
 * restore on a part fresh from sprint_create(), with the restored
 * counts of clocked bundles (design-array.md 7.8).
 */
extern const cm2_array_part_ops_t	sprint_part_ops;

/*
 * The configuration of the machine params describe: the version and FPU
 * type given, the sizes from params, the models this build has and the
 * machine's fast paths. Validates params as cm2_array_create() would.
 */
cm2_status_t	sprint_config_of(const cm2_array_params_t *params,
		    cm2_sprint_t version, cm2_fpu_t fpu,
		    sprint_config_t *config, cm2_error_t *error);

/*
 * Whether this build models a configuration: the one definition of the
 * refusal of section 1.5, which sprint_create() applies and the machine
 * asks before it installs the part. False, with CM2_ERR_UNSUPPORTED in
 * error, for a configuration that needs a model the build lacks.
 */
bool		sprint_config_supported(const sprint_config_t *config,
		    cm2_error_t *error);

/*
 * Create the part for a machine of config's variant: every node at
 * power-up, the block facts, the caches and the effect buffer, all
 * charged to budget in full (section 5.5). Fails with
 * CM2_ERR_UNSUPPORTED for a configuration sprint_config_supported()
 * refuses, CM2_ERR_INVALID for sizes no machine has, CM2_ERR_BUDGET, or
 * CM2_ERR_NOMEM when the host refuses memory the budget allowed,
 * leaving nothing allocated and the budget unchanged.
 */
cm2_status_t	sprint_create(const sprint_config_t *config,
		    cm2_budget_t *budget, sprint_t **sprintp,
		    cm2_error_t *error);

/* Elements of the canonical state, by the paths of 7.5, and values. */
typedef struct sprint_assignment {
	char		path[SPRINT_PATH_MAX];
	uint32_t	indices[SPRINT_PATH_INDICES];
	uint64_t	value;
} sprint_assignment_t;

typedef struct sprint_init {
	const sprint_assignment_t	*assignments;
	size_t				 count;
} sprint_init_t;

/*
 * Create the part as sprint_create() does, then set it, before it is in
 * any array, to its power-up state with init's assignments applied in
 * order: the saved form of that state goes through sprint_restore() with
 * every clock 0, its buffer charged to budget while it exists (7.5). A
 * part in an array is never changed this way. Fails as sprint_create()
 * does, with CM2_ERR_INVALID naming the path for an assignment
 * sprint_read() would refuse or a value outside its field, or naming the
 * element or relation for a state the restore refuses, and with
 * CM2_ERR_BUDGET or CM2_ERR_NOMEM for the form; on every failure it
 * creates nothing and leaves the budget unchanged.
 */
cm2_status_t	sprint_create_initialized(const sprint_config_t *config,
		    cm2_budget_t *budget, const sprint_init_t *init,
		    sprint_t **sprintp, cm2_error_t *error);

/*
 * Release the part and the charge it took from its budget; NULL is
 * allowed. The budget must outlive the part, which keeps a pointer to
 * it.
 */
void		sprint_destroy(sprint_t *sprint);

/* Make the part the modeled SPRINT of the array params describe. */
void		sprint_install(sprint_t *sprint, cm2_array_params_t *params);

/*
 * The word a column read at pointer p returns: bit r is bit p of
 * rows[r], p taken modulo 32. Every column read of the part equals it,
 * the column cache included, and readers outside the part, such as the
 * router's oracle (section 7.9), call it instead of restating it.
 */
uint32_t	sprint_column(const uint32_t rows[32], uint32_t p);

/*
 * The readers below run between bundles, at a rest point, never during
 * a step. Each takes the part from array_part_settled_at(view), which
 * settles it first (6.8), so it reads the canonical state, and fails as
 * that function does: CM2_ERR_INVALID for a stale view or a machine
 * without a modeled SPRINT. None records anything.
 */

/*
 * One element of the canonical state, by the schema path of 7.5 and the
 * element's indices, as the saved form holds it. CM2_ERR_INVALID for a
 * path the schema's tables do not give, an index past its count, or an
 * element past its live count, such as the FPU model the machine lacks.
 */
cm2_status_t	sprint_read(const cm2_array_view_t *view, const char *path,
		    const uint32_t *indices, uint64_t *value,
		    cm2_error_t *error);

/*
 * The 32 rows and the pointer of transposer t (0 to 3, A to D) in node
 * n. CM2_ERR_INVALID for a node beyond the machine's, t above 3, or
 * t = 3 on version 1.
 */
cm2_status_t	sprint_transposer(const cm2_array_view_t *view,
		    uint32_t node, uint32_t t, uint32_t rows[32],
		    uint32_t *pointer, cm2_error_t *error);

/*
 * Whole elements of the canonical state as the saved form holds them:
 * node n's, section s's control and block b's written bits.
 * CM2_ERR_INVALID for an index beyond the machine's.
 */
cm2_status_t	sprint_node_state(const cm2_array_view_t *view,
		    uint32_t node, sprint_node_t *element, cm2_error_t *error);
cm2_status_t	sprint_control_state(const cm2_array_view_t *view,
		    uint32_t section, sprint_control_t *element,
		    cm2_error_t *error);
cm2_status_t	sprint_block_state(const cm2_array_view_t *view,
		    uint32_t block, sprint_block_t *element,
		    cm2_error_t *error);

/*
 * The saved form of the canonical state, the encode hook's function:
 * the generated encode of the part's root owner. sprint_saved_max_bytes()
 * bounds the form for the machine's context, which it reads alone.
 */
cm2_status_t	sprint_save(const cm2_array_view_t *view,
		    const cm2_schema_writer_t *writer, cm2_error_t *error);
size_t		sprint_saved_max_bytes(const sprint_t *sprint);

/*
 * Whether every block of each section holds equal control (I4), and
 * every block's arming summary is what its nodes' enables arm (6.11).
 * It compares the blocks as they stand, which settling never makes
 * unequal, so it settles nothing and takes the part as const.
 */
bool		sprint_check_control(const sprint_t *sprint);

/*
 * Restore the part, fresh from sprint_create(), from a saved form, with
 * clocks[s] each section's restored count of clocked bundles: the
 * restore hook's function, described below. After a failure the part
 * holds a partial state, and the caller discards the machine (decision
 * D13).
 */
cm2_status_t	sprint_restore(sprint_t *sprint, const uint64_t *clocks,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
```

The machine creates the part with the array (`src/core/machine.c`) and
passes it as the array's `part_self` for `CM2_ARRAY_PART_SPRINT`, and
its `sprint_config_t` as `part_config`. `sprint_part_ops` declares a
`config_size` of `sizeof(sprint_config_t)`, so the part's decode reads
the copy the array makes at creation (`design-array.md` §7.2). The
array's snapshot section, its state digest, the engine pairs and the
test-program runner reach the part's state only through the state hooks,
on a part the array's funnel has settled, and every other reader only
through the readers above, so none of them can read a section that
is not settled.

The state hooks: `settle` settles every range of every section to its
clock (section 6.8); `encode` and `differs` run the generated encode
and comparison of the root owner (section 5.5), the comparison
returning the first difference's path; `restore` builds the
context from the configuration and the restored clocks, runs the
generated checked restore, which compares the parameters, parses each
element and runs the relations of section 5.5, rebuilds the block
facts that are not state, and returns `CM2_ERR_MISMATCH` or
`CM2_ERR_INVALID` naming the field or relation, after which the caller
discards the machine (decision D13); `layout` gives the root owner's
generated layout lines, a property of the build (decision D28); and
`max_bytes` the generated bound of the saved form for the machine's
context.

The step's hooks, against the contract of `design-array.md` §7.2:
`decode` fills the slot and the action from the fields and the
configuration (invariant I3); `issue` narrows the declared errors from
the block bytes and the array's facts and changes nothing (section
6.11); `rows` gives each node's row for an ISOP, recording
`memory-address-alias` through the step for each node whose lines it
reduced, on the serial path before the drives (section 6.5); `drive`
writes the data lanes of each node's two chips into the part's drive
slot; `receive` settles, computes the effects and the next control
state, runs the FPU model, updates status, raises the outputs and
records, in the order of section 6.2; `commit` applies the range's
effects, the FPU model's loads and the next control state and updates
the block facts; `discard` drops them; `idle` returns true. Every hook
indexes node state only by the nodes of its range, and the part's reach
is `CM2_ARRAY_REACH_OWN_SECTION`.

### 7.2 What the array gives the part

`design-array.md` defines these for every part (§§5.2, 5.6, 6.6, 6.10,
7.2, 7.3); SPRINT is their first user:

- **Action members.** `ecc_check_lanes`, check lanes the resolver derives
  as the ECC of the action's data lanes; `node_rows`, memory at the
  part's per-node rows; `arms`, the action may change what the part's
  issue hook reads; `late_global`, the action may drive the late global.
- **The part error code.** `ARRAY_ERROR_PART` in an action's `errors`:
  raised through `array_raise_error()`, it joins the error line of the
  chip's section half in the raising bundle, enters no chip's error
  register and passes no chip enable. A reserved error code reuses the
  error funnel, the marks and the validators as they stand, so the part
  needs no second error channel.
- **Hooks.** `issue`, which returns the declared errors a section can
  raise, from committed part state and `array_issue_facts_t`
  (`lanes_may_fail_check`, `queued_arming`); `rows`, each node's row for
  a `node_rows` action, on the serial path before the drives.
- **Step functions.** `array_step_section_clock()`, the bundles that
  clocked the range's section before this one; `array_step_node_words()`,
  the bulk form of `array_step_lanes()` that gives the range's node words
  and each chip's syndrome, the resolved check lanes XOR the ECC of the
  resolved data lanes, whoever drove them; and the funnel
  `array_part_late_global()`, which asserts the late global line of a
  chip's half for an action that declares `late_global`. Both of the
  packed engine's steps take the lanes' stored words from one function.
  In a bundle in which no clocked section drives or writes a memory
  lane, as an MB write beside a NOP, the one-pass step fills them
  before the part receives (`design-array.md` §6.12), so the part
  reads the same words through the same accessor on either step and
  needs no rule of its own.
- **The late global.** `late_global_lines` in each bundle's outputs,
  which the global sample of cycle M takes from bundle M − 3, beside
  bundle M − 2's global lines; the sample records `sprint-outputs` where
  the late lines are nonzero.
- **Clean stores.** `array_write_may_deviate()` holds no deviation for a
  whole-word write by an action that declares `ecc_check_lanes`, so
  SPRINT's stores leave rows clean for the chips' and SPRINT's own marks.
- **State hooks.** `encode`, `differs`, `restore`, `layout` and
  `max_bytes`, through which the array's snapshot section, its
  digest and the engine pairs reach a part's schema state
  (`design-snapshot.md` §5.4; `design-router.md` §7.1); `restore`
  receives the restored counts of clocked bundles.
- **Settling.** The `settle` hook and the funnel that alone calls it,
  `array_part_settled()`, with `array_part_settled_at()` for a part's own
  readers, so every reader of a part that settles lazily sees its
  canonical state (`design-array.md` §7.8).
- **The parts' enumeration** has no separate FPU part: the FPU fields
  belong to SPRINT (section 7.3).

### 7.3 Bundle fields and the microword's contract

`bundle_fields.c` lists SPRINT as the owner of `sprint_op`, `fp_instr`,
`fp_ld_stat` and `fp_dynamic`, and among the readers of `instr` (section
6.1). That listing serves the provenance recorders. The array's
bus-read rule reads each action's `reads_instr` instead, which the
decode takes from the operation's row of `sprint_instr.c` (section 6.1).
A field's owner decides which part's decode sees it and which
part's absence makes it act on nothing; with `fpu none` the part treats
the three FPU fields as acting on nothing. The microword's side,
`design-microword.md` §7.8, holds as written: the static latch takes
`fp_instr<8:0>` only in a word with `fp_ld_stat`, and the dynamic latch
takes `fp_instr<23:0>` only in a word with `fp_dynamic`. The FPU fields
get test-program names `fp-instr`, `fp-ld-stat` and `fp-dynamic`, and
SPRINT's INSTR layouts are one table, `sprint_instr.c`, which the decode,
the test-program syntax and the trace renderer read.

### 7.4 Configuration

No configuration key is added. Design §9.4's `sprint` (`version-1` or
`version-2`) and `fpu` (`none`, `wtl3132` or `wtl3164`) give
`sprint_config_t`'s `version` and `fpu`; the mixed populations §9.4
reserves stay refused. The processor count gives the nodes, blocks and
sections, and the build gives `fpu_model` and `isop_model`.

### 7.5 Test programs

The array's test-program format (`design-array.md` §5.8) has these for
SPRINT, in the same version:

- **Machine.** Keys `sprint` and `fpu`, with the configuration's values.
  A machine line that names `sprint` has the part, with `fpu none`
  unless `fpu` is given; one that does not has no SPRINT. A program run
  on a machine of another variant is refused (invariant I8).
- **Bundles.** `sprint-op` takes a number or `nop`, `sop`, `lbl`, `lbh`,
  `rug` or `isop`, and `fp-instr`, `fp-ld-stat` and `fp-dynamic` set the
  FPU fields. On a line whose chip opcode takes no INSTR field, `nop` or
  `read`, the SPRINT operation the line's unsuffixed `sprint-op` gives
  accepts its INSTR fields by the names of `sprint_instr.c`: `mb-dev`,
  `mb-pc`, `mb-rw`, `fb-dev`, `fb-pc`, `fb-rw`, `sb-we`, `sb-pc`;
  `even-odd`, `offset-dev`, `offset-pc`; `rug-reg`, `rug-rw`,
  `mb-enable`; `data`. Devices, pointer controls and directions take
  their names (`sink`, `bypass`, `status`, `ta` to `td`, `condition`;
  `nop`, `post-add`, `post-clear`; `read`, 1, SPRINT driving the bus,
  and `write`, 0). A `read` line with such an operation parses and
  renders, so a trace of any word reads back, and when it runs it stops
  with `bus-read-conflict`, the array's bus-read rule
  (`design-array.md` §5.2). With any other chip opcode the chip's INSTR
  names, or `raw`'s `instr=`, set the bits SPRINT reads, as in the 1991
  cube swaps.
- **Init and expect.** A target `sprint` takes a field path of the part's
  schema, the fields of nested owners joined by `.`, with the keys
  `node=`, `block=` and `section=` for the element of the root's array
  the path starts in, `index=` for an array inside it, and `value=`;
  the names come from the generated schema tables with each `_` written
  `-`, as every test-program name is, as in `node.rows`,
  `node.status-ptr`, `node.wtl3164.sr`, `block.written`,
  `control.last-word` and `control.fpu.mode`. A path is checked against
  the machine line's machine, so one through an FPU model the machine
  does not have is refused when the program is parsed.
  `init sprint` lines come before every other `init` line, every
  bundle and every `expect`, because the runner applies them together
  when it creates the part, with `sprint_create_initialized()` (section
  7.1), before `sprint_install()` puts the part in any array: it writes
  them into the saved form of the part at power-up and restores that
  through `sprint_restore()` with every clock 0, as a snapshot's part
  form restores. Because the change is part of the part's creation, no
  array, view or trace ever sees the part before it, and no bundle can
  have run. That one checked restore of the whole state makes the
  element checks and the relations of section 5.5 apply to what the
  lines build together, not line by line, and placing the lines first
  makes the text's order the run's. A refused line or state creates
  nothing; the runner then creates the part at power-up and reports the
  refusal once, at the first `init sprint` line. A budget or memory
  failure fails the run. A text trace cannot attach to the machine the
  lines change (section 7.6; `design-array.md` §5.9). `expect sprint`
  reads through `sprint_read()`.

The core of the Paris constant on one node (section 6.13):

```text
cm2-array-test 1
machine processors 32 memory-bits 64 chip beta sprint version-2
cite research survey 34; design-sprint-fpu 6.4, 6.13
nop sprint-op=lbl data=0x5678
nop sprint-op=lbh data=0x1234
expect sprint node.bypass node=0 value=0x12345678
nop sprint-op=sop mb-dev=bypass mb-rw=read addr=10 we-cntl=hi-lo
expect memory chip=0 row=10 data=0x5678
expect memory chip=1 row=10 data=0x1234
```

The store carries the chips' check bits (invariant I6), so a later
`loada addr=10` in ECC mode loads 0x5678 into chip 0 with no error.

### 7.6 Inspection, traces and snapshots

- **Inspection.** The native API's inspection and the tools read the
  part through `sprint_read()`, which takes it from the array's funnel,
  settled, and records nothing. `sprint_read_fpu_operations()` reads a
  section's count of floating-point operations (section 6.9), for the
  front panel's MFLOPS; its contract is `design-panel-page.md` §7.3's.
- **Traces.** The text trace renders SPRINT's INSTR fields by name and
  the FPU fields as numbers, with a comment decoding the WTL3132 or
  WTL3164 fields. A text trace starts from the state at attach only for
  the array's own items, so it refuses to attach to an array whose
  SPRINT is off its power-up state (`design-array.md` §5.9); the binary
  trace of `design-snapshot.md`, which starts from a snapshot, covers
  that case.
- **Snapshots.** The part's form rides in the array's section, after
  the canonical walk, through the state hooks: the writer takes the
  part settled from the funnel and runs `encode`, and the reader runs
  `restore` after the array's elements, with the restored clocks
  (section 5.5; `design-snapshot.md` §5.4).
- **Digests and engine pairs.** The array's state digest folds in the
  part's saved form through the encode hook, on the settled part, and
  the test-program runner folds it into a program's state digest after
  the array's, so every engine pair and every fast-path toggle compares
  the part's saved set, which is its compared set: none of its fields
  is transient.

### 7.7 Fast paths

The part registers five fast paths in `include/cm2/fastpath.h`, the
last on the FPU models' behalf:

| Name | What it does | Reference it must equal |
|---|---|---|
| `sprint-lazy` | settles only when the part acts (section 6.8) | an internal action in every bundle, settling each cycle |
| `sprint-uniform-pointer` | moves whole block rows when a block's pointers are equal (section 6.10) | the per-node loop |
| `sprint-column-cache` | serves column reads from a block's transposed copy (section 6.10) | `sprint_column()` on the rows |
| `sprint-narrow-marks` | narrows the declared errors from the armed state (section 6.11) | every action keeping every error it declares |
| `fpu-host` | computes in-domain lanes on the host's arithmetic (`design-fpu.md` §6.4) | the FPU's reference wrapper |

The harness runs every SPRINT and FPU test with all on, all off and each
off in turn. A host without NEON reports `sprint-column-cache` and
`fpu-host` unavailable (section 13).

### 7.8 Inference registry entries

Each labelled rule of section 16.2 is an entry of `src/core/inference.c`,
owned by this document and the section that states it; the FPU models'
entries are `design-fpu.md` §16.2's and are recorded the same way, from
the model's calls inside the part's receive. The part records an entry
through `array_record()` in the receive of the step whose result rests
on it, never ahead of the work (decision D7); in strict mode that call
raises `strict-inference`, and the stop discards the step
(`design-array.md` §7.4). Entries are appended to `cm2_inference_t` and
never renumbered. A unit test per entry exercises the rule and expects
the record.

### 7.9 The router

The router's SPRINT routines move message data between memory and the
router through transposer A [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/backward.lisp`, `sprint-router.lisp`;
research survey §44, finding 9]. In a get's backward pass, ISOPs gather
message words into transposer A's rows, and each bit step's
`TA-to-R-latch` word has SPRINT read transposer A onto the memory lanes
with post-add while the chips' RUG-NEWS loads R and cube-in from the
lanes. In delivery, a `store-to-TA` word has SPRINT latch the lanes a
chip STORE drives into transposer A, and ISOPs then scatter its columns.
These routines use ISOP, so they need the full model.

**The interface is the bundle's memory lanes.** The router reads no
SPRINT state and SPRINT reads no router state. They meet only on the
memory lanes of one bundle, which the array resolves in one function for
every driver and reader (decision D22): in `TA-to-R-latch` SPRINT's drive
hook supplies the data lanes and its action declares the check lanes as
their ECC; in `store-to-TA` SPRINT's receive latches the resolved lanes
through `array_step_node_words()` with the load check of section 6.7.
Both parts read the state before the step and the resolved lanes, so
neither needs the other's hooks, and the order of their hooks cannot
change a result. SPRINT's fields in these words share INSTR bits with
the chips' fields (section 6.1), so whatever else those bits encode for
SPRINT follows from the same decode with no case of its own.

**The oracle contract.** An oracle that predicts the router's input in
the backward pass forms each node's R word from the part's canonical
state, never from a restatement of the transposer: it reads transposer
A's rows and pointer through `sprint_transposer()` after a gather, and
the k-th `TA-to-R-latch` after it, counting from 0, is
`sprint_column(rows, k)`, since the gather leaves the pointer at 0, each
such word post-adds it, and no other word of the backward pass touches
transposer A between gathers [`backward.lisp`, `bwd-llsr` and
`bwd-do-petit-cycle`]. Registers read through `sprint_read()`. Both
readers take a view and the part from the array's funnel, which settles
it first, and record nothing, so an oracle that reads between bundles
changes no result and no record (section 7.1).

## 8. Compatibility and migration

Nothing cm2 writes holds SPRINT or FPU state except through this part,
so no data, file or user migrates. What the design sets:

- **The array's interfaces** of section 7.2, in `design-array.md` and
  `include/cm2/array.h`. The parts' enumeration has no FPU part: the
  FPU fields belong to SPRINT, so a bundle that uses them on a machine
  whose SPRINT is unmodeled stops naming `sprint`. Stops name parts by
  name, and no file cm2 writes holds a part's number, so no saved data
  depends on the enumeration. Each entry of the array's pipeline
  elements (`CM2_ARRAY_ITEM_PIPELINE`) holds the late global lines,
  `late_global_lines`, 0 in every bundle without a late global, so it is
  the same with or without SPRINT. Its layout is part of the snapshot
  format: the field enters the snapshot layout digest, so a build reads
  only snapshots of its own layout (decision D28; `design-snapshot.md`
  §5.5); no converter is defined.
- **Test programs.** The machine keys, SPRINT's bundle names and the
  `sprint` target are optional in format version 1: every program
  without them means what it says, and a program that uses them is
  refused by a build without them, naming the unknown name.
- **Snapshots.** The part's form rides in the array's section, and its
  layout lines enter the layout digest (section 5.5; decision D28); its
  parameters name the variant, so a snapshot of another SPRINT version
  or FPU type is refused with `CM2_ERR_MISMATCH` (decision D10). A
  subset build saves the full model's state, so its snapshots restore
  into a full build of the same layout.
- **Registries.** Five fast-path entries and the inference entries of
  section 16.2 and `design-fpu.md` §16.2 are appended to their
  registries, never renumbered, since inference numbers feed the
  test-run inference digest and order strict-mode stops.

## 9. Failure handling, diagnostics and debuggability

| Failure | Detected by | State left | What the user sees |
|---|---|---|---|
| an encoding no source defines, an operation that writes one element twice (section 6.1), a register-4 test mode or memory size 3, a WTL3164 status load of an unmodeled timing setting or code register load whose bytes differ between nodes (`design-fpu.md` §9) | decode, or the receive for a declared stop | as after the previous bundle | stop `part-unmodeled`, part `sprint`, the action or field named |
| an ISOP in a subset build | decode | the same | stop `part-unmodeled`, naming `isop` |
| an FPU configuration in a subset build | `sprint_create()` | no part; the machine installs SPRINT unmodeled (section 1.5) | `CM2_ERR_UNSUPPORTED`, naming the FPU, from `sprint_create()`; on the machine, a stop `part-unmodeled` naming `sprint` at the first bundle that uses SPRINT or an FPU field |
| a labelled rule in strict mode | `array_record()` in the receive | the step discarded | stop `strict-inference`, naming the entry |
| a labelled rule otherwise | the receive | the run goes on | the entry in the inference record, with its first cycle |
| a snapshot or test program of another variant | restore's parameter check | nothing restored; the machine is discarded (decision D13) | `CM2_ERR_MISMATCH`, naming the field |
| a malformed restored element or relation | the element checks, then the relation hook | the same | `CM2_ERR_INVALID`, naming the field or relation |
| a test program's syntax | the parser | no machine | `path:N: message` |
| memory for the part | `sprint_create()` | nothing allocated | `CM2_ERR_BUDGET` or `CM2_ERR_NOMEM` at creation, never during a run |
| a hook breaking its declaration: an undeclared error or stop, a part error in an unmarked bundle, a read beyond its range | the array's validators and funnels | the array failed | `CM2_ERR_INTERNAL`, naming the part, the bundle and the call |
| an FPU stage or bank a receive would write found taken, which `design-fpu.md` invariant I5 excludes | `fpu_word()`, through `array_fail()` | the array failed | `CM2_ERR_INTERNAL`, naming the stage, its position and the clock |
| a reader of the part's state during a step, or through a stale view | `array_part_settled()`, `array_part_settled_at()` | the array failed; or nothing read | `CM2_ERR_INTERNAL`; `CM2_ERR_INVALID` for the view (`design-array.md` §7.8) |
| blocks of a section whose control differs | `sprint_check_control()`, in the suites | a failed test | the section and the first differing field |

A stop leaves the state of the bundle before the stopping one: the
step's effects, the FPU model's load list and the next control state are
dropped, and settling, FPU decisions and captured operands wrote only
representation and slots the next control state would have made live
(section 5.3). No guest action causes a host failure: every
guest-derived index is masked or checked where it is formed (section
10), the effect buffer cannot overflow by its static bound (section
5.3), every FPU stage a receive writes is free by construction
(`design-fpu.md` §5.1, invariant I5), and the FPU arithmetic has no
undefined case on any operand bits (`design-fpu.md` §10).

**Diagnostics.** A stop names the part, the action and the cycle, and
the trace line of the stopping bundle shows SPRINT's fields by name. A
maintainer inspects a node's SPRINT and FPU state through
`sprint_read()` or an `expect sprint` line, replays a binary trace from
a snapshot, and turns fast paths off one by one to find a path that
diverges; the runner's differential mode reports the first statement
after which the part's compared set differs, with the path of the first
differing field, which the part's `differs` hook names. The inference
record names every labelled rule a run's results rest on, with the first
cycle each one mattered.

## 10. Security

The posture is the project's: a guest may ask the machine to do
anything, and nothing it asks may cause host undefined behavior, a
crash or an access outside memory the emulator owns (design §2.4). The
part adds no subprocess, file access, network or secret.

**Trust boundaries.** Everything the part reads is guest-controlled or
file-borne: bundle fields from microcode or test programs, memory words
and the float-bus words they produce, and restored state from snapshots
and test programs. The configuration is checked by its parser (design
§9.4).

**Guest-derived indices.** Every index the guest controls reaches host
memory through a mask of its width or a checked function (invariant
I10; decision D12):

- transposer and status pointers are 5-bit fields; a status slice index
  of 13 or more takes the "no slice" branch before any access;
- SPRINT-RUG register numbers are 4 bits, and 10 to 15 stop at decode;
  devices and pointer controls are 3 and 2 bits, every value of which
  the decode tables cover;
- the FPU models' register fields, codes and selects index only total
  tables or masked arrays (`design-fpu.md` §10);
- per-node rows pass `memory_row_index()`, which reduces them by the
  memory size;
- an FPU stage's position comes from its clock, and its targets only
  from the control state, whose restore checks them; the stages are
  fixed arrays of the control state (`design-fpu.md` §5.1);
- node and block indices come from the array's ranges.

**Restored state.** Restore checks every element against its schema
bounds and every relation of section 5.5 before the part uses it, and
refuses a variant mismatch before reading any element. The saved form
has a fixed count for every array inside a section, block or node
element, and one live count per root array, so its size is a function
of the machine's configuration that the parameters fix. Derived state,
the block bytes and the column cache's validity, is rebuilt, never read
from the file, so a snapshot cannot plant a stale cache or a mark
narrower than the truth.

**Resources and the host environment.** The part's memory is charged at
creation and never grows. Each step's work is bounded by the range's
nodes: settling costs one pass over the FPU's 14 stages and two
instruction steps whatever the cycles skipped, and no loop or recursion
depends on a guest value beyond a 5-bit field. The FPU models keep the
host's floating-point environment and SoftFloat's state from crossing
between cm2 and the embedding program (`design-fpu.md` §10).

**Information flow and residual risks.** No host value reaches
guest-visible state: power-up state is zero, the slots of empty stages
and of the operand bank no pending instruction names save as zero, the
effect buffer reaches state only through commit, and stop records and
diagnostics name the guest's own fields and values, never host addresses
or paths. The accepted residual risk is speed: a guest can keep pointers
unequal, alternate row writes with column reads, or compute outside the
fast path's domain, and make every bundle take its reference path,
slower by the factors of section 12 but bounded.

## 11. Verification and testing

### 11.1 Layers

The FPU models' own tests are `design-fpu.md` §11's; the part's are:

| Layer | Where | What it covers |
|---|---|---|
| Decode | `tests/test_sprint_decode.c` | every value of every field of each operation; a walk of all 65,536 INSTR values under each SPRINT-OP against the write-set rule and the transcribed chart (I2), with named cases for an MB write of the status transposer beside a status capture, which stops, an FB transfer of the status transposer or the condition register with a pointer control, which writes nothing, and an FB write of the sink, which moves no companion; every encoding decoded twice around a random state change (I3); each member of the action as a function of the slot, the FPU model's decode-time answers included (section 6.1) |
| Transfers | `tests/test_sprint_xfer.c` | every pair of devices an SOP can name, against the table of section 6.3; pointer controls; conditional transfers; status capture and its slices; LBL and LBH; each SPRINT-RUG register's write mask and read value on both versions; each adjacent-word record; the effect table's bound, by an operation of each row at its largest |
| Status and outputs | `tests/test_sprint_status.c` | each class of syndrome in each half (zero, each data-bit column, each single check bit, each of the ten unmatched odd weights, an even weight), from stored words and from lanes the chips drive in parity mode; sticky flags and replaced syndromes; the error output once per detection under every combination of enables; the global in SOP and ISOP words only; the `armed` byte against a recomputation from every node |
| Indirect | `tests/test_sprint_indirect.c` | rules 1 to 4 of section 6.5 at their edges (offset VP-SIZE − 1 and VP-SIZE, a carry out of bit 19, a 0 condition bit with bit 16 set and clear); each memory-size setting's rearrangement; the pipeline (a RAS/CAS read and an ISOP at c + 2, an address formed in the word another lands in, a register-7 write under a landing address, the rows hook's value against the landed one, a refused backward restore of the clock, a bundle that clocks some sections only); selection, both ways |
| FPU interface | `tests/test_sprint_fpu.c` | the order of section 6.9's calls; the float-bus word each side sees in every combination of SPRINT's drive and the model's; status capture from the model's lines; FLOAT-EXCEPTION from a captured FPEX; a stop after an FPU decision, which must leave the state of the bundle before |
| State | `tests/test_sprint_state.c` | on the largest machine of each FPU type, a distinctive value in the last element of every array of the last node of the last block (`rows[127]`, `slices[12]`, `ptr[3]`, the FPU's `reg[31]`, its last status register and its last stage's slot), of the last section's control and of the last block's written bits: a save restores into a fresh machine that compares equal with the same digest and runs on as the original does, and a change of that element alone makes the comparison name its path and the digest differ; on a smaller machine the saved form holds its own nodes and no more; a stage emptied by a stop or a cancellation, whose slot keeps its value, saves, digests and compares as 0; with an FPU result, a store and an address in flight, the array skips idle bundles, and a save, a digest and a comparison then equal those of the eager run stopped at the same bundle, the restored copy runs on identically, and `sprint_read()` returns the landed values; a machine saved at power-up, and a WTL3164 machine saved after status loads but before its first result lands, restore, run and save again identically; each relation of section 5.5 broken once |
| Creation | `tests/test_sprint_alloc.c`, `tests/test_sprint_programs.c` | each heap block of `sprint_create()` and `sprint_create_initialized()` refused in turn through stand-ins for `sprint_alloc()`, the saved form's buffer included, and each block of the runner's creations around a refused `init sprint` line, the plain creation that follows it included: `CM2_ERR_NOMEM`, nothing created, a budget charged before as it was; the elements an initialized part was given read back exactly, their neighbours 0; each refusal of the initialized creation (sizes, paths, indices, values, relations, the form's budget) |
| Test programs | `tests/sprint/*.cm2t` | the scenarios above as programs in the array's format, run under every engine pair (section 11.4) |
| Machine | `tests/test_paris_smoke.c`, the cold-boot run | the Paris constant and processor read; cold boot to plan gate G2b's report on the first target machine, and on machines with each FPU type and SPRINT version |

Tests that read recovered files take them from `CM2_RUNTIME_DIR` and
`CM2_COLDBOOT_FIXTURE_DIR`, as the existing suites do, and are skipped
with a message when the variable is unset (`CLAUDE.md`).

### 11.2 Oracles

- **The historical record.** TMC's diagnostics give expected values:
  register contents after a bad word, the address chosen for an offset,
  the pointer after a control. Cold boot's code gives the meaning of each
  probe's answer, and the Paris manual the result of the constant and
  the processor read. A test rebuilds the word sequence from these facts
  in a test program; no diagnostic or TMC routine runs on the host.
- **The reference paths.** The per-node loops are the oracle for the
  transfer fast paths, eager settling for lazy settling, one thread for
  the sharded path, and the reference engine for the packed engine
  (section 7.7; `design-array.md` §11). The FPU models' oracles, the
  WTL3132 data sheet and TestFloat's reference arithmetic, are
  `design-fpu.md` §11's.

### 11.3 Pinned historical behavior

Every rule taken from a source has a test whose comment cites it. These
pins hold the part as a whole; the FPU models' pins are `design-fpu.md`
§11.3's:

1. **Paris.** The constant routine stores 0x12345678's halves, and the
   processor read returns the named processor's field, 0x001233 for the
   spike's operands [PARIS60 p. 482; research survey §34] (section
   6.13).
2. **Cold boot, per variant.** The revision probe leaves a nonzero
   global exactly on version 1. The FPU probe answers "mixed", with the
   warning, on a machine without FPUs under `float-bus-undriven-ones`,
   WTL3132 on a WTL3132 machine and WTL3164 on a WTL3164 machine
   (section 6.12).
3. **TMC's SPRINT diagnostics** [ARC61 tape 2, cm-optional
   `diagnostics/sprint/f6100/`]. The ECC tests: a word with one bad bit
   loads corrected and leaves register 3 at 3 | s << 6 | s << 12, a
   double-bit word leaves 0xF and both syndromes, the flags are recorded
   under every enable, and syndromes are sticky. The indirect-address
   tests: the comparator, the adder, the conditional cases, the sink
   pointer, the RAS/CAS pin test and the ISOP error test. The pointer
   tests: post-add, post-clear and the sink. The status-transposer
   tests' float status error (sections 6.3 to 6.7).
4. **The error finder.** Under the enables cold boot leaves, the outputs
   of section 6.7 give what the 1991 error finder's mask, as the 6.1.2
   patch corrects it, expects [`find-cm-error.lisp`; ARC612
   `cm-required/patch/paris/f6104/sprint-error-mask.lisp`].
5. **The router's words.** In a test program on a machine without a
   router part, TMC's `TA-to-R-latch` word, built from its fields, loads
   each processor's R and cube-in with its bit of transposer A's column,
   stores the same word at MADDR with clean check bits and advances
   transposer A's pointer, and the R it loads equals what
   `sprint_transposer()` and `sprint_column()` predict; `store-to-TA`
   latches a STORE's word into transposer A's row with no SPRINT error
   [`backward.lisp`, `sprint-router.lisp`] (section 7.9).

Each inference entry of section 16.2 has a test that exercises it and
expects the record (invariant I9).

### 11.4 Differential, sharded and random runs

- **Fast paths toggled.** Every SPRINT and FPU test and program runs with
  all fast paths on, all off and each of the five of section 7.7 off in
  turn. The runs must agree on canonical state, the inference record,
  modeled time and each section's floating-point operations (section
  6.9).
- **Lazy against eager.** With `sprint-lazy` off the part acts and
  settles in every bundle, the eager model of invariant I5.
- **Sharded against one thread.** Shard counts that split every pair of
  neighbouring nodes and every section boundary, compared with one
  thread after every bundle, with `sprint_check_control()` after each
  and each section's floating-point operations compared;
  `make check-tsan` runs them under ThreadSanitizer (invariants I1, I4).
  Among the starting states is a restored snapshot in which a section
  has written some FPU classes and not others: every shard count reads
  the one set of bits in the section's control state and records
  `fpu-power-up-zero` at the serial run's cycle (invariant I12).
- **Random streams.** The array's differential generator draws SPRINT
  words and FPU fields on machines that have the part: every operation
  and device, random pointers, enables, conditional bits, memory sizes,
  bases, bounds and offsets, words with deviations, and the FPU words and
  operand classes of `design-fpu.md` §11.4. `make check` runs it at its
  length and `make check-differential` at five times, comparing the
  default fast paths with none, bit for bit, the floating-point
  operations included, except that on the seeds that model the part
  the reference keeps `sprint-lazy` and `sprint-narrow-marks` as the
  main machine has them: those two decide
  marks, run states and audit verdicts, scheduling outputs that the
  engine pairs compare exactly, and a mark only steers where work runs
  (section 6.11; `design-array.md` §11.4). Eager against lazy is
  compared by this part's own streams, below.
- **The one-pass step.** SPRINT's declarations put no rows, drive or
  resolve hook in a word that moves no lanes: LBL and LBH, an SOP or
  SPRINT-RUG word without memory-bus traffic, a NOP that settles. They
  put none in a memory-bus write either, an SOP whose MB transfer
  latches the lanes, an MB write of the sink or a SPRINT-RUG write with
  MB-ENABLE, which declares a memory read and no drive. The one-pass
  rule of `design-array.md` §6.12 takes the first kind, and the second
  in a bundle in which no clocked section drives or writes a memory
  lane, as beside a NOP, a LOADA, a LOADB or a RUG write; the owner
  test refuses both, since SPRINT takes part. The same writes beside a
  STORE or a RUG read, SPRINT's stores and an ISOP keep the step bus by
  bus. This suite's reference machine runs with no fast paths,
  `array-chips-alone` and `sprint-lazy` among them, so it takes every
  such word bus by bus and eagerly, its marks required to nest with the
  main machine's rather than equal them. The random streams count the words that move no lanes which the
  main machine runs on the one-pass step though the owner test refuses
  them, and require at least 100 under the default set; a divergence
  report says how many ran since the machines last agreed. The floor
  on the memory-bus writes is the array's engine pairs', whose seeds
  that model SPRINT, with and without FPUs, draw SPRINT's words beside
  every opcode and from deviating and parity-written rows
  (`design-array.md` §11.4).
- **Marks.** Streams that inject deviating words, drive the lanes from
  the chips in parity mode while SPRINT latches them, and toggle every
  enable run with the array's raise funnel always on, so an error in an
  unmarked bundle fails the array (invariant I7).

### 11.5 Fuzzing and sanitizers

- `fuzz_bundles` reaches the part through the generator's SPRINT words,
  with the part's compared set in its comparisons.
- `fuzz_sprint` (`tests/fuzz/fuzz_sprint.c`) takes a saved form of the
  part, with sections whose clocks may differ, followed by bundle
  commands, each clocking some or all sections, and clocked restores in
  mid-run. Restore must refuse the state or accept it, and an accepted
  state runs the commands with the fast paths on and off, which must
  agree; a clocked restore that takes a section's count back must be
  refused (section 6.5). It reaches every guest-derived index
  (invariant I10), the FPU models' included, and every check of restore
  (section 10); an accepted state that fails the array with
  `CM2_ERR_INTERNAL` is a bug the fuzzer reports, since restore admits
  only states whose stages leave every receive room (`design-fpu.md`
  invariant I5).
- `make check-asan` and `make check-ubsan` run the whole suite, the part
  included; the project requires both for changes to machine-state
  layout, restore, arithmetic, bit-level code and the floating-point
  models, and `make check-tsan` for the sharded path (`CLAUDE.md`).

## 12. Performance

### 12.1 Cost model

A single-precision Paris add, subtract or multiply at VP ratio 1 moves
each node's 32 elements through SPRINT: 32 MB writes of each operand's
slices (64 row writes), 64 column reads onto the float bus, 32 FPU
instructions, 32 FB writes of the results (row writes) and 32 column
reads onto the memory lanes. Per node that is 96 row writes, 96 column
reads and 32 FPU instructions, in 96 to 192 words: an SOP makes at most
one transfer on each bus, so at least 96, and how far TMC's routine
overlaps the buses decides the rest (estimated from the transfers). A
word lasts 4 ticks of 35.7 ns and a store 7 or 8 (`design-timing.md`
§6.3), so the transfers take about 17 to 32 µs of modeled time
(estimated: 64 or 160 words of 4 ticks and 32 stores).

The part's host work for one such operation at 8,192 processors (256
nodes), one thread, fast paths on. Measured rows come from the kernels
of host measurements §9, taken on a host with load averages of 79 to
81, which inflates them, and without the step's bookkeeping, which the
estimated rows add. A 4-byte field copied in every node is priced as
the measured row write, 0.061 to 0.067 ns per node.

| Work | Per node | 8,192 processors | Basis |
|---|---|---|---|
| 3 transposer fills by the column cache | 14.4-15.0 ns each | 11.1-11.5 µs | measured |
| 96 row writes, uniform pointers | 0.061-0.067 ns each | 1.5-1.7 µs | measured |
| 96 column reads from the cache | as a row write | 1.5-1.7 µs | estimated |
| 32 FPU instructions in the domain | 0.29-0.30 ns each | 2.4-2.5 µs | measured (`design-fpu.md` §12) |
| effect traffic: 96 device writes into the effect buffer and 32 loads into the FPU model's load list, each copied again at commit | 0.12-0.14 ns each | 3.9-4.6 µs | estimated: two copies |
| 224 pointer controls applied at commit | about 0.02 ns each | about 1.1 µs | estimated: a byte-wide vector add |
| the FPU model's operand capture and stage application, four words per instruction | 0.24-0.27 ns each | 2.0-2.2 µs | estimated: four copies |
| 32 status captures, 13 slices each | 0.3-0.6 ns each | 2.5-4.9 µs | estimated: about ten vector instructions per node |
| control installed in 8 blocks, settling and block facts, per acting word | 20-40 ns per word | 1.9-7.7 µs | estimated: about 340 bytes per block |
| total | | 28-38 µs | |

At 65,536 processors the same work, priced with the 2,048-node kernels,
is about 470 to 620 µs, about 39 to 52 µs over twelve shards if it
scales (estimated: the row copies at 2,048 nodes run at about 13 GB/s on
one core and may meet a bandwidth limit first). The reference path
costs at least 245 to 255 µs at 8,192 processors (estimated from the
reference-shape kernel of host measurements §9: 96 column reads at 5.2
to 5.3 ns per node, 32 wrapper operations at 11.3 to 12.2 ns per node,
96 row writes at about 1 ns per node; the kernels omit the bookkeeping,
so the figure is a lower bound).

At 8,192 processors the part's work is therefore 1.6 to 2.2 times the
modeled time of the densest routine shape and 0.9 to 1.2 times that of
the sparsest; at 65,536 processors over twelve shards, 2.3 to 3.0 and
1.2 to 1.6 times. N3 is likely missed in the densest shape at both
sizes until the kernels are tuned. In order of their share:

1. **The column-cache fill**, about a third of the work.
2. **The effect traffic.** A write that no read of its step can see,
   in a bundle that cannot stop, can go to node state directly, as a
   fast path defined equal to the buffered write, which halves the
   copies.
3. **The status capture.** Kept capture-major, one 13-bit entry per
   capture position, a capture writes one entry per node instead of 13
   slices, and a slice read gathers one bit of 32 entries; the canonical
   form stays the slices of section 5.3.
4. **The control install**, which can copy only the members a word
   changed.

The array's frame adds its cost per bundle, which `design-array.md`
§12.3 budgets at 60 ns at 8,192 processors on one thread (B1) and 190 ns
at 65,536 processors over the default shards (B2), and which measures
about 330 ns at 8,192 processors on `array-lls` (host measurements §6).
Over 96 to 192 words that is 6 to 12 µs at B1, 32 to 63 µs as measured,
and 18 to 36 µs at B2. The frame's speed is the array's design question,
not this part's. A word that moves lanes pays the array's step bus by
bus, 20.1 to 20.7 µs a bundle at 8,192 processors averaged over
`sprint-transpose`'s MB writes and reads, of which about 4.8 µs are
this part's hooks and the rest the array's frame (host measurements
§28). An MB write beside chips that drive and write no lane would cost
about 16 µs on that step; it takes the one pass with the lanes filled
first instead, about 5.8 µs, of which about 5.1 µs are this part's
hooks, the fill about 0.6 µs and the chips' pass of the NOP under
0.1 µs, so it saves 10.1 to 10.4 µs (`design-array.md` §§6.12, 12.1;
host measurements §28). Its hooks are then most of what an MB write
costs.

### 12.2 Budgets

| # | Budget | Basis |
|---|---|---|
| S1 | `sprint-fpu-add` at 8,192 processors, one thread, default fast paths: the part's work per operation at most its modeled time | N3; 28 to 38 µs estimated against 17 to 32 µs modeled, before the tuning of section 12.1 |
| S2 | `sprint-fpu-add` at 65,536 processors, default shards: the part's work per operation at most its modeled time | N3; 39 to 52 µs over twelve shards estimated, if it scales |
| S3 | the column cache's fill: at most 32 ns per node per transposer | twice the measured kernel |
| S4 | the reference path, 8,192 processors: at most 1 ms per operation | about four times the lower bound of section 12.1, so the reference stays usable in the suites |
| S5 | the part's memory: at most 2 KiB per node | N4, section 5.5 |
| S6 | the part's suites in `make check`, the FPU models' included: at most 30 s | beside the array's 60 s (`design-array.md` §12.3, B7) |

The FPU models' own budgets, the host fast path's and the wrapper's, are
`design-fpu.md` §12.2's.

A budget that a measurement misses is a design question: the kernel,
the layout or the frame's per-bundle path changes, and this section
changes with it.

### 12.3 Benchmarks

`cm2-bench` has these workloads, on a machine of the engine-test
configuration with `sprint version-2` and the FPU named:

| Workload | Bundles | Measures |
|---|---|---|
| `sprint-constant` | the Paris constant's words, LBL, LBH and a bypass store, over successive addresses | a SPRINT bundle's cost without the FPU |
| `sprint-transpose` | 32 MB writes of a transposer, then 32 column reads stored to memory | row writes, the column cache and its fill |
| `sprint-fpu-add` | 32-element batches in the five-step pattern of the 1987 manual's pipelined macro [VAS87 p. 26]: MB loads of both operands, FB reads under dynamic loads and the add, FB writes after the stores, status captures, MB stores, software-pipelined; WTL3132 | a floating-point Paris operation's SPRINT and FPU work, against S1 and S2 |
| `sprint-fpu-dadd` | the same for a WTL3164 double-precision add | the WTL3164 model and two-word transfers |
| `sprint-fpu-edges` | `sprint-fpu-add` with every lane outside the fast path's domain | the wrapper's cost: the fast path's worst case |
| `seq-paris-fadd` | the Paris single-precision add issued by name on a booted machine with FPUs, from the user's image and symbol file, skipped without them | the whole path, host time against modeled time |

The streams are cm2's own construction from the published pattern, not
TMC's code. Each runs at 8,192 and 65,536 processors under the default
set, under none and with each SPRINT and FPU fast path off in turn, at
one shard and at the default count, and reports host and modeled time
per operation with the header `cm2-bench` prints (host, OS, compiler,
flags). It also reports the part's work, which budgets S1 and S2 bound:
its host time less that of the same bundles with the SPRINT and FPU
fields cleared, which only the frame costs. Changes to the part's
kernels come with before-and-after numbers from these workloads
(`CLAUDE.md`).

`sprint-fpu-dadd` and `sprint-fpu-edges` also measure the FPU models
against their budgets (`design-fpu.md` §12.3).

**Memory and build time.** The part's memory is section 5.5's, charged
at creation. SPRINT adds about ten C files and one schema to the build,
the FPU models their own (`design-fpu.md` §3.4); the schema's generator
run is what `design-state-schema.md` §12 budgets for any schema.

## 13. Portability

- **Vectors.** The column cache's transpose uses 128-bit vectors through
  `src/platform/simd.h`, which the array's kernels use, with NEON on
  arm64. A host without them reports `sprint-column-cache` unavailable
  and runs the reference path, which is portable C17 (section 7.7).
- **The FPU models** keep the host's floating-point environment behind
  the platform layer's `fpenv.h` (`design-fpu.md` §13).
- **Byte order.** A node's word is taken from the memory lanes by shift
  and mask, as the array takes it, never by reinterpreting bytes.
- **Threads.** The part runs on the array's shard workers and starts no
  thread of its own.

## 14. Dependencies

No new dependencies. The part uses the C standard library, the platform
layer and the array's frame; the FPU models' use of the vendored
SoftFloat 3e and TestFloat 3e is `design-fpu.md` §14's.

## 15. Alternatives considered

**A separate FPU part.** The FPU could be a part of its own beside
SPRINT. The float bus and the status lines run between the two chips
inside one word: SPRINT drives the bus an FPU load takes in the same
word, and latches the word an FPU store drives. Two parts would need the
frame to carry a bus between parts within a step and an order between
their hooks, a mechanism for one pair of chips. One part makes the bus
internal by construction (section 3.1).

**Eager FPU timing.** The part could act in every bundle and step every
pipeline each cycle. Every bundle of non-floating-point code would then
touch every node's FPU state and hold the array back from quiescence and
idle skipping. Lazy settling equals it by construction (invariant I5),
and the eager model stays as the reference behind `sprint-lazy`.

**Control state per node.** Keeping SPRINT's facts, its addresses in
flight and the FPU's latches, pipeline and mode per node is the
plainest layout, but it keeps 2,048 copies of values that are equal in
every node of a section, and needs a check that they agree. Per-section
control makes invariant I4 hold by construction and costs one copy per
block. The WTL3164's timing settings and code register, which nodes
could load differently, are held equal by the stops of `design-fpu.md`
§6.2, whose §15 weighs per-node timing and a per-node code register.

**Flat node arrays in the schema.** The root could declare each node
array as one field over the whole machine, as the part stores it, with
the live hook giving each array its elements in use. Every array with
more than one element per node, the rows, the slices, the FPU's
registers and its stages' slots, would then need its own multiplier in
that hook, a list that must name every such field, and a field the list
missed would save, digest and compare only a prefix of its elements,
with nothing to report it. Arrays of per-section, per-block and
per-node owners leave one live count per root array, the machine's
number of sections, blocks or nodes, and a fixed count for everything
inside them, so no field can be cut short (section 5.5).

**Readers that settle for themselves.** Each reader of the part's state
could settle the part before reading it. The array's snapshot writer,
digest and comparison would then need to reach the part's settling and
the clocks to settle to, and every later reader would have to remember
the call. One funnel, which alone calls the settle hook and is the only
way a reader gets the part, makes settled reads hold by construction
(section 6.8; `design-array.md` §7.8).

**An error output held from the sticky status.** The error output could
follow the status register's latched bits in every SOP and ISOP, as the
global does. The 1991 material fits that as well as the strobe (section
6.7), but the 1987 manual, the only source that describes the pin,
gives a strobe per detection [VAS87 p. 10]. A level would also need one
more per-block summary and a rule for it at issue, for the marks to stay
correct (section 6.11). It loses on the evidence and on mechanism.

**A line mask beside the error codes.** The part's error and late global
could leave through a mask of lines in the action and the raise, beside
the chips' error codes. A reserved error code reuses the error funnel,
its declaration in `errors`, the marks and the validators as they stand,
and the late global is one more declared output; the mask would need its
own declaration, validation and mark rule.

**The 1987 chart as stops.** Each pair the chart calls undefined could
stop at decode. The 1991 code relies on charted pairs in about a
thousand literal SOPs of the primary layout and over three thousand of
the alternate (section 6.1; research survey §44, finding 3), so the
stops would need a list of exceptions, which grows with every routine
found to use another pair. The two-phase rule defines every pair, stops
only where it gives no meaning, and records `sprint-chart-undefined`
where the chart and the rule could differ.

**Check bits computed by the part.** SPRINT could compute and drive its
check lanes. The array would then store a deviation for every SPRINT
store it cannot prove clean, and the part would spend about 0.3 ns per
chip on the code (`design-array.md` §12.2). Declaring the lanes as the
ECC of the data lets the array derive them and store no deviation
(invariant I6).

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| The 1987 manual is stale where the 1991 code is silent: selection, the error strobe, the enables' timing | Medium | behavior that TMC's code never exercises differs | where the 1991 code contradicts the manual the model follows the code (the bypass turnaround, the sink's pointer); where the chips may have changed, the rule is labelled (`sprint-even-odd`, `sprint-outputs`) |
| The part's bookkeeping and the frame's per-bundle cost keep floating-point Paris slower than real time | High | N3 missed | section 12.1's estimate names the kernels to tune; budgets S1 and S2 measure them; the frame has its own budgets B1 and B2 |
| SPRINT's check bits are not the chips' code | Low | SPRINT-stored words fail the chips' checks | `sprint-check-bits`, recorded on every store; strong indirect evidence (section 6.7) |
| A shard writes another block's control | Low | sharded results differ | invariant I4 by construction; `sprint_check_control()` and ThreadSanitizer in the sharded runs |

The FPU models' risks, the STALL rule and the Weitek edges among them,
are `design-fpu.md` §16.1's.

### 16.2 Labelled readings

Each row is an entry of `src/core/inference.c` (section 7.8), recorded
when a result rests on it. The FPU models' entries are `design-fpu.md`
§16.2's.

| Entry | Section | Rule | Recorded when |
|---|---|---|---|
| `sprint-unused-bits-ignored` | 6.1 | unused INSTR bits change nothing | an executing operation has one set |
| `sprint-pointer-once` | 6.1 | equal controls reaching one pointer act once | they do |
| `sprint-chart-undefined` | 6.1 | a pair the 1987 chart calls undefined executes by the two-phase rule | an SOP forms one |
| `sprint-sink-device` | 6.1, 6.3 | the sink reads as transposer A's pointer, zero-extended, and takes no write | a sink's value is used; an idle MB write in a cycle whose lanes may fail a check |
| `sprint-status-slices` | 6.3 | 13 slices; 13 to 31 read 0 and take no write | a slice of 13 or more is read |
| `sprint-fb-no-path` | 6.3, 6.5 | an FB transfer of the status transposer or the condition register does nothing, and an ISOP's offset read of either forms no address | one executes |
| `sprint-pointerless-pc` | 6.3 | a pointer control on the bypass or the condition register does nothing | one executes |
| `sprint-turnaround` | 6.3, 6.4 | the next word sees a committed write: a read after an MB write of the transposer, a use of the condition bit after an MB write of the condition register, an SOP or ISOP after a SPRINT-RUG write, a register-4 write after an SOP or ISOP | a node does one of these |
| `sprint-serial-number` | 6.4 | register 4's bits 15:12 read 0 on version 1, 1 on version 2 | register 4 is read |
| `sprint-version-1` | 6.4 | version 1's register 5 reads 0 in bits 19:15 | register 5 is read on version 1 |
| `sprint-status-write` | 6.4 | a register-3 write replaces the status with the masked value | a nonzero write |
| `sprint-fb-registers` | 6.4 | registers 8 and 9 hold what is written | one is read |
| `sprint-rug-read-high` | 6.4 | a SPRINT-RUG read clears bypass bits 31:20 | some node's old bits were nonzero |
| `sprint-bound-compare` | 6.5 | an offset equal to VP-SIZE is out of range | an ISOP uses such an address, or a SPRINT-RUG read of register 7 reads one |
| `sprint-offset-source` | 6.5 | offset bits 31:20 ignored; the sink's and the bypass's condition bit from transposer A's pointer; the offset is the device's word | an ISOP uses an address formed under one of these, or a SPRINT-RUG read of register 7 reads one |
| `sprint-ras-cas-order` | 6.4 | an address landing at the end of a word that writes register 7 lands over the written value | an ISOP uses such an address, or a SPRINT-RUG read of register 7 reads one |
| `sprint-even-odd` | 6.5 | a deselected SPRINT acts as the 1987 manual says | an ISOP deselects a node's SPRINT |
| `sprint-isop-status` | 6.5 | an ISOP's MB write of the status transposer checks the word but writes no slice, and its MB pointer control on the status transposer moves nothing | an ISOP's MB transfer writes the status transposer, or names it with a pointer control, where some node is selected |
| `float-bus-undriven-ones` | 6.6 | an undriven float bus reads all ones | a latched or loaded word came from it |
| `float-bus-conflict` | 6.6 | a doubly driven bus carries SPRINT's word | the same |
| `wtl3132-status-wiring` | 6.6 | line 0 carries the FPEX pin's level as driven, without inversion, so it reads 1 while Status is clear under M8 clear; lines 1 and 2 carry Zero and FPCN, as Paris reads them; lines 3 and 4 read 0 | a slice that depends on it is read after a capture, or a capture in a node with SIGNAL-FLOAT-EXCEPTION takes line 0 |
| `sprint-decoded-status` | 6.6 | lines 5 to 12 read 0 | a slice that depends on it is read after a capture |
| `fpu-absent-inputs` | 6.6 | without an FPU, lines 0 to 4 read 0 | the same as `wtl3132-status-wiring` |
| `sprint-check-bits` | 6.7 | each stored half carries the chips' ECC check bits | every SPRINT store |
| `sprint-load-check` | 6.7 | a later error replaces its half's syndrome; halves independent; a SPRINT-RUG write's load is checked | an error lands over a nonzero syndrome or in one half, or a SPRINT-RUG write finds one |
| `sprint-outputs` | 6.7 | the error output strobes per detection; the late global's latency | the error output is asserted; an SOP or ISOP runs in a node whose status holds an enabled error; a global sample meets nonzero late lines |
| `sprint-power-up-zero` | 6.7 | unwritten SPRINT state reads 0 | a class unwritten in some block is read |

Decision D7 asks the owner of a recorder to list where it records more
than a result needs. In these rows the recording condition can hold
while the rule and its alternative give the same result, so a record may
name an entry no result needed, though it never misses one:

- `sprint-sink-device`, for an idle MB write in a cycle whose lanes only
  may fail a check;
- `sprint-turnaround`, for a read whose word the earlier write left
  unchanged, and for a register-4 write after an SOP that detected
  nothing, since the receive does not look back at the previous word's
  detections;
- `sprint-chart-undefined`, for a pair whose two-phase result is the
  only one the hardware could give;
- `wtl3132-status-wiring`, `sprint-decoded-status` and
  `fpu-absent-inputs`, for a slice whose bit at the pointer an MB write
  rather than a capture set;
- `sprint-outputs`, for an output both readings assert;
- `sprint-bound-compare` and `sprint-offset-source`, for a landed address
  the other reading would form alike;
- `sprint-ras-cas-order`, for a landed address equal to the value the
  register-7 write would have left;
- MADDR's entries, which the step driver records for an ISOP though its
  rows come from SPRINT (section 6.1).

### 16.3 Chosen readings

Each question below has a chosen reading, a labelled inference recorded
wherever a result rests on it, and the evidence named would reopen it.
The FPU models' chosen readings are `design-fpu.md` §16.3's.

1. **Manual §22, question 16: what a machine without FPUs answers.**
   "Mixed", under `float-bus-undriven-ones`. The 1987 manual does not
   say what an undriven float bus reads; the answer holds for any
   reading under which the undriven bus keeps one value across the
   latches, while a bus that holds the last word driven on it gives
   WTL3132 (section 6.12). A processor-board drawing showing the bus's
   pull-ups or keepers, or a cold-boot log from a machine without FPUs,
   would reopen it.
2. **Whether a SPRINT-RUG write's load passes the checker.** It does,
   as an MB write's load does, under `sprint-load-check` (section 6.7).
   TMC's code loads registers from memory only in the restore routine,
   from words SPRINT stored with their check bits, so no recovered run
   tells the readings apart. The SPRINT chip specification of the
   manual's leads would reopen it.
3. **Manual §22, question 20: SPRINT's check bits.** The chips' ECC
   code, under `sprint-check-bits`: SPRINT's check buses join the
   processor chips' ECC pins, and the 1991 code has the chips load
   SPRINT's words, and SPRINT latch the chips', in ECC mode (section
   6.7; research survey §44, finding 10). A SPRINT data sheet or board
   schematic would reopen it.

## 17. References

Source tags are the manual's ([cm2-manual.md](cm2-manual.md),
references), with these conventions: CMIS, BETA and PARIS60 pages are
PDF pages; WTL3132 pages are PDF pages, the printed page plus 2; VAS87
pages are printed pages; P547 is cited by column. The SHA-256 of every
recovered file cited here is listed in research survey §44, which
records the evidence behind the design's readings. The FPU models'
sources are `design-fpu.md` §17's.

- [VAS87] A. Vasilevsky, *User Manual for the Sprint Chip and Weitek
  Chip*, Thinking Machines Corporation, file
  `>ALEX>sprint>user-manual.text.7`, listing of 27 July 1987, 30 printed
  pages, TMC proprietary; `archive.org/details/alexalexsprintus00unse`
  (research survey §37). Printed page n is PDF page 2n + 1. Cited pp. 3,
  5, 6, 9-15, 22, 25, 26, 28, 29.
- [CMIS] Bob Lordi, *CMIS Reference Manual*, version 5.2, 2 October
  1989, pp. 8, 9, 23, 24, 26-28, 33, 37, 38.
- [WTL3132] Weitek, *WTL 3132/WTL 3332/XL-3132 32-Bit Floating Point
  Data Path*, October 1988, p. 28.
- [P547] US Patent 5,148,547, cols. 6, 7.
- [HA88] D. C. Douglas, B. A. Kahle, A. Vasilevsky, *The Architecture of
  the CM-2 Data Processor*, HA88-1, pp. 13, 15.
- [BETA] chip specification for the Connection Machine chip, version
  Beta, pp. 21, 29.
- [PARIS60] *Paris Reference Manual*, version 6.0, pp. 374-375, 482.
- [ARC61] CMSS 6.1 distribution, tape 2, cm-optional; a file named in the
  text by its name alone is the one of research survey §44's table.
- [ARC611] CMSS 6.1.1 distribution, paths relative to
  `cm-runtime-6104/`: `microcode-cm2/paris-ucode.cs`, the 6.1.04 image,
  and `microcode-cm2/paris-ucode.mis`, its symbol file, decoded with
  `research/ucdecode.rb` and counted by
  `research/sprint-fpu/sprint-words.rb` (host measurements §§9, 9.1);
  and cm-optional `uc-assembler/beta/f6101/rev-4-uwdefs-ram.sbin4`.
- [ARC612] CMSS 6.1.2 distribution, `cmss612.zip`:
  `extract/cm-required/patch/paris/f6104/sprint-error-mask.lisp`.
- "manual §n" is [cm2-manual.md](cm2-manual.md), "design §n" is
  [design.md](design.md), "research survey §n" is
  [research-survey.md](research-survey.md), "host measurements §n" is
  [host-measurements.md](host-measurements.md), and "plan" is
  [plan.md](plan.md).

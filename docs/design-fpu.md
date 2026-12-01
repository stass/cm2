# FPU models design

Each node of a CM-2 may carry a Weitek floating-point unit beside its
SPRINT chip: a WTL3132, the single-precision accelerator, or a WTL3164,
the double-precision one (manual §6.3). The FPU takes its instructions
from the microword's FPU fields, moves 32-bit words over the float bus
that SPRINT drives and latches, and reports its status on lines SPRINT
captures. This document specifies the two FPU models, `src/fpu/`, which
the SPRINT part runs for every node of a machine with FPUs
([design-sprint-fpu.md](design-sprint-fpu.md) §6.9): each model's
fields, pipeline, register file, modes, status and arithmetic, its
reference arithmetic over SoftFloat, its host fast path, and the
interface through which the part calls it. The key idea is that an FPU
is a pure function of its fields, its clock and its own node state: the
part owns the storage, the float bus, the status lines and the order of
the calls, and the model owns the Weitek rules, so SPRINT's rules and
the Weitek parts' rules change independently.

Decisions every reader must know:

- **Two models behind one interface,** `src/fpu/fpu.h`, which only the
  SPRINT part calls; a machine without FPUs has no model (section 7.1).
- **Control is per section, data per node.** Latches, mode, the
  pending instruction, the WTL3164's code register, the work in flight
  and which classes of state have been written follow from the fields
  and the clock alone, so they are kept once per block, equal in every
  block of a section; the WTL3164's timing settings and code register
  bytes, which come from node data, are held uniform by a stop, which
  sends the word to the serial path, where a range is a whole section
  (section 3.1, invariant I1).
- **Work in flight sits in fixed stages,** one place per result or
  store that can be in flight, selected by its clock, so the place a
  receive writes is free by construction and no restored state can
  overfill a stage (section 5.1, invariant I5).
- **Time is the section clock, and work in flight is settled lazily,**
  by the per-cycle rules an eager model applies every cycle (section
  6.5, invariant I4).
- **The WTL3132's STALL rule:** the instruction formed in word w
  executes when word w + 1 is a dynamic word, and is cancelled otherwise
  (labelled `wtl3132-stall`; sections 6.1, 16.3).
- **The WTL3164 is Weitek's data sheet,** as the boards wire it: every
  code word, a board's or the code register's, decodes through one table
  of the sheet's instruction listing, each row a mask and a value over
  the whole word, and a word that matches no row is reserved and does
  nothing, so no word stops at decode (section 6.2).
- **A WTL3164 load is the last writer of its word.** Commit applies the
  results landing at the end of a word and then the word's loads, so no
  rule masks one against the other (sections 5.3, 6.2).
- **One reference per floating-point result.** Each FPU type has one
  arithmetic wrapper, the only caller of SoftFloat for that type, which
  sets every SoftFloat control it depends on at every call, restores
  SoftFloat's state on exit, and applies every Weitek deviation and
  labelled rule; the WTL3164's exceptions and status codes come from
  one classification, never from SoftFloat's flag positions (sections
  6.2, 6.3).
- **A host fast path only where it equals the reference by
  construction:** operands and result normal and away from the range
  limits, where IEEE single precision is the wrapper's result whatever
  the open Weitek questions decide (section 6.4, invariant I6).
- **Every gap is a labelled rule or a stop.** Section 16.3 gives the
  reading chosen for each open question, with its rationale and the
  evidence that would reopen it; each stays a labelled inference,
  recorded wherever a result or an exception rests on it.

## 1. Context

### 1.1 The problem

Paris's floating-point operations, CMIS and the slicewise model run on
the FPUs through SPRINT; on a 65,536-processor machine one FPU
instruction is 2,048 operations, one per node (manual §§6.3, 6.5).
Cold boot probes the FPU type through the modeled hardware (manual
§16.4). The SPRINT part carries the FPU fields, the float bus and the
status lines (`design-sprint-fpu.md` §§6.6, 6.9); it needs a model of
each FPU type to run them.

The sources are uneven. The WTL3132 has a data sheet [WTL3132], TMC's
1987 user's manual for SPRINT and the WTL3132 [VAS87] and TMC's 1991
definitions and microcode. The WTL3164 has Weitek's data sheet
[WTL3164], which describes the part in full, and TMC's 1991 code, which
shows how the boards wire and drive it; the NS32580 controller's data
sheet [NS32580], Weitek's product-update slides [WT3X64], the data sheet
of the WTL3164's predecessor [WTL1164] and CMIS [CMIS] corroborate them
(manual §6.3; research survey §57). The design models what the sources
give and labels or stops on what they do not. Research survey §44 holds
the evidence behind the WTL3132's readings, and §§57 and 62 the
WTL3164's; this document keeps the rules, their citations and the
inference entries.

### 1.2 Where it sits

The models are code inside the SPRINT part, not an array part of their
own: the float bus and the status lines run between two chips of one
node inside one word, so the part makes them internal by construction
(`design-sprint-fpu.md` §§3.1, 15). The part calls a model in its
receive and in settling, through `fpu.h` alone; the model reaches only
the range view the part gives it (section 7.1). The arithmetic calls
SoftFloat through one wrapper per FPU type (design §2.2), and the host
fast path sits behind the platform layer (section 13).

| Design reference | What this document settles |
|---|---|
| design §6 | the WTL3132 and WTL3164 models, the fast path's flags and controls, the Weitek NaN and underflow rules (sections 6.1 to 6.4) |
| design §2.2 | how cm2 calls SoftFloat and TestFloat: one wrapper per FPU type, every control set per call (sections 6.3, 14) |
| `design-microword.md` §7.8 | which bits the static latch keeps; when the FPU takes the dynamic instruction (sections 6.1, 6.2) |
| `design-sprint-fpu.md` §§6.6, 6.9 | what each model gives the float bus and the status lines, and the calls the part makes (sections 6.5, 7.1) |
| manual §22, question 8 | the WTL3164's corner cases, as labelled readings and stops (sections 6.2, 16.3) |

### 1.3 Terms

- **Node:** processor chips 2n and 2n + 1, their memory, SPRINT chip n
  and FPU n (`design-sprint-fpu.md` §1.3).
- **Float bus:** the node's 32-bit bus between SPRINT and the FPU.
  **Status lines:** the FPU's outputs into SPRINT's status transposer.
- **Static** and **dynamic** instruction: the FPU's 9-bit function part
  and 24-bit register and transfer part (manual §6.3). A **static word**
  sets `fp_ld_stat`; a **dynamic word** sets `fp_dynamic`.
- **Section clock:** the number of bundles that have clocked a section
  (`design-array.md` §5.6). The word at clock c is the bundle that
  clock counts; "cycle c" and "word c" are the same.
- **Form, decide, issue.** A WTL3132 *forms* an instruction in a word,
  from its latches and the word's float bus; the next word *decides*
  it: executes or cancels it (section 6.1). A WTL3164 *issues* its
  instruction in its dynamic word (section 6.2).
- **Acting word:** the word in which the part computes an
  instruction's effects: the word that decides a WTL3132 instruction,
  or the dynamic word that issues a WTL3164 one.
- **Stage:** a fixed place in the control state for one piece of work
  in flight, a result written into a register or temporary with its
  flags, or a word driven on the float bus, with the clock at whose end
  it takes effect; its per-node values sit in the stage's own **slot**
  of the node arrays (section 5.1). **Load:** a register written from
  the float bus in the step that carries it, part of the step's next
  state.
- **Domain:** the operands and results for which the host's IEEE single
  precision gives the reference result by construction (section 6.4).
- **ulp:** a unit in the last place of a format.

### 1.4 What it builds on

- The SPRINT part: its storage, effect and control-state discipline,
  settling, the float bus and the status lines, and the order of the
  calls (`design-sprint-fpu.md` §§5.3, 5.5, 6.6, 6.8, 6.9).
- The array's step funnels, through which a model records an
  inference, raises a stop or fails the array on a broken internal
  check (`array_record()`, `array_raise()`, `array_fail()`;
  `design-array.md` §§6.1, 7.4), and `array_step_section_clock()`.
- SoftFloat 3e and TestFloat 3e, vendored and built thread-local with
  round to odd, and `src/fpu/softfloat_cm2.h`, the only way cm2 code
  includes SoftFloat (design §2.2).
- The platform layer's vector header, `src/platform/simd.h`, and its
  floating-point environment, `src/platform/fpenv.h` (section 13).
- The fast-path registry with its off switches (`src/core/fastpath.c`)
  and the inference registry (`src/core/inference.c`).

### 1.5 Scope

The document specifies the WTL3132 model, revision F, in full for what
the CM-2's software uses, and the WTL3164 model in full as its data
sheet describes the part, but for the timing settings other than cold
boot's (section 2.3): their fields, pipelines, register files, modes, status
and arithmetic, with the reference wrappers, the host fast path, the
stages of work in flight, settling, and the interface to the part.

**Not in scope.** SPRINT, the float bus's drivers and the board's wiring
of the status lines (`design-sprint-fpu.md`); the cost of FPU words in
modeled time, which the cost model gives (`design-timing.md`); the
SunOS layer's SPARC FPU, a different device (design §10.4); the
AMD29326, for which no configuration exists (`design-sprint-fpu.md`
§2.3).

## 2. Requirements

### 2.1 Functional

- **P1. The WTL3132.** Model the WTL3132 from its data sheet: its
  latches under the board's STALL timing, its pipeline, register file,
  temporaries, flags, mode register and functions, and every deviation
  from IEEE 754 the data sheet lists.
- **P2. The WTL3164.** Model the WTL3164 from Weitek's data sheet: its
  code word as the boards wire it, its transfers, operand selects and
  bypass, every function the sheet lists, its divide unit, exceptions,
  status codes, status registers, code register and arithmetic.
- **P3. The interface.** Give the part, through `fpu.h`, each node's
  float-bus drive and status outputs, and take the FPU fields and each
  node's float-bus word; write loads as next state and results and
  stores into stages, so a stopped step leaves the state before it.
- **P4. Cold boot.** Make cold boot's FPU probe find the configured
  type through the modeled hardware alone (`design-sprint-fpu.md`
  §6.12).
- **P5. Gaps.** Stop with `part-unmodeled`, naming the cause, where the
  model cannot represent what the hardware does and no 1991 software
  path needs it; give every other gap a labelled rule, recorded in the
  inference registry where a result depends on it.

### 2.2 Non-functional

- **Q1. Bit-exactness.** The fast path and the reference, lazy and eager
  settling, and the serial and sharded paths match bit for bit, flags,
  modeled time and the inference record included (design §12).
- **Q2. Off switches.** The host fast path is registered with an off
  switch, `fpu-host`, and the suite runs with it on and off.
- **Q3. Performance.** The FPU work of a single-precision Paris add,
  subtract or multiply fits the part's budget (`design-sprint-fpu.md`
  §12.2, S1 and S2): at most 0.6 ns per node per instruction on the fast
  path (section 12.2).
- **Q4. Memory.** At most 399 bytes per node, inside the part's 2 KiB
  (`design-sprint-fpu.md` §2.2, N4; section 5.3).
- **Q5. Safety.** No guest action, microcode word or snapshot causes
  host undefined behavior or a crash in the models, on any operand bits;
  a restored state the models accept runs without overfilling any
  stage (sections 5.4, 10).
- **Q6. Isolation.** On every path, the fast path's and the wrapper's
  alike, the models leave the embedding program's host floating-point
  controls and flags and SoftFloat's thread-local state as they found
  them, and their results depend on neither (sections 6.3, 6.4, 10).
- **Q7. Portability.** The reference path is portable C17; host
  floating-point controls and vectors stay behind the platform layer
  (section 13).

### 2.3 Non-goals

- **Documented chip bugs.** The model is the chip TMC's workarounds aim
  at: the WTL3132 revision A's extra NOP before load pipes changes
  nothing on revision F, which the model is (section 6.1). The boards'
  stall timing is the exception, since the shipped microcode depends on
  it (`wtl3132-stall`). The WTL3164's one erratum, a quotient wrong when
  its divisor is a bypassed result of the same precision [WTL3164
  p. 207], is not modeled either.
- **WTL3164 timing settings other than cold boot's:** the three-cycle
  multiplier latency, sticky or delayed FPEX, internal NEUT, SR0's
  reserved bits 5:4 set, the IEEE software-underflow bit and I/O modes
  other than 0 and 8. TMC's routines run with cold boot's settings, but
  its front-end accessors and diagnostics can load any status register
  value (research survey §62.3). A status load that would
  select another setting stops (section 6.2).
- **The WTL3164's status queues.** SR4 to SR10 and SR11's divide status
  hold what a status load wrote; no recovered routine uses their values
  (section 6.2).
- **Mixed FPU populations.** Every node has the same FPU type
  (`design-sprint-fpu.md` §2.3).
- **Speed outside the domain.** Results outside the fast path's domain
  take the wrapper, about forty times the fast path's cost (section
  12.1); correctness, not speed, is the requirement there.

## 3. Design overview

### 3.1 The core idea

Four ideas shape the models.

1. **An FPU is node-local and section-uniform.** Every FPU of a
   section latches the same fields in the same cycles, so its latches,
   the instruction in each pipeline step, the WTL3132's mode register,
   the WTL3164's code register and the time of all work in flight are
   the same in every node of the section; only data differ. The model
   computes that *control state* from the decoded fields, the section
   clock and the previous control alone, never from node data, and the
   part keeps it once per block (`design-sprint-fpu.md` §5.3). The
   WTL3164 is the one place where node data could reach control: its
   status registers, loaded from the float bus, select the multiplier's
   latency, the I/O mode and the FPEX timing, and its code register
   loads from the float bus too. The model implements cold boot's timing
   and stops a status load that would select another, and a code
   register load that would give the nodes of a section different bytes,
   so control stays uniform by construction (invariant I1).
2. **Work in flight sits in fixed stages, settled lazily.** Every
   result and every store's drive takes a stage, stamped with the
   section clock at whose end it takes effect, its per-node values in
   the stage's slot. Which stage it takes follows from its clock, and
   the stages outnumber what can be in flight by one acting word, so
   the stage a receive writes is always free (invariant I5). When the
   part acts at clock c, the model first settles: it applies every
   result due before c, in clock order, and runs the WTL3132's rule for
   the cycles in which the part did not act, which is a closed function
   of its latches (invariant I4). A bundle without SPRINT or FPU fields
   changes nothing, so the array can skip idle bundles.
3. **One reference per floating-point result.** Each FPU type has one
   arithmetic wrapper, the only caller of SoftFloat for that type,
   which applies every data-sheet deviation and labelled rule
   (section 6.3). The host fast path computes a lane only inside a
   domain, operands and result normal and away from the range limits,
   where IEEE single precision is the wrapper's result whatever the
   open Weitek questions decide (invariant I6).
4. **Each model owns its next state.** A step's loads go into the
   model's own load list, its results and stores into stage slots that
   only the next control state makes live, and its control into the
   next control state; commit installs them and a stop drops them, so
   the two phases hold for the FPU as for SPRINT (invariant I2).

### 3.2 Diagram

One node's FPU, and what crosses into it:

```text
  SPRINT n (design-sprint-fpu.md)
     |  float bus: SPRINT's word,          ^  status lines 0-4:
     |  the FPU's store, all ones          |  FPEX and ZERO, FPCN
     |  when undriven                      |  (WTL3132) or S0-S3
     v                                     |  (WTL3164)
  +--------------------------------------------------------------+
  | FPU n                                                        |
  |  static latch (9 bits) . dynamic latch (24 bits)  [control]  |
  |  WTL3132 mode . pending instruction . stages      [control]  |
  |  WTL3164 code register . written classes          [control]  |
  |  ---------------------------------------------------------   |
  |  WTL3132: 32 registers . temporaries 1-3 . Zero, Condition,  |
  |           Status                                  [per node] |
  |  WTL3164: 32 registers of 64 bits . X, Y, T0, T1 . SR0-SR11  |
  |           . status code and FPEX                  [per node] |
  |  stage slots and operand banks                    [per node] |
  +--------------------------------------------------------------+
        |  arithmetic: the wrapper (SoftFloat) or, in the domain,
        v  the host fast path (NEON)
```

The calls, in the part's step at clock c (`design-sprint-fpu.md` §6.2):

```text
  decode   fpu_may_stop(): fields and configuration
  receive  fpu_settle(c): results due before c; WTL3132 skipped cycles
           fpu_bus_drive(c), fpu_status_lines(c): the FPU's side of
             the bus and the lines in word c
           ... SPRINT's operation ...
           fpu_word(fields, c, bus): latch; decide or issue; form;
             fill stages; loads into the load list; records; stops
  commit   fpu_commit(): the loads into the nodes; the part installs
           the next control state in every block of the range
```

### 3.3 Data flow

Follow one product of TMC's multiply pass `TA*REGS->REGS`, which
computes R_k := TA[k] x R_k for k = 0 to 31 on a WTL3132 [ARC61 tape 2,
cm-optional `paris/hardware/fp/wtl3132/f6101/wtl3132-uc.lisp`].

1. **Word c, element k.** The bundle carries a dynamic instruction
   (Aadd = Badd = Cadd = k, fload, under the static multiply) and an SOP
   that reads transposer A onto the float bus. The receive settles: the
   results due before c land, among them the product of element k − 4,
   due at c − 1. `fpu_word()` latches the dynamic, decides the
   instruction formed in word c − 1 (word c is dynamic, so it executes),
   and forms instruction I_c from the latches and the bus word: its
   operands, R_k and the bus word, go into the operand bank of clock c,
   which only the next control state makes live.
2. **Word c + 1**, the next dynamic, decides I_c. The fload's register
   write goes into the load list; the product, from the fast path when
   both operands and the result lie in the domain and from the wrapper
   otherwise, takes the result stage of clock c + 3, with its flags.
3. **Word c + 4** captures the flags into SPRINT's status transposer:
   `fpu_status_lines()` gives them as they stood at the end of cycle
   c + 3 (`design-sprint-fpu.md` §6.6).
4. **Store.** A later pass stores R_k with an fstore: a drive stage puts
   the word on the float bus two words after its dynamic, where SPRINT's
   FB write latches it.

### 3.4 Where the pieces live

```text
src/fpu/
  fpu.h             the interface to the part: fields, control, stages,
                    the range view, the calls (7.1)
  fpu.c             the dispatch by FPU type; the stage table and
                    settling shared by both models (5.1, 6.5)
  softfloat_cm2.h   the one way cm2 includes SoftFloat
  wtl3132.c         WTL3132 control: fields, the STALL rule, timing,
                    flags, modes; the only place its bit positions are
                    written
  wtl3132_arith.c   WTL3132 reference arithmetic; calls SoftFloat
  wtl3164.c         WTL3164 control, with its function table and the
                    code word and code register maps; the only place
                    its bit positions are written
  wtl3164_arith.c   WTL3164 reference arithmetic; calls SoftFloat;
                    w64_readings(), every lane's entries (6.3)
  fpu_fast.c        the host fast path; vectors, never includes
                    SoftFloat
src/platform/
  fpenv.h           the host floating-point environment, saved and set
  fpenv.c           FPCR and FPSR on AArch64, MXCSR on x86-64, one
                    #if branch per architecture; elsewhere unavailable
tests/test_fpu_*.c                unit, pinned and differential tests
research/sprint-fpu/              the measurements of section 12
```

The models' persistent state is declared in the SPRINT part's schema,
`src/sprint/state.schema` (section 5.4), so one saved form holds a
node's SPRINT and FPU.

## 4. Invariants

Each invariant gives its statement, why it holds, what would break it
and how a test detects the break. The part's own invariants, which
these serve, are `design-sprint-fpu.md` §4's.

**I1. FPU control is the same in every node of a section.** *Holds:*
the model computes the next control state from the decoded fields, the
section clock and the previous control state; no member of
`fpu_control_t` takes a node's value (section 5.1). The written bits of
the FPU's classes are control too: the FPU has no per-node write
enable, so every load and result writes its class in every node of its
section, and a section's bits are one fact, kept in the control state
and never per block (section 5.2). The WTL3164's timing bits are node
data that would decide when results land, so a status load that would
give any node a timing other than the modeled one stops before it
changes anything (section 6.2), and restore refuses a node whose bits
differ (section 5.4). The WTL3164's code register is control, and a
code register load that would give the nodes of a section different
bytes stops before it changes anything (section 6.2). Both checks see
the whole section because `fpu_may_stop()` marks every dynamic word
that can decode to a status or code register load, and the part sends
a word that may stop to the serial path, whose ranges are whole
sections (`design-array.md` §§6.12, 7.2); a range of the parallel path
would check only its own nodes. *Broken by:* a
control member computed from a register; a written bit kept per block;
a status load that changes the timing in some nodes; a code register
byte taken from one node; an `fpu_may_stop()` that leaves unmarked a
word that can decode to a status or code register load. *Checked:*
`sprint_check_control()` compares the
blocks of each section after every bundle in the sharded and
differential suites (`design-sprint-fpu.md` §11.4); a sharded run that
reads a class before any write records `fpu-power-up-zero` at the same
cycle as the serial run; a test loads another timing into one node's
SR0 and expects the stop and the state before it, and another loads a
different code register byte into one node and expects the same; a
test decodes every dynamic word under every static and checks that
each word that decodes to a status or code register load is one
`fpu_may_stop()` marks; restore tests change one node's timing bits
and expect the refusal.

**I2. Two phases.** A model's receive writes only its load list, the
next control state and the slots of stages and operand banks the
current control state leaves empty; commit installs them, and a stop
drops them. *Holds:* `fpu_word()` takes the current control state as
`const` and writes `next`; the stage or bank a receive writes is one
the current control state leaves empty (invariant I5), so no canonical
value includes its slot until the next control state does (section
5.1); loads go into the load list, which only `fpu_commit()` installs
(section 5.3). Commit installs them and, on a WTL3164, first applies
the result and long stages due at the end of its word, which settling
would otherwise apply later (section 6.5). Settling is the one writer
of committed state outside commit, and it applies only results of
earlier cycles (I4). *Broken
by:* a receive that writes a register, a flag or a status register in
place. *Checked:* a test stops a step after an FPU decision, by a
strict-mode record, and compares the state with the state before the
bundle; the state fuzzer compares runs with stops against runs without
(section 11.5).

**I3. Decode-time answers depend on fields and configuration only.**
*Holds:* `fpu_may_stop()` takes the fields and the configuration and no
state (section 7.1). *Broken by:* an answer that depends on the latched
static or a mode. *Checked:* a test calls it on every static and on
every dynamic field value of each FPU type, twice around a random change
of every model's state.

**I4. Settling late equals settling every cycle.** After `fpu_settle()`
to clock c, the model's state equals that of an eager model that
applies every result in the cycle it is due and runs every cycle's
rule. *Holds:* settling applies results in clock order, and within a
clock in the order of their acting words; in a cycle without FPU fields
the WTL3132 forms an instruction from its latches, and the next cycle
cancels it unless that cycle is the dynamic word c, so only the
instruction of cycle c − 1 can survive, and settling forms it; the
WTL3164 issues nothing in such a cycle (section 6.5). *Broken by:* a
result whose effect depends on the order in which settling visits
nodes; a skipped-cycle rule that reads a field the bundle did not
carry; a record or a stop raised in settling. *Checked:* with
`sprint-lazy` off the part settles every bundle, and the differential
suite compares canonical states and inference records after every
bundle (`design-sprint-fpu.md` §11.4).

**I5. A receive always finds its stage free.** Every stage and operand
bank a receive writes is empty in the current control state. *Holds:*
by construction, from the stage table of section 5.1: a modular stage's
ring holds one more clock than its canonical window, and the clock a
receive writes is the one just past the window; the long stages are
two, and an accepted long issue finds at most one of them full, which
the divide rule keeps (sections 5.1, 6.2); static assertions derive the
ring sizes and windows from each model's latency table, so a longer
latency fails the build; restore accepts only states inside the
windows, and two full long stages only as a run leaves them, one due
at N and the other at N + 9 or later (section 5.4). `fpu_word()`
checks each stage it writes and fails the array through `array_fail()`
with `CM2_ERR_INTERNAL`, naming the stage, if one is taken, which these
arguments exclude. *Broken by:* a latency beyond its stage's window; a
second result of one kind per acting word; a long issue accepted while
a long operation is due two or more words later; a restore check that
admits a clock outside a window, a third long operation, or two whose
earlier is not due at N.
*Checked:* the static assertions; streams that keep every stage at its
window's limit; restored states at each window's edge, which run on,
and one clock past it, which restore refuses (section 11.1).

**I6. The fast path equals the reference.** For every lane the fast
path computes, its outcome (result, flags, exceptions, status code and
FPEX) equals the wrapper's, and the lane records the same entries.
*Holds:* the domain admits only normal operands and results at least
2^-125 and below 2^128 in magnitude, under round to nearest, for
operations whose correctly rounded IEEE single result both Weitek parts
deliver there; no deviation or labelled rule changes a result inside
it; the flags are functions of the values; the host's controls are set
on entry (section 6.4). The entries follow from the outcome: on a
WTL3164 `w64_readings()` derives them from every lane's request and
outcome, whichever path computed it, and every entry the WTL3132's
wrapper reports needs a case the domain excludes (section 6.3).
*Broken by:* a domain edge that admits a denormal, an exponent-255
operand or a result that could round out of range; host controls left
to the embedding program; a WTL3164 entry that a path reports instead of
`w64_readings()`; a WTL3132 entry whose case the domain admits.
*Checked:* every FPU test runs with `fpu-host` on and off, and the
inference records must agree; the arithmetic tests compare the fast
path's outcomes with the wrapper's on random vectors, the entries then
following from equal outcomes through `w64_readings()`, under
random SR0 and SR2 values that keep round to nearest, and on every
domain edge; an in-domain FADD in a node whose SR2 enables INX records
`wtl3164-inx-enable`, and stops strict mode, with `fpu-host` on and off
(section 11).

**I7. Guest values index host memory only through masks or total
tables.** *Holds:* register fields are 5 bits over 32 registers; the
WTL3132's F, misc, Abin and Adst codes and the WTL3164's XCNT codes
index tables with an entry for every value, and the WTL3164's decoder
compares a word with its rows and indexes nothing; a WTL3164 status
register select of 12 to 15 and a code register byte of 6 or 7 match
no row, so they decode as reserved before any access; a
stage's position is its clock modulo its ring's length or, for a long
stage, an index below two, and its targets come only from control
state, whose restore checks them; the
arithmetic forms exponent fields in unsigned arithmetic and guards every
variable shift (section 10). *Broken by:* an unmasked field used as an
index. *Checked:* the state and bundle fuzzer under AddressSanitizer and
UndefinedBehaviorSanitizer (section 11.5).

**I8. Every result is a function of its operands and the node's
controls, and leaves the caller's floating-point state as it was.**
*Holds:* the two wrappers are the only callers of SoftFloat; each
wrapper saves SoftFloat's thread-local state on entry and restores it
on exit, through one pair of functions; each call sets every SoftFloat
control the result depends on (`softfloat_roundingMode`,
`softfloat_detectTininess`), clears `softfloat_exceptionFlags` and
reads it after; the wrappers use no host floating-point arithmetic; the
fast path sets the host's controls on entry and restores the embedding
program's controls and flags on exit, before any lane falls back to the
wrapper (sections 6.3, 6.4). *Broken by:* a call that relies on a
control an earlier call left; a wrapper exit that skips the restore; a
third caller of SoftFloat; host floating point in a wrapper. *Checked:*
a test calls each wrapper after the other has left different controls
and expects the same results; a test sets distinctive host controls and
flags and distinctive SoftFloat state, runs operations whose lanes take
the fast path, the wrapper and both, and finds every control, flag and
SoftFloat variable as it was (section 11.1); `make check` refuses an
include of `softfloat_cm2.h` outside the two wrappers, the tests and
`research/`.

**I9. Every gap is a labelled rule, recorded where a result uses it.**
*Holds:* each rule is one function or one table entry, which records
its entry where it applies the rule, or, for a WTL3164 lane, whose
entry `w64_readings()` derives from the lane's request and outcome;
either way the entry is recorded in the receive of the word that
decides or issues the instruction, whenever the rule and its
alternative could give a different result, flag, exception or status
code (section 16.2). *Broken by:* a default that silently stands in for
a source; a record made in settling; a recording condition narrower
than the cases the alternative decides differently, such as a
tininess rule recorded only when a result is flushed. *Checked:* a test
per entry exercises it and expects the record, at each case its
alternative decides differently (section 11.3).

## 5. Data model

### 5.1 Control state and the stages of work in flight

The models share one representation of control. Work in flight sits in
*stages*: fixed places in the control state, each holding one result or
one store's word with the clock at whose end it takes effect, and each
owning one slot of the node arrays for its per-node values (section
5.2). The acting word's clock chooses the stage, so no receive
allocates one.

```c
/*
 * What a result writes. Each model uses its own subset, and the bits say
 * how a write is made, the same in every node of a section; the values
 * written are each node's own.
 */
#define FPU_WRITE_REG		0x001	/* register reg: the WTL3132's
					   result; the WTL3164's C value, the
					   ALU's */
#define FPU_WRITE_TEMP		0x002	/* temporary temp: WTL3132 1-3;
					   WTL3164 1 for T0, 2 for T1, from
					   the D value */
#define FPU_WRITE_FLAGS		0x004	/* WTL3132 Zero and Condition;
					   WTL3164 its exceptions into SR3 */
#define FPU_WRITE_STATUS	0x008	/* WTL3132 Status takes the bit */
#define FPU_WRITE_CODE		0x010	/* WTL3164 status code and FPEX */
#define FPU_WRITE_KEEP		0x020	/* WTL3132 flut: a floadrc does not
					   pre-empt its C write */
#define FPU_WRITE_CONDITION	0x040	/* WTL3132 Condition alone: fix and
					   float's range test under M1 */
#define FPU_WRITE_STICKY	0x080	/* WTL3132, with FPU_WRITE_STATUS:
					   Status ORs the bit in, as it does
					   with M8 clear, rather than taking
					   it */
#define FPU_WRITE_DREG		0x100	/* WTL3164 register dreg: the D
					   value, the multiplier's or the
					   divide unit's */
#define FPU_WRITE_CARRY		0x200	/* WTL3164 SR11 bit 4 */
#define FPU_WRITE_FPCN		0x400	/* WTL3164 SR11 bit 5 */
#define FPU_WRITE_TAKEN		0x800	/* WTL3164 SR11 bit 7 ORs the FPEX
					   bit */

/* A result in flight. An empty stage has writes 0 and is all zero. */
typedef struct fpu_result {
	uint64_t	clock;		/* lands at the end of it */
	uint16_t	writes;		/* FPU_WRITE_ bits */
	uint8_t		reg;		/* with FPU_WRITE_REG: 0 to 31 */
	uint8_t		dreg;		/* with FPU_WRITE_DREG: 0 to 31 */
	uint8_t		temp;		/* with FPU_WRITE_TEMP: 1 to 3 */
} fpu_result_t;

/* A store's word in flight. An empty stage is all zero. */
typedef struct fpu_drive {
	bool		valid;
	uint64_t	clock;		/* the word is on the bus in clock + 1 */
} fpu_drive_t;

#define FPU_RESULT_STAGES	3	/* at clock mod 3 (table below) */
#define FPU_LONG_STAGES		2	/* any one the current state leaves
					   empty */
#define FPU_DRIVE_STAGES	3	/* at clock mod 3 */
#define FPU_OPERANDS		3	/* the bus or stored word, A, B */
#define FPU_BANKS		2	/* WTL3132 operand banks, at the
					   forming word mod 2 */

/* Who drove the float bus in a word (design-sprint-fpu.md 6.6). */
typedef enum fpu_bus {
	FPU_BUS_SPRINT,			/* SPRINT's FB read */
	FPU_BUS_FPU,			/* the FPU's store */
	FPU_BUS_UNDRIVEN,		/* all ones */
	FPU_BUS_CONFLICT		/* both: SPRINT's word */
} fpu_bus_t;

/*
 * The WTL3132's instruction formed but not yet decided (section 6.1).
 * Its operands, captured when it formed, sit in operand bank
 * clock mod 2, which only the next control state makes live.
 */
typedef struct fpu_pending {
	bool		valid;
	uint64_t	clock;		/* the word that formed it */
	uint16_t	static_field;	/* the static latch it formed from */
	uint32_t	dynamic_field;	/* the dynamic latch it formed from */
	uint8_t		bus;		/* fpu_bus_t: who drove its bus word */
	bool		unwritten;	/* it read a class its section has
					   not written */
	uint8_t		finishing_writes; /* FPU_WRITE_ bits of the result
					   finishing in its first cycle, 0
					   for none */
	uint8_t		finishing_reg;	/* with FPU_WRITE_REG in them, that
					   result's register; 0 otherwise */
} fpu_pending_t;

/* What every FPU of a section shares; kept once per block. */
typedef struct fpu_control {
	uint16_t	static_latch;	/* fp_instr bits 8:0 at LD STAT */
	uint32_t	dynamic_latch;	/* fp_instr bits 23:0, dynamic word */
	uint16_t	mode;		/* WTL3132 mode register, M12:M0 */
	uint64_t	mode_clock;	/* WTL3132: the acting word of the
					   last fmode */
	uint64_t	code_reg;	/* WTL3164: the code register, the
					   code word C41:C0 (section 6.2) */
	uint64_t	code_clock;	/* WTL3164: the latest status code
					   landed at the end of it */
	uint64_t	fpex_clock;	/* WTL3164: the latest FPEX event
					   took place at the end of it */
	uint64_t	written[2];	/* the section's written classes */
	fpu_pending_t	pending;	/* WTL3132 */
	fpu_result_t	result[FPU_RESULT_STAGES];
	fpu_result_t	longop[FPU_LONG_STAGES];	/* WTL3164 */
	fpu_drive_t	drive[FPU_DRIVE_STAGES];
} fpu_control_t;
```

`fpu_control_t` sits in the part's control state, `sprint_control_t`
(`design-sprint-fpu.md` §5.3), so the part installs it in every block
of a range at commit and restores it once per section. A load, a
register written from the float bus in the step of its word, is next
state of the step (section 5.3), not a stage.

**The pending instruction's notes** are facts of the word that formed
it, which the deciding word cannot see once settling has applied them:
the float bus's driver, whether it read an unwritten class, and what the
result finishing in its first cycle writes. The finishing note keeps
that result's `writes` and register, not a conclusion from them; the
decide derives both overlaps of `wtl3132-same-cycle` from it (section
6.1): the C write that a floadrc's D write pre-empts, unless the result
is a flut's (`FPU_WRITE_KEEP`), or that an fload's own register
overrides, and the Status update an fclsr's clear follows. With the
instruction and the mode, which no word between the forming and the
decide changes, the note also yields the bypasses the forming took, so
the decide records `wtl3132-bypass-precedence` from it.

**The stages.** An acting word a schedules at most one piece of work of
each kind, and the models' timing fixes each kind's clock (sections 6.1,
6.2):

| Stage | Holds | Due | Position | Canonical window at N |
|---|---|---|---|---|
| `result` | the WTL3132's result; the WTL3164's multiplier and ALU results of one instruction | a + 2 | clock mod 3 | N, N + 1 |
| `longop` | a WTL3164 divide or square root | a + L, L from 10 to 30, later while its unload waits | an empty long stage | N to N + 29; with two full, one at N and the other from N + 9 |
| `drive` | a store's, status store's or code register store's word | a on the WTL3132, a + 1 on the WTL3164 | clock mod 3 | N − 1 on the WTL3132; N − 1 and N on the WTL3164 |
| operand bank | the WTL3132 pending instruction's operands | | forming word mod 2 | formed at N − 1 |

A stage's *canonical window* is the set of clocks it can hold in the
canonical state between bundles N − 1 and N, the state settled to N
(section 6.5): every result due before N applied, the drive due at
N − 1 kept for word N's float bus, the WTL3132's instruction of cycle
N − 1 pending.

**Why the stage a receive writes is free** (invariant I5). The receive
at clock c runs on the state settled to c, which holds only the windows
at c. Each ring holds one clock more than its widest window, and the
clock a receive writes is the one just past the window: a result due at
c + 2 takes position (c + 2) mod 3 = (c − 1) mod 3, whose last occupant,
due at c − 1, settling applied; a drive due at c on the WTL3132, or
c + 1 on the WTL3164, takes a position its window's clocks do not; the
instruction formed at c takes bank c mod 2, while the one formed at
c − 1, which this word decides, holds the other. A long operation takes
an empty long stage. The divide rule accepts a long issue at c only
while every long stage in flight is due by c + 1 (section 6.2), and the
receive at c moves only a long stage due at c + 2, so a stage behind
which an issue is accepted lands by c + 1 without moving. The canonical
state at N therefore holds at most two full long stages, and when it
holds two, the earlier is due at N and the later is the issue of N − 1,
due at N − 1 + L, N + 9 or later: the issue at N is then ignored, and
the earlier lands at the end of N. An accepted issue finds at most one
stage full and takes the other, and no two long stages land in one
clock. The latencies are one description in `fpu_impl.h`,
from which the models schedule their stages and restore takes its
windows; static assertions in `fpu.c` check each ring's length, one
more than the widest window, and every latency against its stage's
window, so a longer latency fails the build instead of reaching a full
stage. `fpu_word()` still
checks that each stage it writes is empty, as a defence (section 7.1).

**The written classes** of control: `written` holds a bit per class of
FPU state, bits 0 to 2 for the static latch, the dynamic latch and the
WTL3132 mode, then one per class of the configured model's state: its
node state and, on a WTL3164, the code register's six bytes (section
5.2). Every FPU write covers its whole section, so the bits belong to
the section, beside the rest of its control (invariant I1).

### 5.2 Node state

Each per-node field is an array over the machine's nodes, laid out
block-major as SPRINT's are (`design-sprint-fpu.md` §5.3): the block is
the outermost index and its 32 nodes the innermost, so `w32_reg` is
`[b][r][j]` for register r of node 32b + j. The part allocates the
configured model's arrays only. The order of the middle indices is the
implementer's to tune; the saved form, which is per node, does not
depend on it (section 5.4).

The WTL3132, per node:

| Field | Per node | Holds | Source |
|---|---|---|---|
| `w32_reg[32]` | 32 bits | the register file | WTL3132 pp. 9, 23 |
| `w32_treg[3]` | 32 bits | temporaries 1 to 3 | WTL3132 pp. 16-18 |
| `w32_flags` | 3 bits | Zero, Condition, Status in bits 0 to 2 | WTL3132 pp. 27-28 |
| `w32_result[3]` | 32 bits | each result stage's value | section 6.1 |
| `w32_result_flags[3]` | 3 bits | the flags each result stage writes | section 6.1 |
| `w32_drive[3]` | 32 bits | each drive stage's word | section 6.1 |
| `w32_operand[2][3]` | 32 bits | each bank's bus or stored word, A and B | section 6.1 |

The WTL3164, per node:

| Field | Per node | Holds | Source |
|---|---|---|---|
| `w64_reg[32]` | 64 bits | the register file, in the data sheet's formats | WTL3164 pp. 42-43 |
| `w64_xyt[4]` | 64 bits | the input registers X and Y and the temporary latches T0 and T1 | WTL3164 pp. 42, 61 |
| `w64_sr[12]` | 8 bits | the status registers SR0 to SR11 | WTL3164 pp. 66-69 |
| `w64_lines` | 5 bits | the status code on S3 to S0 in bits 3:0; FPEX, for the clock `fpex_clock` names, in bit 4 | section 6.2 |
| `w64_result_c[3]`, `w64_result_d[3]` | 64 bits | each result stage's C value, the ALU's, and D value, the multiplier's | section 6.2 |
| `w64_result_exc[3]`, `w64_longop_exc[2]` | 8 bits | the result exceptions each stage's instruction raised, in SR3's bit order, which it ORs into SR3 as it lands | section 6.2 |
| `w64_result_code[3]` | 7 bits | the status code a result stage drives in bits 3:0, its FPEX bit in bit 4, its carry in bit 5 and its compare condition in bit 6 | section 6.2 |
| `w64_longop[2]` | 64 bits | each long stage's value | section 6.2 |
| `w64_longop_code[2]` | 5 bits | the status code and FPEX bit each long stage drives | section 6.2 |
| `w64_drive[3]` | 32 bits | each drive stage's word | section 6.2 |

The status registers are node state: STATUS-LOAD takes them from each
node's float bus, so each node computes under its own rounding mode,
FAST mode, enables, controls and bypass setting (section 6.2). The
timing bits of SR0 and SR1 are node state too, held to the modeled
setting by the stop of section 6.2. The code register is not node state:
it is one code word per section, in `fpu_control_t.code_reg`
(section 6.2).

**Written classes.** A class is what one load or result fills whole.
The WTL3132 has 38: its 32 registers, its three temporaries and its
three flags. The WTL3164 has 89: the 64 halves of its registers, the
four halves of X and Y, T0 and T1, the 12 status registers, the status
code and the six bytes CR0 to CR5 of its code register. The code
register is control, but a code register load fills one byte (section
6.2), so each byte is a class: a load writes its byte's class, and a
remembered word's write of the whole register writes all six. A code
register store of byte n reads class CRn and EXCR reads all six, so
each records `fpu-power-up-zero` while a byte it reads is unwritten.
Bit 2, the WTL3132's mode, is unused on a WTL3164, whose classes take
bits 3 to 91 of the two words. The FPU has no per-node write enable,
so a load or a result writes its class in every node of its section,
and a class's written bit is a fact of the section, kept in
`fpu_control_t.written` (section 5.1). Settling sets the bits of the
results it applies, which the canonical state already includes (section
6.5). Every block of a section therefore answers alike whether a class
has been written, on the serial and the sharded path, and a restored
snapshot cannot make two blocks disagree.

**Power-up.** Registers, temporaries, flags, status registers, the
status code, both latches, the mode and the code register start at 0
(`fpu-power-up-zero`; the WTL3164's state at power-up is undefined
[WTL3164 p. 156]).
Cold boot never initializes the WTL3132's temporaries, Condition or
Status, against the data sheet's advice [WTL3132 p. 39; ARC61 tape 2,
cm-optional `paris/hardware/sprint/f6100/wtl3132-init-uc.lisp`], so an
instruction that reads one before a write records the entry, in the
receive that decides it (the pending instruction's `unwritten`, from the
section's written bits).

### 5.3 Next state and memory

**The load list.** A receive writes the step's loads, the registers the
FPU word writes from the float bus in its own step, into the model's
load list, which commit installs through `fpu_commit()` and a stop
drops:

```c
#define FPU_LOADS_MAX	3	/* the most one word makes (below) */

typedef enum fpu_load_target {
	FPU_LOAD_REG,			/* WTL3132 register; WTL3164 register
					   half or integer, by `part` */
	FPU_LOAD_STATUS,		/* WTL3132: fclsr clears Status */
	FPU_LOAD_X,			/* WTL3164 X, by `part` */
	FPU_LOAD_Y,			/* WTL3164 Y, by `part` */
	FPU_LOAD_SR,			/* WTL3164 status register `index` */
	FPU_LOAD_SR_CLEAR,		/* WTL3164 RESET: SR0 to SR11 zero */
	FPU_LOAD_SOURCE			/* WTL3164 the issue's source
					   exceptions: the value's bits 7:0
					   ORed into SR3, and where bit 8 is
					   set FPEX raised and FPEX TAKEN
					   set */
} fpu_load_target_t;

typedef enum fpu_load_part {
	FPU_PART_WORD,			/* the whole 32-bit word */
	FPU_PART_LOW,			/* bits 31:0 */
	FPU_PART_HIGH,			/* bits 63:32 */
	FPU_PART_INTEGER		/* bits 52:21, the rest cleared */
} fpu_load_part_t;

/* One load of a step: what it writes, its value per node elsewhere. */
typedef struct fpu_load {
	fpu_load_target_t target;
	fpu_load_part_t	part;
	uint8_t		index;		/* register or status register */
} fpu_load_t;

/*
 * The step's loads, applied by fpu_commit() in list order, on a WTL3164
 * after the stages due at the end of the word; load k's value for node n
 * sits in fpu_nodes_t.load_value at fpu_at(n, FPU_LOADS_MAX, k).
 */
typedef struct fpu_loads {
	uint8_t		nloads;		/* at most FPU_LOADS_MAX */
	fpu_load_t	load[FPU_LOADS_MAX];
} fpu_loads_t;
```

A WTL3132 word makes at most three loads: the load of the instruction
it decides, the C write a floadrc pre-empts and fclsr's clear of Status
(section 6.1); a WTL3164 word at most three: X and a register from its
transfer, and its issue's source exceptions, since a status load, a
code register load or RESET has EFADD and XCNT zero or decodes as
reserved (section 6.2). The list sits beside the next control state in
the scratch element of the range's first block, and `load_value`, three
32-bit words per node, in the part's scratch arrays
(`design-sprint-fpu.md` §5.3). Each load is applied in list order, so a
later load of one target wins, which the models' rules never need.

**Commit order.** On a WTL3164, `fpu_commit()` for word c first applies
the long stage and then the result stage due at the end of c, as
settling would (section 6.5), empties them in the next control state
and sets their written bits there, and then applies the load list. A
load is therefore the last writer of its word by construction, and the
receive never edits a stage on a load's account (section 6.2). On a
WTL3132 commit applies the load list alone, since its own rules order a
load against a finishing result (section 6.1).

**Memory per node.** The WTL3132: registers 128 bytes, temporaries 12,
flags 1, result stages 12 and their flags 3, drive stages 12, operand
banks 24, 192 bytes of state, and the load values 12: 204. The WTL3164:
registers 256, X, Y, T0 and T1 32, status registers 12, the lines 1,
result stages 48 with their exceptions 3 and codes 3, long stages 16
with their exceptions 2 and codes 2, drive stages 12, 387 bytes of
state, and the load values 12: 399.
Control state adds `sizeof(fpu_control_t)`, about 220 bytes, per block.
The part charges all of it at creation (`design-sprint-fpu.md` §5.5).

### 5.4 The persistent form

The models' state is declared in the part's schema,
`src/sprint/state.schema` (`design-sprint-fpu.md` §5.5;
`design-state-schema.md`), so a snapshot holds it in the array's
section, after SPRINT's own, and its layout lines enter the layout
digest (decision D28). Each node's FPU is a nested owner of the part's
per-node owner, `wtl3132_node` or `wtl3164_node`; the configured
model's has one element and the other model's none. The fields with
several elements per node have fixed counts inside their owner, and the
machine's size enters only through the part's arrays of owners
(`design-sprint-fpu.md` §5.5). Every owner is generated. The control
owners, `fpu_control`, `fpu_pending`, `fpu_result` and `fpu_drive`, are
the structs of section 5.1, generated rather than declared: a declared
struct must hold its fields unpadded, and their 64-bit clocks beside
narrow fields pad. The part's generated types header holds them and
includes `fpu.h`, which holds the constants the models and the schema
share, so the models include the types header and never the part's
generated code. The per-node owners are generated transfer forms, which
the part gathers from the node arrays of section 5.2 and scatters back.
An excerpt of the FPU's part:

```text
owner fpu_control
	means What every FPU of a section shares, kept once per block
	means (design-fpu.md 5.1); all zero on a machine without FPUs.
field static_latch u9 role=canonical
field dynamic_latch u24 role=canonical
field mode u13 role=canonical
	means the WTL3132 mode register, M12:M0
field mode_clock u64 role=canonical
field code_reg u42 role=canonical
	means the WTL3164 code register, the code word C41:C0
field code_clock u64 role=canonical
field fpex_clock u64 role=canonical
field written u64 count=2 role=canonical
	means the section's written classes: latches, mode, the model's
field pending owner:fpu_pending role=canonical
field result owner:fpu_result count=3 role=canonical
	means results due two words after their acting word, at clock mod 3
field longop owner:fpu_result count=2 role=canonical
	means WTL3164 divides and square roots
field drive owner:fpu_drive count=3 role=canonical
	means stores' words, at clock mod 3

owner fpu_result
	means A result in flight: empty with writes 0 and every field zero
	means (design-fpu.md 5.1).
field clock u64 role=canonical
field writes u12 role=canonical
	means the FPU_WRITE_ bits: what it writes
field reg u5 role=canonical
field dreg u5 role=canonical
field temp u2 role=canonical

owner wtl3164_node
	means One node's WTL3164 (design-fpu.md 5.2).
field reg u64 count=32 role=canonical
field xyt u64 count=4 role=canonical
	means X, Y, T0, T1
field sr u8 count=12 role=canonical
	means SR0-SR11
field lines u5 role=canonical
field result_c u64 count=3 role=canonical
field result_d u64 count=3 role=canonical
field result_exc u8 count=3 role=canonical
field result_code u7 count=3 role=canonical
field longop u64 count=2 role=canonical
field longop_exc u8 count=2 role=canonical
field longop_code u5 count=2 role=canonical
field drive u32 count=3 role=canonical
```

The FPU type is a parameter of the schema, so a snapshot of another
type is refused before any element is read (`design-sprint-fpu.md`
invariant I8). The two words of `written` hold the WTL3164's 92 bits,
so the code register's six byte classes need no field of their own and
no layout line; the class numbers are constants of `fpu.h`, and the
relations below check every bit against them.

**Relations.** The part's relation hook calls `fpu_check_state()` for
each section (section 7.1), with N the section's count of clocked
bundles, which the part's restore hook receives from the array
(`design-array.md` §7.2). It checks what the element checks cannot,
from the stage table of section 5.1, the table the receive schedules
by. With `fpu` `none` the part's relation hook itself requires the
control state zero, and `fpu_check_state()` accepts every state. With
an FPU type it checks:

- every stage empty, all zero with its slot zero in every node of the
  section, or holding a clock inside its canonical window at the
  position its clock selects, any position for a long stage, with
  `writes`, `reg`, `dreg` and `temp` allowed for the model and
  the stage; at most two long stages full, and with two, one due at N
  and the other from N + 9 to N + 29, the condition of section 5.1;
- `written` holding no bit beyond the two latches, the mode on a
  WTL3132, and the model's classes;
- every class the section has not written holding 0, as power-up left
  it (`fpu-power-up-zero`): the two latches, and in every node of the
  section the model's classes, on a WTL3132 its registers, temporaries
  and three flags, on a WTL3164 each half of its registers, X and Y,
  T0 and T1, SR0 to SR11 and, while the status code is unwritten, bits
  3:0 of the lines; and on a WTL3164, in the control state, each byte
  of the code register, its code word bits by the byte map of section
  6.2, while that byte's class is unwritten;
  except for the bits results write without writing the class, which
  may be set while it is unwritten: on a WTL3132 Status, which a result
  ORs into under M5 set and M8 clear [WTL3132 p. 28], and on a WTL3164
  the eight exception bits of SR3, which every result and every issue's
  source exceptions OR into, SR11's carry, condition and FPEX TAKEN
  [WTL3164 pp. 73, 81], and bit 4 of the lines, FPEX, which a source
  exception or a status load of SR11 sets before any code lands;
- on a WTL3132: the pending instruction valid and formed at N − 1 once
  N > 0, and invalid and zero at N = 0; its `finishing_reg` 0 unless
  `finishing_writes` holds `FPU_WRITE_REG`; the bank it does not name
  zero in every node; `mode` zero while the mode's written bit is clear,
  and `mode_clock` zero while it is clear and below N once it is set;
  `code_reg`, `code_clock` and `fpex_clock` zero; a result stage's
  `temp` 1 to 3 when it writes a temporary, its `dreg` zero, no
  WTL3164 write bit, and `FPU_WRITE_STICKY` only with
  `FPU_WRITE_STATUS`; the long stages empty;
- on a WTL3164: `pending`, `mode` and `mode_clock` zero; `code_clock`
  zero until the status code is written and below N after; `fpex_clock`
  below N, or zero with bit 4 of every node's lines clear at N = 0; a
  result stage's `temp` 1 or 2 (T0 or T1)
  when it writes a temporary, and none of the WTL3132's write bits; a
  long stage writing only its D value, flags, code and FPEX TAKEN; every
  node's timing bits the modeled setting (section 6.2).

A field's width holds the rest: the pending instruction's `bus` is an
`fpu_bus_t`, the WTL3164's lines and stage codes stay within their
widths and the code register within 42 bits, because the element check
refuses any value above a field's width before the relations run.

A restored state that passes runs on with every stage it writes free
and no two long stages landing in one clock, since the windows and the
long stages' condition are what the argument of section 5.1 starts
from, so capacity needs no rule beyond them. A machine fresh from
power-up, at N = 0 with every written bit clear and every clock zero,
passes, as does every canonical state a run reaches.

**The saved form** is the canonical state, settled to N (section 6.5).
Each stage's slot is saved at the stage's position, and the slot of an
empty stage, or of the bank no pending instruction names, as zero, so
the saved form does not depend on what a free slot held. A position
follows from a clock, and a long operation takes the first empty long
stage when it issues, after the same settling under both settings of
`sprint-lazy`, so lazy and eager runs save the same bytes. The load
list and load values are scratch and never saved.

## 6. Algorithms and behavior

Each labelled rule below names its inference entry; section 16.2 lists
every entry with the condition under which a model records it. Cycle
and word numbers are section clocks (section 1.3).

### 6.1 The WTL3132

**Fields.** The static latch keeps bits 8:0; the WTL3132 uses bit 7,
Cwen- (0 enables the C-port write), and bits 6:4, the function F, and
leaves bits 8 and 3:0 unconnected. The dynamic field is Abin in bits
2:0, Adst1 in bit 3 and Adst0 in bit 4, IOCt 6:5, Encn 7, Mbin- 8, Cadd
13:9, Badd 18:14 and Aadd 23:19 [ARC61 tape 2, cm-optional
`defs/beta/f6101/wtl3132-spec.sbin4`, the field lists; VAS87 p. 25;
WTL3132 p. 32, Fig. 40]. The board's wiring, which the initialization's
mode word and TMC's routines confirm (research survey §44, finding 12):

- the chip's Dadd pins take the Cadd field [VAS87 p. 29], so a load or
  store moves register Cadd;
- with Adst1 in the low bit of TMC's two-bit field, the data sheet's
  encoding [WTL3132 p. 16, Fig. 14] gives TMC's codes: 0 writes
  temporary 3, 1 temporary 1, 2 temporary 2 and 3 none
  [`wtl3132-spec.sbin4`];
- `wtl3132-encn`: TMC's one Encn bit drives Encn0 and Encn1 is 0, so an
  enabled instruction sets Zero to (result = 0) and Condition to
  (result ≤ 0), which TMC's compare table requires [WTL3132 p. 28,
  Fig. 33; ARC61 tape 2, cm-optional
  `paris/hardware/fp/wtl3132/f6101/utilities.lisp`];
- Mbin- = 0 gives the multiplier the B bus and 1 the C bus [WTL3132
  p. 15].

Abin selects the C bus (0), the B bus (1), temporary 2 (2), temporary 1
(3), temporary 3 (4), 2.0 (6) or 0.0 (7); 5 is reserved [WTL3132 p. 18,
Fig. 17]. IOCt is 0 nop, 1 floadrc, 2 fstore, 3 fload [WTL3132 p. 22].
`wtl3132.c` holds these positions and codes as the only tables that
name them.

**The STALL rule** (`wtl3132-stall`; section 16.3 gives the reasons):

- the dynamic latch takes `fp_instr<23:0>` in a dynamic word and holds
  it through every other word; the static latch takes bits 8:0 in an LD
  STAT word [VAS87 p. 22];
- each word forms an instruction from the two latches as they stand
  after it and the word's float bus;
- the instruction formed in word w executes when word w + 1 is a
  dynamic word, and is cancelled otherwise, with no effect on registers,
  temporaries, flags, mode or the float bus, as a cancelled instruction
  has none on the chip [WTL3132 pp. 30-31].

The documented rule, under which a word's STALL cancels the instruction
the same word forms [VAS87 p. 22; WTL3132 p. 30], and a rule under
which it cancels the next word's, both contradict the shipped image.
The rule above fits it, and so does one other: the documented STALL
with the static field reaching the chip one word ahead of the dynamic
(research survey §44, finding 13; section 15). No recovered word
separates the two. They part at both ends of a run of dynamics, and only
the next word shows where a run ends, so the rule is recorded in every
dynamic word, and strict mode stops at the first floating-point
instruction of a WTL3132 machine, cold boot's FPU probe included. A
test-only build of `wtl3132.c` pairs the latches by the alternative, and
the pinned tests of section 11.3 run under both rules.

**Executing.** For an instruction formed in word w and decided at
w + 1, in each node, cycle k being word w + k − 1:

| Cycle | Effect |
|---|---|
| 1 | operands: A from R[Aadd], or the float-bus word when the instruction loads with Aadd = Dadd and M3 is set (input bypass); B from R[Badd], the old value even when Badd = Dadd; both read before the cycle's register writes land [WTL3132 pp. 9, 20, 23] |
| 1 | fload: R[Dadd] takes the float-bus word, raw, with no flush; floadrc: the same, and the word goes on the C bus, where the instruction's own C-bus operands take it, pre-empting the C write of the instruction finishing in this cycle unless that instruction is a flut [WTL3132 pp. 22, 24] |
| 1 | fclsr clears Status [WTL3132 p. 28] |
| 1 to 3 | fstore: reads R[Dadd] in cycle 1, or under M4 the result of the instruction finishing in cycle 1 whose Cadd equals Dadd and whose C write is enabled (output bypass); drives it in cycle 2 into cycle 3: a drive at w + 1 [WTL3132 pp. 20, 22, 24] |
| 2 | ABin and a C-bus MBin operand: a temporary, the C bus or a constant, as it stands in cycle 2 |
| 2 to 3 | the function of F: multiply in cycle 2, ALU and rounding in cycle 3 [WTL3132 pp. 11-13] |
| 4 | a result at w + 3: R[Cadd] if Cwen- is 0, the temporary Adst names, Zero and Condition if Encn is set, Status by the function [WTL3132 pp. 9, 16, 27-28] |

**Where each effect is computed.** Word w captures the cycle-1 operands
and an fstore's word into operand bank w mod 2, which only the next
control state makes live (section 5.1), and notes in the pending
instruction who drove its bus word, whether it read a register,
temporary or flag its section has not written, and what the result due
at w writes and to which register (section 5.1). Everything else waits for
the deciding word w + 1, in which the part acts under both settings of
`sprint-lazy`:

- the cycle-1 writes, an fload's or a floadrc's, the C write a floadrc
  pre-empts and fclsr's clear, are loads of word w + 1 (section 5.3),
  and the instruction word w + 1 forms reads its registers and Status
  through the load list, so it sees them exactly as at the end of
  cycle 1;
- the cycle-2 operands are read in word w + 1's receive: a temporary as
  the settled state holds it, since a temporary written in cycle 2
  reads its old value (`wtl3132-same-cycle`), and the C bus by the rule
  below, from the result due at w + 1 or the floadrc's own word;
- the arithmetic runs; the result takes the result stage of clock
  w + 3, and an fstore's word, copied from the bank, the drive stage of
  clock w + 1; and the instruction's readings are recorded.

A step that stops after the decision drops the loads and the next
control state, and leaves the instruction pending. With M0 or M11 set,
an instruction whose Aadd or Badd equals the Cadd of the instruction
finishing in its cycle 1 takes that result instead (internal bypass),
except when that instruction's C write is disabled [WTL3132 p. 20]; the
production mode leaves both off. Where input and internal bypass would
both give A, input bypass wins (`wtl3132-bypass-precedence`): the data
sheet describes each mode alone [WTL3132 pp. 9, 20, 23], and the
production mode sets M3 without M0, so no recovered routine meets the
case. The forming notes the finishing result's C write (section 5.1),
and the decide derives the case from that note, the instruction and the
mode, and records the entry, so an instruction that is formed but not
decided records nothing.

**The C bus.** A floadrc puts its word on the C bus in its first cycle,
and its own multiplier and ALU inputs that select the C bus receive it
[WTL3132 p. 24]. Any other C-bus operand, MBin as well as ABin, takes
the result written in the instruction's second cycle, or 0 when none is
written; a floadrc forming in that cycle does not reach it
(`wtl3132-c-bus`: the data sheet describes only a floadrc's own C-bus
inputs, which MBin and ABin receive by the end of the first cycle,
skewed by one cycle from the programmer's view because ABin is not
delayed, and calls the pre-empted register's contents undefined
[WTL3132 p. 24]). So no instruction's operands
depend on whether a later instruction executes.

**Functions.** F selects [WTL3132 p. 12, Figs. 9-10]:

| F | Function | Result |
|---|---|---|
| 000 | misc | by Badd, below |
| 001 | fsubr | ABin − A |
| 010 | fsub | A − ABin |
| 011 | fadd | A + ABin |
| 100 | reserved | `wtl3132-reserved-op` |
| 101 | fmna | −(A × MBin) + ABin |
| 110 | fmns | −(A × MBin) − ABin |
| 111 | fmac | (A × MBin) + ABin |

Misc functions by Badd [WTL3132 pp. 12, 14, 28, 37-42]: 0 fclsr, which
clears Status; 1 fstsr, which drives the status word on the bus when
IOCt is fstore, Status in bit 0 and 0 in the other bits, with a store's
timing; 3 fmode, which loads M0 to M4 from Aadd, M5 to M9 from Cadd and
M10 to M12 from Abin and takes effect when it is decided; 4 fabs; 5
float; 6 fix; 7 flut; 2 and 8 to 31 are reserved. fclsr and fstsr write
no register, since their C-bus result has no defined value
(`wtl3132-misc`, which also covers fstsr's upper bits). Under Encn, fabs
with M1 set writes Zero and Condition 0, fix and float with M1 set write
Condition 0 for an operand in range (`FPU_WRITE_CONDITION`), and with
M1 clear fix and float leave both flags unchanged
(`wtl3132-monadic-flags`: the data sheet tabulates the flags of the six
arithmetic functions [WTL3132 pp. 25-26, Figs. 32, 33] and gives fix
and float's range test [WTL3132 p. 40], not the monadic functions'
other flag effects). Section 6.3 gives each function's arithmetic.

**Reserved codes.** F = 100, misc codes 2 and 8 to 31 and ABin code 5
have no defined meaning [WTL3132 pp. 12, 18]. An instruction that uses
one writes nothing: no register through the C port, no temporary and no
flag; its I/O control acts as for any instruction
(`wtl3132-reserved-op`). Cold boot's WTL3164 probe issues such
instructions to a WTL3132 (`design-sprint-fpu.md` §6.12), so they do
not stop at decode.

**Flags and FPEX.** Encn gates Zero and Condition. The six arithmetic
functions set Status on overflow. Status is held clear while M5 is 0,
accumulates when M8 is 0, and with M8 set follows each arithmetic
instruction, cleared by one that does not overflow [WTL3132 pp. 27-28,
31, 37] (the per-instruction meaning of "not sticky" is part of
`wtl3132-misc`). The FPEX pin carries Status, copied on the fourth
cycle of the instruction as its register write lands, active high when
M8 is set and inverted otherwise [WTL3132 p. 28]. An instruction
*underflows* when its result is tiny by the test of section 6.3, step
4, which `wtl3132-underflow` labels; two more readings cover what
underflow does to Status:

- `wtl3132-underflow-status`: TMC observed that adds and subtracts that
  underflow raise FPEX as if they overflowed, and multiplies do not
  [CMIS p. 37; ARC61 tape 2, cm-optional
  `paris/hardware/fp/wtl3132/f6101/wtl3132-vp-macros.lisp`]. Status is
  set for an underflowing fadd, fsub or fsubr and for nothing else,
  exact cancellations and fused instructions with a nonzero addend among
  the nothing else;
- `wtl3132-m2-underflow`: the data sheet reserves mode bit M2 [WTL3132
  p. 37], while TMC's initialization calls it the control that signals
  FPEX on underflow, left disabled [`wtl3132-init-uc.lisp`; FPALG
  pp. 81, 83]. With M2 set, every underflowing arithmetic instruction
  sets Status. The production mode clears M2.

**Status outputs.** `fpu_status_lines()` gives, for word c, the outputs
as they stand at the end of cycle c − 1: FPEX from Status and M8, ZERO
from Zero and FPCN from Condition, the lines the board wires to status
lines 0, 1 and 2 (`design-sprint-fpu.md` §6.6). The flags change when
the result of cycle 4 lands, so a capture in word w + 4 takes the
flags of the instruction formed in word w [WTL3132 p. 28, Fig. 34a].

**Modes.** The model implements M0, M1, M2, M3, M4, M5, M8 and M11. M6
(coprocessor load mode), M9 (double pump) and M12 (Y late) select bus
and pin options of the board's wiring, and M7 and M10 are reserved and
kept at 1; none of them changes the model (`wtl3132-mode-bits`). The
production mode is 0x5B8: input and output bypass, FPEX enabled, active
high and not sticky, fix toward −∞, no internal bypass
[`wtl3132-init-uc.lisp`]. An instruction computes under the mode in
effect when it is decided; the data sheet leaves the effect of a mode
change on instructions in flight undefined and tells software to discard
the three results after an fmode [WTL3132 pp. 14, 39], so an instruction
decided within three words after an fmode records `wtl3132-mode-change`.
The mode's written bit says whether an fmode has been decided since
power-up, and `mode_clock` dates the last; before the first, no
instruction records the entry.

**Undefined combinations.** The data sheet leaves three same-cycle
combinations undefined [WTL3132 pp. 9, 17, 22, 35]. Under
`wtl3132-same-cycle`: a C-port write and a D-port write of one register
in one cycle leave the D port's word; an instruction that reads a
temporary in the cycle an earlier one writes it reads the old value; and
a register whose C write a floadrc pre-empts takes the loaded word,
which the C bus carries in that cycle (the data sheet calls its contents
undefined [WTL3132 p. 24]). fclsr's clear lands after a Status update
of the same cycle, under the same entry. An fstore followed by an fload
sooner than two I/O nops apart puts two drivers on the float bus, which
`float-bus-conflict` covers (`design-sprint-fpu.md` §6.6).

**Revision.** The model is revision F, the one the data sheet documents
[WTL3132 p. 61]. The 6.1.04 image also runs on revision A, adding a NOP
before load pipes that revision F ignores [ARC61 tape 2, cm-optional
`cmis/uc/f6101/defs.lisp`, `cmis/uc/f6101/mi-fpu-pipes.lisp`].

### 6.2 The WTL3164

The model follows Weitek's data sheet for the part [WTL3164]; in this
section a bare page number cites it, its PDF and printed pages being
equal. TMC's 1991 code and definitions give what the sheet cannot: how
the CM-2's boards wire the chip, the modes cold boot loads and the
timing the image relies on. Research survey §57 compares the sheet with
the earlier sources and with TMC's code point by point, and manual §6.3
describes the part.

**The code word and the boards' wiring.** In every cycle the chip
executes a 42-bit code word, C41 to C0: FUNC in C41..C37, the selects
AAIN in C36, ABIN in C35, MAIN in C34 and MBIN in C33, the register
addresses AADD in C32..C28, BADD in C27..C23, CADD in C22..C18 and DADD
in C17..C13, EFADD in C12..C8, the transfer code XCNT in C7..C4, and in
C3..C0 the WTL3364's Y and Z port fields [pp. 7, 105-106]. The
WTL3164's code port has 38 pins, C41 to C4 [pp. 6, 105]; p. 177 gives
the part 42 code inputs in Weitek's XL systems, which the pin lists
contradict, and the model follows pp. 6 and 105. C3..C0 reach the
WTL3164 only through the code register's bytes CR3 and CR4, which a
load must give zeros there [p. 94] (*The code register*, below). The
boards drive the 38 pins from 33 latch bits [ARC61 tape 2, cm-optional
`defs/beta/f6101/wtl3164-spec.sbin4`, the field lists; NS32580
pp. 20-21; research survey §44, finding 14], bit by bit:

| Latch bits | Field | Code word bits |
|---|---|---|
| static 8:4 | FUNC | C41..C37 |
| static 3 | ABIN | C35 |
| static 2 | AAIN | C36 |
| static 1 | MAIN | C34 |
| static 0 | MBIN | C33 |
| dynamic 23:19 | AADDR | AADD, C32..C28 |
| dynamic 18:14 | EFADDR | EFADD, C12..C8 |
| dynamic 13:9 | CDADDR | CADD, C22..C18, and DADD, C17..C13 |
| dynamic 8:4 | BADDR | BADD, C27..C23 |
| dynamic 3:0 | XCNT | C7..C4 |

The static latch does not hold the selects in the chip's order: a
straight shift of the latch into C41..C33 would swap AAIN and ABIN.
`w64_code_word()` in `wtl3164.c` forms the code word from the two
latches by this table, with C3..C0 zero, since the WTL3164 has no pins
for them, and a test sets each latch bit alone and checks the code word
bit it drives (section 11.1). It and the code register's byte map
(below) are the only code that names a bit position of the code word,
and every instruction the model executes, a board's word or the code
register's, goes through one decoder from that word. The wiring changes
the chip's rules in these places and nowhere else:

- *One register for C and D.* The ALU writes R[CADD] and the multiplier
  and the divide unit write R[DADD] [pp. 42-43]. With both addresses
  from CDADDR, an instruction that uses both units writes one register,
  and the ALU's write wins [p. 45]: a concurrent multiply-add leaves
  only its sum in the register file, and a chained one its sum in the
  register and its product in the temporary latch.
- *The FPCN output reaches no status line.* The status lines carry FPEX
  and S3 to S0 (`design-sprint-fpu.md` §6.6), so the model gives a
  compare's condition only through SR11 bit 5, and TMC's compares read
  the status code instead [ARC61 tape 2, cm-optional
  `paris/hardware/fp/wtl3164/f6101/compares.lisp`].
- *The static persists.* The static latch holds its function across the
  dynamic words that follow, so each dynamic word issues the latched
  function with its own registers and transfer. TMC's code issues a
  static and then a run of dynamics, and some of its dynamics run under
  a static an earlier pass left (*Decoding*, below).
- *The divide clock* runs at twice CLK (`wtl3164-divide-timing`, below).

TMC's code passes some statics as 32-bit arguments whose bits 27:16
carry something else: in the integer multiplies a status code for the
microcode to test the captured status against, and in the multiply-adds
a second static [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3164/f6101/defs.lisp`, the status-decoding
constants; `signed-integer-multiplies.lisp`; `mult-adds.lisp`, the
static argument]. Only bits 8:0 reach the latch.

**Issue.** A dynamic word issues an instruction, under the static latch,
in its own word. Any other word issues nothing and leaves work in flight
running: TMC's WTL3164 pipes assume boards without the WTL3132's stall
bug [ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-w64-pipes.lisp`], and
the image's stores and status captures cross words without a dynamic
part on time, so those words count as cycles of the chip
[`cmis/uc/f6101/ucmacros.lisp`;
`paris/hardware/sprint/f6100/wtl3164-init-uc.lisp`]. Everything an issue
computes is computed in the receive of its dynamic word, where its
readings are recorded. STALL- held in one cycle cancels the instruction
of the next [pp. 6, 21, 84], and TMC's pipes issue dynamic words, a
double divide's operation among them, right after words without a
dynamic part, so the boards do not assert STALL- in a word without a
dynamic part that precedes a dynamic word (research survey §62.1,
finding 11). Whether they assert it in other such words, which would
show status code 4 in their slots [p. 64], no source settles; such a
word puts no code on the lines (`wtl3164-status-lines`, section 16.3).

**Decoding.** The instruction set summary lists every encoding, and an
encoding it does not list is reserved [pp. 102, 152-155]. `wtl3164.c`
holds the listing as one table, `w64_functions[]`, one row per listed
encoding, each a mask and a value over the whole code word:

```c
/*
 * One encoding of the WTL3164's instruction listing [WTL3164 pp. 152-155].
 * A code word w is this row when (w & mask) == value.
 */
typedef struct w64_function {
	uint64_t	mask;		/* the code word bits the row fixes */
	uint64_t	value;		/* their values, zero outside mask */
	const char	*mnemonic;	/* the listing's, for traces */
	uint8_t		kind;		/* w64_kind_t: how it issues */
	uint8_t		op;		/* w64_operation_t: what it computes;
					   a chained row's add */
	uint8_t		product;	/* w64_operation_t: a chained or
					   concurrent row's product */
	uint8_t		a;		/* w64_select_t: the first operand */
	uint8_t		b;		/* w64_select_t: the second */
	bool		v_first;	/* a chained row's add takes V first */
	uint8_t		precision;	/* W64_SINGLE, W64_DOUBLE or
					   W64_INTEGER */
	uint16_t	writes;		/* FPU_WRITE_ bits of its stage */
	bool		remembered;	/* the chip writes it into the code
					   register [p. 87] */
} w64_function_t;
```

A row holds no units or status column. The unit an issue occupies
follows from its kind and writes by p. 152's rule, `.fd` the multiplier
and `.fc` the ALU, a compare the multiplier, in one function
(`occupies_multiplier()`), and the status it writes from its kind and
operation; the function tables below give both for the reader.

Every row's mask covers FUNC, the selects the row fixes, BADD for FUNC
31, and C3..C0, which every row fixes at 0; a status or code register
transfer's mask also covers EFADD and XCNT, which the sheet requires to
be zero there [pp. 93, 148, 150]. A word decodes to the row it matches,
and a word that matches no row is reserved. The decoder compares the
word with the rows in order and takes the first match; it runs once per
issued word. Every code word therefore decodes to exactly one entry, no
word stops at decode, and every reserved case comes from the rows: the
decoder holds no check of its own. A unit test checks that no two rows
overlap, so the first match is the only one, and that the rows
reproduce the listing (section 11.3).

A row's fixed selects must match: FMUL with AAIN set, a MONADIC
instruction of groups 4 to 7 with AAIN set and one of groups 8 to 15
with MAIN set are reserved, and so is group 0 under any select pattern
but its three. Research survey §62.3 decodes TMC's dynamic words under
both readings, and three routines issue words no row matches. The
router's send-to-queue index processor and the time-sharing save and
restore of the register file issue MONADIC with all four selects set,
0x1FF, which TMC's microcode constructor assembles for a static that
names no selects, and make their loads and stores under it with BADDR 0
[ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/sprint-router.lisp`, the queue index
processor; `paris/hardware/sprint/f6100/general-accessors.lisp`, the
register-file save and restore]: 138 words of the 6.1.04 image's WTL3164
layout, beside 640 in its test microcode. The double-precision mod-pi
argument reduction loads the low half of Y with BADDR 0 under the DFLOAT
static its band issued just before, which makes the word group 0 with
AAIN and ABIN set
[`paris/hardware/transcendentals/f6101/mod-pi-imps.lisp`, the
reduction's constant load]. Decoded as reserved, each word makes its
transfer, which each routine needs. Decoded leniently, as EXCR, each
would issue the code register's word, transfer included, in place of its
own [p. 87]: the router and time sharing would move none of their data,
and Y would keep the wrong constant. The other words found to decode
differently, two per call of the FFT's load-transposers, run under a NOP
an earlier routine left and write R9, which the FFT does not read; the
single-precision polynomial evaluation's first band runs under whatever
static its caller left, which the census leaves open. The model takes
the strict reading (`wtl3164-undefined-op`; section 16.3). That the chip
makes the transfer of a word no row matches is an inference from TMC
shipping these routines, not an observation.

**Reserved encodings.** A reserved instruction writes no register,
latch or status register, raises no exception, drives no status code
and occupies no unit; its transfer happens, the transfer field being
independent of the operation [p. 19], and the code register takes its
word, as it takes any issued word (`wtl3164-undefined-op`: the sheet
calls reserved codes unpredictable [p. 102]). The rows leave reserved
FUNC 6, 14, 28 and 30, FADD-SUB with MAIN and MBIN both set, a chained
form with AAIN and ABIN both set, FUNC 19 and 23 with MBIN clear,
MONADIC groups 11, 13 and 16 to 31, every select pattern the listing
does not give, a status register number of 12 to 15, a code register
byte of 6 or 7, a status or code register transfer whose C12..C0 are
not zero, and every word whose C3..C0 are not zero. TMC's status and
code register transfers leave C12..C0 zero [ARC61 tape 2, cm-optional
`imps/f6102/impass-constructors.lisp`; `wtl3164-init-uc.lisp`]. Cold
boot's WTL3132 statics decode on a WTL3164 to listed functions, FUNC 8
and 11 with every select 0, and none stops (`design-sprint-fpu.md`
§6.12; research survey §62.3).

**Registers, data types and transfers.** The register file holds 32
registers of 64 bits; X and Y, the input registers, and T0 and T1, the
temporary latches, are as wide [pp. 42, 61]. A double or a 64-bit
logical value fills a register; a single occupies bits 63:32, a
single-precision result clears bits 31:0, and a load of a single leaves
them; a 32-bit integer occupies bits 52:21, and an integer load or
result clears bits 63:53 and 20:0 [pp. 42, 117, 125, 137]. An operation
reads a single from bits 63:32 and an integer, as two's complement, from
bits 52:21 [pp. 42, 158]; a latch holds a product as a register would
(`wtl3164-chained`: the sheet says only that the register formats do not
apply to the latches [p. 42]). XCNT moves one 32-bit word per dynamic
word over the board's single bus [pp. 15-17]:

| XCNT | Transfer |
|---|---|
| 0 | none |
| 1, 2, 3 | store the low half, the high half or the integer of R[EFADD] |
| 4, 8, 12 | load the low half, the high half or the integer of Y |
| 5, 6, 7 | load the low half, the high half or the integer into X and R[EFADD] |
| 9, 10, 11 | into R[EFADD] only |
| 13, 14, 15 | into X only |

In I/O mode 8, which cold boot sets, a load is single-pump and
undelayed: it takes the bus with its code word and writes in the second
half of that word, as a load of the step (section 5.3) [pp. 18-19, 22].
A store is a single-pump delayed-data store: it reads its register in
its word and drives the bus one word later than an undelayed store
would [pp. 18, 20, figures 28-29], so its word takes the drive stage of
clock w + 1 and SPRINT latches it in w + 2 (`design-sprint-fpu.md` §6.6;
section 6.5). A double crosses the bus in two dynamics, one per half, in
either order, and each dynamic issues the latched instruction with its
own transfer, so a routine makes the first issue harmless. Weitek's
examples move the low half first and start the operation with the high
half [pp. 19, 23-28], as CMIS's example of a double add does [CMIS
p. 30]. TMC's own routines move the high half first: the double divide
sends it under the NOP static CMIS requires of a divide's first dynamic
[CMIS p. 32; ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3164/f6101/basics.lisp`, the double divide], and
its other double operations and its multiply-adds let the first dynamic
issue a dummy operation [`basics.lisp`; `mult-adds.lisp`, the vp loop].
The model needs no rule for the order: each load writes its half, and
every issue reads the registers as they then stand.

**Operands and bypass.** A select of 1 takes a register and 0 an input
register: AAIN and MAIN choose R[AADD] or X, ABIN and MBIN R[BADD] or Y
[p. 152]. The multiplier and the divide unit take the MAIN and MBIN
operands and the ALU the AAIN and ABIN operands [pp. 58, 117, 152]; the
function tables below give the exceptions, the chained forms and the
MONADIC operations. A compare takes the MAIN and MBIN operands, X and Y
for selects of 0, as p. 152 and every other instruction page give and as
TMC's compares require: their constant form compares X with Y and reads
the sign of the difference from the status code [ARC61 tape 2,
cm-optional `paris/hardware/fp/wtl3164/f6101/compares.lisp`]. p. 114,
which gives Y and X, is read as a slip.

A register is read in the first half of a word and written in the second
[pp. 43-44, 50]. With SR1's bypass bit set in a node, an operand or a
store that reads a register written at the end of the issuing word, by a
result or by a load, takes the written value; with it clear, the old
one [pp. 47-50, 72]. X and Y are always bypassed, so an operation
takes X or Y as its own word's load leaves them [p. 47], and the
temporary latches are always bypassed [p. 62]. When a load, the ALU and
the multiplier write one register in one word, the load wins, then the
ALU, for writes and bypass alike [pp. 45, 47]. The model applies the
writes at the end of a word in that order by construction: commit
applies the long stage, then the result stage, D value before C value,
then the word's loads (*Writes at the end of a word*, below). A bypassed
read takes the value that order leaves, through one function,
`w64_end_of_word()`: X and Y as the word's loads leave them; a register,
where the node's bypass bit is set, as the stages due at the end of the
word and then the word's loads leave it, and otherwise as it stood when
the word began; and a latch as the result stage due then leaves it.
Bypass chooses between values the node already has, so it is per-node
data and changes no timing.

A value bypassed between data types gives an unpredictable result,
except double to double or logical, logical to logical, integer to
integer or logical, and single to single [p. 101]; the model passes the
written bits on (`wtl3164-bypass`). No stage records a data type, so
every bypassed register read records the entry, the allowed pairs
included: over-recording, which is safe (section 16.2), costs less than
state the bypass alone would read. The sheet's one erratum, a quotient wrong in at
most 1 per cent of divides whose divisor is a bypassed result of the
same precision [p. 207], is not modeled (section 2.3).

**Timing.** The multiplier and the ALU have three stages. An instruction
issued in w writes its result in the second half of w + 2 [pp. 50-53],
the result stage of clock w + 2 (section 5.1); the 1991 code stores a
result three dynamics after its operation, or two with bypass
[`paris/hardware/fp/wtl3164/f6101/defs.lisp`]. Stage 1 detects the
source exceptions and stage 3 rounds and detects the result exceptions
[pp. 52, 57]. The three-cycle multiplier mode, which changes only the
integer and double multiplies [pp. 52, 54-56], is a setting the
front-end initialization accepts and no recovered call selects
(*Timing settings*, below).

**The divide and square-root unit.** FDIV, DFDIV, FSQRT and DFSQRT run
in the divide unit. It reads its operands through the multiplier's
selects in its issue word, and while it works the multiplier and the ALU
take other instructions. When its loop ends it unloads through the
multiplier into R[DADD], in the first word from issue + L − 2 in which
the issued instruction does not use the multiplier, and the result is
written in the second half of the second word after the unload starts
[pp. 58-59]. L is the latency from the issue to the first instruction
that can use the result through the bypass: 10 for a single divide, 16
for a single square root, 17 for a double divide and 30 for a double
square root, with the divide clock at twice CLK [p. 60]. The boards run
it at twice CLK (`wtl3164-divide-timing`): CMIS's waits for the four
operations, 8, 14, 14 and 28, and TMC's pipe source, which names
latencies of 10, 16, 17 and 30, fit those figures and fall far short of
once CLK's, 17, 28, 31 and 57 [CMIS pp. 31-32; `mi-w64-pipes.lisp`;
research survey §57]. Counted word by word in the 6.1.04 image, TMC's
delay pipes issue the next long operation at issue + L − 1, except the
double divide's, which waits L − 3, 14, and then sends the next pair's
static, first dynamic and divide static, so that its next divide comes
at issue + L + 1; every pipe captures the status at issue + L + 1 and
issues no multiplier instruction in between, so no unload waits. Paris's
tangent, ln, log2 and log10 issue four divides 9 words apart in single
precision and 16 in double, issue + L − 1, or one word more when the IMP
executor's loop-closing word falls between, and read each quotient L or
more words after its divide [ARC61 tape 2, cm-optional
`paris/hardware/transcendentals/f6101/trig-imps.lisp`,
`scaling-imps.lisp`; research survey §62.1]. At once CLK each of these
issues would meet an operation still in its loop.

In terms of stages, a long operation issued at w takes a long stage of
clock w + L. The receive at c moves a long stage of clock c + 2, whose
unload would start in word c, to clock c + 3 when the instruction the
word issues uses the multiplier; the units each function uses are in
`w64_functions[]`. A word that issues nothing leaves the multiplier
free, so settling never moves a long stage.

A second long operation issued before the first has reached the
multiplier's second stage is ignored, and one issued when the first is
in that stage is accepted, with both operations' entries in the status
registers' queues at risk [p. 60]; p. 100 says more broadly that a
second divide or square root issued while the unit is busy is ignored
and the results are unpredictable. So an issue at c is ignored while a
long stage has clock c + 2 or later: it writes nothing, raises nothing,
drives no code and occupies no unit; its transfer happens and the code
register takes its word (`wtl3164-divide-overlap`). A divide or square
root occupies the divide unit, not the multiplier, so its issue,
accepted or ignored, never delays an unload. An accepted issue finds
every long stage in flight due by c + 1, so at most one is full, and
takes the other (section 5.1).

**Functions.** The dyadic functions [pp. 109-129, 152-153]. Below,
"MAIN" and the like name the selects' operands; x and y are the MAIN
and MBIN operands of the integer, logical and minimum functions, which
run in the multiplier [p. 52]; D and C are the multiplier's and the
ALU's write ports, and T the latch:

| FUNC | Function, by the selects that choose it | Fixed selects | Units | Writes | Status |
|---|---|---|---|---|---|
| 0, 1, 2; 8, 9, 10 | concurrent multiply with add, reverse subtract or subtract; single, double | | multiplier and ALU | D ← MAIN × MBIN; C ← AAIN + ABIN, −AAIN + ABIN, AAIN − ABIN | floating, both units |
| 3; 11 | FMUL; DFMUL | AAIN, ABIN 0 | multiplier | D ← MAIN × MBIN | floating |
| 4; 12 | FADD-SUB; DFADD-SUB: (MAIN, MBIN) (0, 0) add, (0, 1) reverse subtract, (1, 0) subtract | not (1, 1) | ALU | C ← AAIN + ABIN, −AAIN + ABIN, AAIN − ABIN | floating |
| 5; 13 | FCMP; DFCMP: (AAIN, ABIN) (0, 0) equal, (0, 1) greater, (1, 0) less, (1, 1) unordered | | multiplier | SR11 bit 5 ← the condition on MAIN and MBIN | compare |
| 7; 15 | FDIV; DFDIV | AAIN, ABIN 0 | divide unit | D ← MAIN ÷ MBIN | floating |
| 16, 17, 18; 20, 21, 22 | chained multiply, or pass, with add, reverse subtract or subtract; single, double | AAIN, ABIN not both 1 | multiplier and ALU | D and T ← X or Y (MAIN 0 or 1) × R[BADD], or X or Y passed when MBIN is 0; C ← R[AADD] + V, −R[AADD] + V, R[AADD] − V | floating, both units |
| 19; 23 | chained FFDMUL, single × single, or FDDMUL, single × double, into a double, with a double add | AAIN, ABIN not both 1; MBIN 1 | multiplier and ALU | as FUNC 20 | floating, both units |
| 24 | FADDI: (AAIN, ABIN) (0, 0) x + y, (0, 1) −x + y, (1, 0) x + y + carry, (1, 1) −x + y − 1 + carry | | multiplier | D ← the integer; SR11 bit 4 ← its carry | integer |
| 25 | ILOG: (AAIN, ABIN) (0, 0) and, (0, 1) or, (1, 0) xor, (1, 1) the MBIN operand | MAIN 0 in (1, 1) | multiplier | D ← the 64-bit value | logical |
| 26; 27 | FMULIL; FMULIM | AAIN, ABIN 0 | multiplier | D ← the low; high word of the integer product | integer |
| 29 | MINMAX: ABIN 0 minimum, 1 maximum | AAIN 0 | multiplier | D ← the chosen operand | logical |
| 31 | MONADIC, by BADD (below) | | | | |
| 6, 14, 28, 30 | reserved | | | | |

V, the chained add's second operand, is T0 for (AAIN, ABIN) (0, 0), T1
for (1, 0) and R[BADD] for (0, 1); the product goes to T0, T1 or, for
(0, 1), to no latch [pp. 121, 153]. FDDMUL's single is X or Y and its
double R[BADD], in the order of its operands [pp. 120-121].

The MONADIC functions, FUNC 31 [pp. 130-140, 154-155]. Groups 4 to 7
take the MAIN operand, AAIN being fixed at 0, and groups 8 to 15 the
AAIN operand, MAIN being fixed at 0 [pp. 131, 137]:

| BADD | Function, by (ABIN, MBIN) | Units | Writes | Status |
|---|---|---|---|---|
| 0 | NOP with every select 0; RESET with MBIN alone set; EXCR with ABIN alone set | none; EXCR the issued word's | RESET: SR0 to SR11 ← 0 | none |
| 1 | the code register: ABIN 0 stores and 1 loads byte n = 4 MBIN + 2 AAIN + MAIN, 0 to 5 | none | a load: CRn | none |
| 2 | STATUS-STORE of SRn, n = 8 ABIN + 4 MBIN + 2 AAIN + MAIN, 0 to 11 | none | | none |
| 3 | STATUS-LOAD of SRn, n the same | none | SRn | none |
| 4 | (0, 0) DFSQRT, (1, 0) FSQRT | divide unit | D | floating |
| 5 | (0, 0) FABSI, (0, 1) FNEGI, (1, 0) FADDIC, x + carry, (1, 1) FNEGIB, −x − 1 + carry | multiplier | D; FNEGI, FADDIC and FNEGIB set SR11 bit 4 | integer |
| 6 | (0, 0) DFPASS, (0, 1) DFABS, (1, 0) FPASS, (1, 1) FABS | multiplier | D | pass |
| 7 | (0, 0) CLR, MAIN 0; (0, 1) NEG, bit 63 inverted; (1, 0) NOT; (1, 1) MOV | multiplier | D | logical |
| 8 | (0, 0) DFIXR, (0, 1) DFIX, (1, 0) FIXR, (1, 1) FIX | ALU | C ← the integer | integer |
| 9 | (1, 0) DFLOAT, (1, 1) FLOAT | ALU | C | floating |
| 10 | (0, 0) DFCNVT, double to single, rounding; (1, 0) FDCNVT, single to double | ALU | C | floating |
| 12 | (0, 0) SLL, (0, 1) SCL, (1, 0) SLR, (1, 1) SAR | ALU | C | logical |
| 14 | (0, 0) DFUDE, (0, 1) DFUDI, (1, 0) FUDE, (1, 1) FUDI | ALU | C | wrap |
| 15 | (0, 0) DFDW, (1, 0) FDW | ALU | C | wrap |
| 11, 13, 16 to 31 | reserved | | | |

Group 4's MBIN, group 9's ABIN and the MBIN of groups 10 and 15 are
fixed as the table shows them [p. 154]. The functions by their status
column:

- *Floating* functions compute IEEE 754 under the node's rounding mode
  with the chip's rules (*Exceptions*, *Arithmetic*, below). FLOAT, to
  single precision, truncates whatever the mode, a deviation the sheet
  marks [p. 130]; DFLOAT and FDCNVT are exact and DFCNVT rounds by the
  mode [pp. 130-131]; FIX and DFIX truncate and FIXR and DFIXR round by
  the mode [pp. 130, 132].
- *Both units.* A concurrent or chained instruction runs the multiplier
  and the ALU in one word [pp. 116, 119]. A chained instruction's
  product goes to R[DADD] and its latch at w + 2, with the multiplier's
  timing, and its add takes the latch as the results landing at the end
  of its own issue word leave it: the product of the most recent chained
  multiply into that latch, issued two or more words earlier
  [pp. 61-63, 119]. Weitek's sum of eight products runs so [p. 61], and
  so do TMC's stencils, whose every word adds the product the chained
  word two words earlier latched [ARC61 tape 2, cm-optional
  `cmis/uc/f6101/mi-general-stencil-2.lisp`]. MBIN 0 passes X or Y
  through the multiplier as FPASS or DFPASS of the instruction's
  precision does (`wtl3164-chained`: p. 153 calls it a pass). With
  CDADDR shared, the register keeps the sum.
- *Compares* write no register [p. 114]. They drive 0 for equal, 4 for
  greater, 5 for less and 15 for unordered [p. 64], and set SR11 bit 5
  to whether the condition AAIN and ABIN choose holds, which a
  STATUS-STORE issued two words later sees [pp. 81, 83]. An ordered
  condition with a NaN operand raises NaN, and the unordered condition
  raises nothing [p. 115]. p. 161 lists among the invalid operations a
  compare by greater-than or less-than of unordered operands, which the
  compare map does not mark as raising INV; the model follows the map,
  and reads a denormal as zero [p. 114] and raises no DNRM for it under
  either setting of DNRM CONTROL (`wtl3164-compare`).
- *Integer* functions compute in 32-bit two's complement [p. 128]. With
  x' the complement of x, FADDI forms x + y, x' + y + 1, x + y + carry
  and x' + y + carry, FNEGI x' + 1, FADDIC x + carry and FNEGIB
  x' + carry, and each of them sets SR11 bit 4 to the carry out of bit
  31 of its sum; FABSI and the multiplies leave the carry [p. 81]
  (`wtl3164-integer-results`: the status maps mark the carry written by
  FMULIL and FMULIM too [figure 125, p. 124], only read by FADDIC and
  FSUBIRC [figure 126] and untouched by FNEGI and FADDIC [figure 154,
  p. 139]). A
  carry written by an instruction issued at w is used by a carry form
  issued at w + 2 [p. 82], so an instruction reads SR11 bit 4 as the
  result due at the end of its issuing word leaves it. IOVF is raised
  when FADDI, FABSI, FNEGI, FADDIC or FNEGIB overflows the signed 32-bit
  range, and when FMULIL's signed 64-bit product does not fit in 32
  bits; FMULIM, which delivers the high word, never raises it
  (`wtl3164-integer-results`: the map marks IOVF for these instructions
  without the condition [p. 124]; Paris's WTL3164 integer multiplies
  read IOVF's code after FMULIL to set the overflow flag [ARC61 tape 2,
  cm-optional
  `paris/hardware/fp/wtl3164/f6101/signed-integer-multiplies.lisp`]).
- *Logical* functions act on 64 bits, raise no exception, set no sticky
  flag and change no status register [pp. 81, 126-130, 155]. MOV drives
  no status code [p. 137], and the model gives the other logical
  functions none either (`wtl3164-logical`). The shifts move the 64
  bits one place: SLL and SLR shift a 0 in, SCL rotates left and SAR
  keeps bit 63 [p. 130]; CLR gives 0, NOT the
  complement, and NEG inverts bit 63 [pp. 136, 155]. Minimum and
  maximum serve floating values of either precision and unsigned
  integers and never read a denormal as zero [p. 128]; the model
  compares the two 64-bit operands as sign-magnitude values, which
  orders doubles, singles in the high half and unsigned integers alike,
  and gives the first operand when they are equal (`wtl3164-logical`).
  A logical result bypassed into a floating-point operation, which the
  sheet forbids [pp. 126, 130, 155], gives its bits (`wtl3164-bypass`).
- *Passes.* FPASS and DFPASS copy their operand and FABS and DFABS clear
  its sign; a NaN passes FPASS and DFPASS unchanged and leaves FABS and
  DFABS with sign 0 [p. 159]. They raise NaN for a NaN operand and DNRM
  for a denormal one under DNRM CONTROL 1, read a denormal as zero, and
  drive the status code [pp. 137-138].
- *Wrap* functions convert between the denormal, wrapped and unrounded
  numbers an IEEE trap handler uses [pp. 155, 159-160]. A wrapped number
  (WNRM) is a denormal normalized by shifting its fraction left k places
  until the hidden bit is 1, with its sign, the fraction without the
  hidden bit and an exponent field of 1 − k in two's complement; an
  unrounded number (UNRM) has a fraction, a hidden bit of 1 and a
  wrapped exponent field [pp. 159-160]. FDW and DFDW wrap a denormal
  operand; Weitek's predecessor tabulates the same encoding, 0x00000001
  giving 0x75000000 [WTL1164 p. 41]. FUDE and DFUDE read an unrounded
  operand's exponent field as the arithmetic writes an unrounded
  result's (`wtl3164-unrounded`, *Arithmetic* below) and deliver
  (−1)^s × 1.f × 2^(e − bias), its sign copied, rounded to the format;
  FUDI and DFUDI do the same for an operand already inexact [WTL1164
  p. 42]. The WTL3164's status register map for these functions marks
  no rounding mode, no sticky flag and no FPEX TAKEN, and is the shifts'
  map [p. 135, figures 147-148], while the predecessor's examples round
  and raise UNF and INX [WTL1164 p. 42]. The model follows the WTL3164's
  map and takes the values from the predecessor (`wtl3164-wrap`): an
  unwrap rounds to nearest even whatever the node's mode, FUDI and
  DFUDI as if a nonzero bit lay below the fraction; no wrap function
  sets a sticky flag or raises FPEX; FDW and DFDW pass an operand that
  is not a denormal unchanged; and every wrap function drives the class
  code of its result.

**Exceptions.** The eight exceptions, from SR3 bit 7 down, are NaN,
invalid operation (INV), division by zero (DVZ), denormal operand
(DNRM), overflow (OVF), underflow (UNF), inexact (INX) and integer
overflow (IOVF) [pp. 66-68]. NaN, INV, DVZ and DNRM are *source*
exceptions, judged on the operands in stage 1, and OVF, UNF, INX and
IOVF are *result* exceptions, judged in stage 3 [pp. 52, 57]. An
operation raises source exceptions or result exceptions, never both
[pp. 64, 73]. The wrapper gives each lane's exceptions as a mask in
SR3's bit order (section 6.3), by these rules:

| Exception | Raised when | Basis |
|---|---|---|
| NaN | a floating operand is a NaN, quiet or signalling; not by a compare on the unordered condition, nor by a minimum, maximum, logical or wrap function, which read bits or fields | pp. 115, 128, 159, 161; `wtl3164-exceptions`; `wtl3164-wrap` |
| INV | no operand is a NaN, and the operation is a magnitude subtraction of infinities, 0 × ∞, 0/0, ∞/∞ or the square root of a value below zero; the root of −0 is −0, with none | p. 161 |
| DVZ | a finite nonzero value is divided by zero | p. 161 |
| DNRM | a floating operand is denormal and SR2 bit 4, DNRM CONTROL, is 1; never by a compare, minimum, maximum, logical or wrap function | pp. 67, 73, 115, 128; `wtl3164-wrap` |
| OVF | the result, rounded with an unbounded exponent, exceeds the format's largest finite value | p. 161 |
| UNF | the result, rounded to the format's precision with an unbounded exponent, is nonzero and below the format's smallest normal value | p. 161 |
| INX | the delivered result differs from the exact result | p. 161 |
| IOVF | an integer result or a conversion to integer leaves the signed 32-bit range | pp. 124, 161; `wtl3164-integer-results` |

p. 161 also lists an operation with a NaN operand among the invalid
operations. The chip has an exception and a code of its own for a NaN
operand, which outrank INV's [pp. 64, 67-68], and the compare map marks
the NaN flag alone [p. 115], so the model raises NaN without INV
(`wtl3164-exceptions`). The conversions to integer raise NaN, DNRM, INX
and IOVF at most, and the passes NaN and DNRM [pp. 132, 138].

Each exception sets its sticky flag in SR3 whether or not it is enabled,
except that under DNRM CONTROL 0 a denormal operand reads as zero and
sets neither DNRM nor INX nor UNF [p. 73]. SR2 holds six enables, NaN in
bit 7, INV 6, DVZ 5, OVF 3, INX 1 and IOVF 0, and two controls, DNRM
CONTROL in bit 4 and UNF CONTROL in bit 2 [p. 67]. An enabled exception
raises FPEX, and in IEEE mode an underflow raises it whether or not
anything enables it; FAST mode ignores UNF CONTROL [p. 73]. UNF has no
enable bit, so in FAST mode it raises no FPEX (`wtl3164-underflow`,
which decides a FAST-mode tiny result whole; the INX that comes with it
can). DNRM has no enable bit either: DNRM CONTROL 1 makes a denormal
input "cause exception" [p. 67], which the model takes as raising FPEX
(`wtl3164-dnrm-fpex`).

**The overflow result under an enabled OVF** is open, and the model
labels its choice. The sheet gives an overflow the infinity or the
largest finite value that the rounding mode gives the result's sign
[p. 161], and no instruction's map marks the OVF enable among the bits
that change a result [pp. 110-139]. PARIS60's release notes for 6.1 say
that machines with double-precision accelerators deliver IEEE 754's
"biased" result for an overflow [PARIS60 p. 707], the trap-enabled
result, whose exponent is scaled down by 192 in single and 1536 in
double precision [IEEE754 §7.3]. Paris's 1991 WTL3164 routines store the
chip's result unchanged and only OR the captured FPEX, and for a divide
a test of codes 13 and 14, into the overflow flag, and its
initialization turns SPRINT's floating-point exception signal off, so
Paris rescales nothing (research survey §62.2): if the release note is
right, it describes the chip itself, under cold boot's SR2, which
enables OVF. The sources conflict. The model delivers the sheet's value
and records `wtl3164-trap-results` at every overflow in a node whose OVF
enable is set, which under cold boot's modes is every overflow a Paris
program makes (section 16.3).

The maps of the add, multiply, divide and chained instructions mark the
INX enable among the bits that change their results, without saying how
[pp. 110, 112, 118, 122]; the precision conversion's map marks UNF
CONTROL there instead [p. 134], the bit p. 67 makes result-changing, so
the arithmetic maps are the likelier slip. The model reads the INX
enable as an enable only (`wtl3164-inx-enable`) and UNF CONTROL as
choosing an underflow's form (*Arithmetic*, below).

An enabled source exception raises FPEX at the end of the instruction's
issue word, and an enabled result exception at the end of the word its
result is written in, w + 2 for the multiplier and the ALU; FPEX is
pulsed, high for one cycle [pp. 71-72, 74-75]. A long operation's source
exceptions raise FPEX at the end of its issue word too, since it reads
its operands then [p. 58], and its result exceptions at the end of the
word its result lands in (`wtl3164-long-source-fpex`; TMC's divide
pipes find division by zero in the captured status code with FPEX
clear, as their comment says [`mi-w64-pipes.lisp`, the divide's status
reader]). The sticky flags join SR3 as figure 71 shows: a result
exception's at the end of the word its result is written in, and a
source exception's at the end of the word after the issue [p. 75]. The
model ORs a source exception's flags in at the end of the issue word,
through the issue's source load (section 5.3), which no STATUS-STORE
can tell from the chip's timing, since the issue word issues no store;
a result exception's flags land with the result. Every enabled
exception also sets FPEX TAKEN, SR11 bit 7, in its node. The chip sets
it two cycles after the cycle that detected the exception [p. 81;
figure 71, p. 75]: at the end of the word after the issue for a source
exception, and of the word after the landing for a result exception.
The model sets it with FPEX. For a source exception no store can tell
the two apart; for a result exception a STATUS-STORE of SR11 issued in
the word the result lands in reads 1 where the chip still shows 0
(`wtl3164-fpex-taken`).

**Status codes and the status lines.** Each result drives S3 to S0 with
a code [p. 64]: 0 and 1 for +0 and −0, 2 and 3 for +∞ and −∞, 4 and 5 for
exact finite results by sign, 6 and 7 for inexact ones, 8 IOVF, 9 OVF,
10 and 11 an unrounded result, exact or inexact, 12 DNRM, 13 DVZ, 14 INV
and 15 NaN; when several apply the highest wins [p. 64]. The model reads
codes 0 to 7, 10 and 11 as classes of the delivered value, of which one
applies, and 8, 9 and 12 to 15 as exceptions that outrank it: a zero
drives 0 or 1 even when inexact, and an integer result is classed by its
value (`wtl3164-status-classes`). A compare drives its outcome. Floating,
integer, pass, compare and wrap functions drive a code; logical
functions, status and code register transfers, NOP, RESET, reserved
encodings and ignored long operations drive none. The integer codes
TMC's definitions name are the unit status codes of SR6, SR10 and SR11,
which never reach the pins [p. 77].

A code is valid from the second half of the word its result is written
in to the first half of the next, and the pins hold it until another
operation updates them [pp. 64-65]. When the ALU and the multiplier
finish in one word, the chip shows the ALU's code in the second half of
that word and the multiplier's in the first half of the next [p. 65,
figure 58], and a long operation's code follows its unload with a
multiplier's timing [p. 64]. The model keeps one code per node. A
result writes its code into `w64_lines` and its clock into `code_clock`
as it lands. When an ALU result and a multiplier or divide-unit result
land in one word, the lines keep the ALU's code: commit and settling
apply the long stage before the result stage, and a result stage holds
the ALU's code where its instruction drives one. That is the code the
pins show at the end of the landing word, which is when
`fpu_status_lines()` samples them for SPRINT's capture in the next word
(`design-sprint-fpu.md` §6.6); a capture that sampled later in that
word would take the multiplier's (`wtl3164-same-clock-code`). A product
that overflows, code 9, beside an infinite sum, code 2, so shows only
the 2.

FPEX sits beside the code, in bit 4 of `w64_lines`, with `fpex_clock`,
the clock of the last FPEX event. Whether an event writes FPEX is
control, the same in every node of the section, and each write gives
every node a 0 or a 1: every issue of an instruction that drives a code
writes it through its source load at the end of its word, every result
or long stage that drives a code writes it as it lands, and every
status load of SR11 writes it, 1 where the loaded FPEX TAKEN is set
[p. 81]. No write depends on whether some node raises FPEX, so
`fpex_clock` follows the fields and the clock alone (invariant I1). A
write ORs into the bit where `fpex_clock` already holds its clock and
replaces the bit and the clock otherwise. Writes reach the bit in clock
order, a word's stages before its loads, so the outcome does not depend
on their order within a clock. `fpu_status_lines()` gives, for word c,
S3 to S0 from the code, and FPEX where `fpex_clock` is c − 1 and the
node's bit is set. The
board wires FPEX to status line 0 and S0 to S3 to lines 1 to 4
(`design-sprint-fpu.md` §6.6), so SPRINT captures an instruction's code
at w + 3, a source exception's FPEX at w + 1 and a result exception's at
w + 3; TMC's captures follow each result by one word [`basics.lisp`;
`mi-w64-pipes.lisp`]. A word without a dynamic part leaves the lines as
they are (`wtl3164-status-lines`, *Issue* above).

**Status registers.** There are twelve 8-bit status registers
[pp. 66-69]. SR0 holds FAST mode in bit 0, the rounding mode in bits 2:1
(nearest, toward zero, toward +∞, toward −∞), internal NEUT in bit 3,
reserved bits 5:4, sticky FPEX in bit 6 and the three-cycle multiplier
in bit 7; SR1 the I/O mode in bits 4:0, delayed FPEX in bit 5, bypass in
bit 6 and the IEEE software-underflow bit in bit 7; SR2 the enables and
controls; SR3 the sticky flags; SR4 to SR10 the destination addresses
and unit status codes of the multiplier's, the ALU's and the latches'
last two results, in two-entry queues, and the divide unit's last
destination; SR11 the divide unit's status in bits 3:0, the carry in bit
4, the last compare's condition in bit 5, DSR-in-progress in bit 6 and
FPEX TAKEN in bit 7 [pp. 66-69, 76-81]. STATUS-LOAD loads SRn from bus
bits 31:24 at the end of its word, the other bits being required zero,
and STATUS-STORE drives SRn in bits 31:24 with a store's timing, its
other bits undefined [pp. 69-70]. The model:

- holds SR0 to SR2 as loaded, and SR3 as loaded with each instruction's
  flags ORed in (*Exceptions*, above);
- writes SR11's carry, condition and FPEX TAKEN as the chip does (above)
  and computes DSR-in-progress for a store at c: 1 while a long
  operation in flight lands at c + 2 or later, so has not started its
  unload [p. 58], whatever a load wrote into the bit [p. 81]. The chip
  sets the bit in the third cycle of the operation and clears it in the
  cycle before the result is written [p. 81]; nothing else issues in a
  long operation's issue word [p. 58], so only a store in the next word
  could see 1 where the chip shows 0, and no word sequence makes one. A
  STATUS-STORE of SR11 needs the MONADIC static naming SR11, 0x1FE, and
  a word that loads the static latch carries no dynamic part, so a store
  at w + 1 needs 0x1FE latched for the long issue at w too. No long
  operation issues under it: the divides have statics of their own, and
  the square roots fix AAIN at 0, which 0x1FE sets [pp. 152, 154]. EXCR,
  which issues the code register's word under the static latched, takes
  the static naming SR8, so a store after it names SR8. The earliest
  store of SR11 after a long issue at w is at w + 2, where the model and
  the chip both read 1, and the bit rests on no entry;
- holds SR4 to SR10 and SR11's bits 3:0 as a status load or RESET left
  them, and does not model the queues (`wtl3164-status-registers`): no
  recovered routine uses their values; TMC's routines that save and
  restore the status registers copy all twelve as they are, and its
  initialization clears SR3 to SR11 [`wtl3164-init-uc.lisp`, the mode
  register load, store and initialization; research survey §57,
  finding 20, and §62.3];
- reads every status register for a STATUS-STORE as the end of the
  store's word leaves it (*Writes at the end of a word*, below), as the
  chip lets a store issued two words after an add or a compare see its
  carry or condition [pp. 82-83], and drives 0 in bits 23:0
  (`wtl3164-status-store`), as cold boot's comparison of whole words
  requires;
- ignores a status load's bits 23:0, which the sheet requires to be
  zero [p. 69] (`wtl3164-transfer-bits`).

A status load of SR11 sets FPEX TAKEN as loaded, and one that sets it
raises FPEX at the end of its word; DSR-in-progress ignores the loaded
bit [p. 81]. A mode change takes effect in the next word [p. 66], and
an operation in flight completes under the modes it issued with
(`wtl3164-mode-change`: the sheet warns only that a change may corrupt
work in progress [p. 66]). RESET zeroes SR0 to SR11 at the end of its
word [p. 140], selecting I/O mode 0 [p. 156]. Cold boot resets the chip
and then loads SR1 = 0x48, SR0 = 0x01 and SR2 = 0x28: I/O mode 8 with
bypass on, FAST mode with round to nearest and the modeled timing, OVF
and DVZ enabled, DNRM CONTROL and UNF CONTROL 0 [`wtl3164-init-uc.lisp`;
manual §6.3]. The file's change log gives SR1 as 0x68, which would
select delayed FPEX, but its code loads 0x48, and the model follows the
code (research survey §62.3). Strict mode stops at every
WTL3164 cold boot: the initialization clears T0 and T1 with chained
passes of X, which record `wtl3164-chained` [`wtl3164-init-uc.lisp`,
step 5], and the FPU probe reads the mode registers back with
STATUS-STOREs, which record `wtl3164-status-store`
(`design-sprint-fpu.md` §6.12).

**Writes at the end of a word.** The writes due at the end of word c
land in one order: the long stage due at c, then the result stage due
at c, its D value before its C value, then the word's loads in list
order (`fpu_commit()`, section 5.3). A load is therefore the last writer
of its word by construction, and no rule masks a stage on its account.
For a whole register this is the sheet's order: the load wins over the
ALU and the ALU over the multiplier [p. 45], for bypass as for writes
[p. 47]. The code register has one writer per word [p. 93]. The other
cases the sheet does not order, and the model's order decides them
(`wtl3164-load-supersedes`): a load of one half of a register leaves
the landing result's other half; a status load leaves the loaded value,
whatever a landing result ORs into SR3 or writes into SR11; and RESET
leaves every status register zero. A landing result's FPEX still pulses
when RESET or an SR11 load clears FPEX TAKEN in its word, so FPEX can
rise with TAKEN 0. Every read of a value as the end of a word leaves
it, a bypassed operand, a STATUS-STORE's register, a carry form's carry
or a chained add's latch, reads it in this order, through
`w64_end_of_word()`.

**Timing settings.** The model implements cold boot's timing: SR0 bits
7:3 clear, for the two-cycle multiplier, pulsed FPEX, the reserved bits
the sheet requires zero and internal NEUT off; SR1 bit 5 clear, for
undelayed FPEX; SR1 bit 7, the software-underflow bit, clear, as the
sheet asks of a system without IEEE trap handlers [p. 67]; and I/O mode
8 [manual §6.3], or mode 0, which RESET and power-up leave. A status
load that would give some node any other value of those bits stops as
`part-unmodeled` before it changes anything (section 16.3). Mode 0's
loads are mode 8's and its stores drive the bus one word earlier
[pp. 18, 20]; the model transfers in mode 0 as in mode 8
(`wtl3164-io-mode`), and cold boot loads mode 8 before its first store.
No node ever holds another timing, so control stays the same in every
node of a section (invariant I1), and restore refuses a node that does
(section 5.4). Decode cannot see the latched static, so `fpu_may_stop()`
names `wtl3164-status-load` for every WTL3164 dynamic word whose BADDR
is 3, the status-load group, and whose EFADDR and XCNT are zero, the
only words that can decode to a status load; the part declares the stop
for them (`design-sprint-fpu.md` §6.1), which sends them to the serial
path, where the receive's range is the whole section and its check sees
every node (invariant I1). The receive raises the stop only when the
word decodes to a load of SR0 or SR1 and some node's byte selects
another timing. The stop names the action and, as its chip, the even
chip of the first such node. TMC's routines load only cold boot's
timing settings: Paris's EXP and EXP2 load SR0 with round toward −∞ and
then with cold boot's 0x01, which changes the rounding mode alone
[ARC61 tape 2, cm-optional
`paris/hardware/transcendentals/f6101/scaling-imps.lisp`, the
exponential IMPs]. Its front-end accessors can load any value into any
status register and take a multiplier latency for the initialization,
and its
diagnostics load and read the registers too [ARC61 tape 2, cm-optional
`imps/f6102/wtl3164-accessors.lisp`; research survey §62.3]: a
run that selects another timing through them stops. The marked words
include ordinary ones, since R1 and R3 are registers like any other
outside the transfer groups. Research survey §62.1 counts them: 37
literal words of the image's WTL3164 layout, all but one status or code
register transfers, and 50 dynamic arguments of TMC's WTL3164 IMPs, 32
of them operations on R1 or R3 in the polynomial and exponential IMPs.
How often they run sets the cost of their serial path, which `TODO.md`
tracks measuring. FAST mode, the rounding mode, the enables, the controls,
the sticky flags and bypass are node state: each node computes under
its own.

**The code register.** The code register remembers the last instruction
issued, so that a trap handler can re-execute it [p. 87]. The chip
writes it with every issued code word except a status or code register
transfer and EXCR, and not while STALL-, NEUT- or ABORT- kills the word
or FPEX TAKEN is set [pp. 87, 90-92]. It loads the register at the edge
after the word clocks in, so that a kill input at that edge can keep
the old word [p. 90]; that edge ends the issuing word. The model keeps
the register in the control state as the 42-bit code word, `code_reg`,
and writes it at the end of every dynamic word whose row is
`remembered`, every row but the status and code register transfers and
EXCR; a word that issues nothing is no instruction. On the chip a node
whose FPEX TAKEN is set keeps an older word; the model writes every
node's alike (`wtl3164-code-register`), since code registers that
differ between the nodes of a section would make EXCR issue different
instructions in one section, which invariant I1 excludes. The entry is
recorded in the receive of the word whose write the chip would refuse
in some node: a remembered word issued while some node of the section
has FPEX TAKEN set, as the state the receive reads holds it. That state
sets TAKEN no later than the chip does (`wtl3164-fpex-taken`), so the
test finds every word in which the chip keeps an older word. From that
write on, the model's register and that node's differ until a write
both make. A later STATUS-LOAD that clears TAKEN does not bring them
back together, so a test of TAKEN when the register is read could miss
the difference; the write is where the model departs from the chip, and
it is where the entry is recorded. TMC's code clears TAKEN only through
RESET and status loads of SR11, at cold boot, in the front end's reset
and status writes and when time sharing restores the status registers
[research survey §62.3, finding 11]. After an enabled exception in a
section, the entry is therefore recorded at every remembered word until
one of those runs, and the exception has recorded its own entry first
under cold boot's SR2 (`wtl3164-trap-results`,
`wtl3164-long-source-fpex`).

The register travels in six physical bytes, CR0 to CR5, in bus bits
31:24 [pp. 93-94]:

| Byte | Bus bits 24 to 31 hold code word bits |
|---|---|
| CR0 | C8, C9, C10, C11, C12, C13, C14, C15 |
| CR1 | C16, C17, C28, C29, C30, C31, C32, C18 |
| CR2 | C19, C20, C21, C22, C37, C5, C6, C7 |
| CR3 | C4, C1, C2, C3, C38, C39, C40, C41 |
| CR4 | C23, C24, C25, C26, C27, C0, C35, C36 |
| CR5 | C33, C34 in bits 24 and 25 |

A load takes the byte from bits 31:24, CR5's six high bits being
don't-cares, and ignores bits 23:0 (`wtl3164-transfer-bits`); a store
drives it in bits 31:24 with a store's timing, CR5's six high bits and
bits 23:0 zero [p. 93]. The bits of CR3 and CR4 that hold C3..C0 must be
loaded with zeros [p. 94]; a load that sets one makes a word no row
matches, so EXCR issues it as a reserved encoding. A code register load
that gives every node of the section the same byte replaces that byte of
`code_reg` and writes that byte's class (section 5.2); one that gives
nodes different bytes stops as `part-unmodeled` before it changes
anything, as `wtl3164-code-load`, which `fpu_may_stop()` names for every
dynamic word whose BADDR is 1 and whose EFADDR and XCNT are zero. TMC's
code loads zeros, to clear the register, and bytes a code register store
saved, to restore it [`imps/f6102/fpu-accessor-imps.lisp`;
`wtl3164-init-uc.lisp`, the code register load and store]; a store
drives the same byte in every node of a section, so restoring a saved
register does not stop.

EXCR issues the code register's word in place of its own, its operation
and its transfer alike [pp. 87, 140]: the word goes through the same
decoder, with its own registers, its C and D addresses apart if a load
made them differ, and its transfer uses the EXCR word's bus. The
register keeps the word. A row that is not `remembered`, a status or
code register transfer or EXCR, which only a code register load can
put in the register, gives EXCR the reserved entry
(`wtl3164-code-register`), so EXCR never issues itself and never meets
the stops above. Under the strict reading TMC's code never issues EXCR
(research survey §62.3).

**Arithmetic.** IEEE 754 in the node's rounding mode, in single and
double precision [pp. 157-161], except:

- *Denormal operands.* A floating operand that is denormal reads as
  zero with its sign. Under DNRM CONTROL 0 it raises nothing [p. 73],
  and under DNRM CONTROL 1 it raises DNRM [p. 67]. The units cannot
  operate on a denormal [p. 159]; reading it as zero under DNRM CONTROL
  1 too, and the zero's sign, are `wtl3164-denormal-operand`. An
  operation with an operand read as zero gives an exact result or a
  source exception, so DNRM never meets a result exception. Minimum,
  maximum and the logical functions read bits [p. 128], and the wrap
  functions their operand's fields.
- *NaN results.* An operation with a NaN operand, or an invalid one,
  delivers the default NaN, sign 0 with exponent and fraction all ones:
  0x7FFFFFFF in single and 0x7FFFFFFFFFFFFFFF in double precision
  [pp. 159, 161], which Paris's NaN constants match [ARC61 tape 2,
  cm-optional `paris/hardware/transcendentals/f6101/paris.lisp`].
- *Division by zero* delivers the infinity of the quotient's sign
  [p. 161].
- *Overflow* delivers the infinity, or the largest finite value of the
  format, that the rounding mode gives the result's sign, with OVF and
  INX [p. 161]; with OVF enabled that is a labelled reading
  (`wtl3164-trap-results`, *Exceptions* above).
- *Underflow.* A result is *tiny* when, rounded to the format's
  precision with an unbounded exponent, it is nonzero and below the
  format's smallest normal magnitude; an exact zero is not [p. 161].
  - *FAST mode.* A tiny result is zero [p. 71, figure 66; NS32580
    p. 22], with the sign of the result, and sets the UNF and INX
    sticky flags; UNF raises no FPEX (`wtl3164-underflow`). Figure 66
    lists "underflow exception" for IEEE mode and only the zero for
    FAST mode; the model reads the figure as saying that FAST mode does
    not signal the underflow, and keeps the flags because p. 73 sets a
    sticky flag for every exception whatever the enables and names the
    one case, a denormal operand under DNRM CONTROL 0, that sets none,
    and p. 161 defines UNF and INX by the result.
  - *IEEE mode, UNF CONTROL 0.* It is an unrounded normalized number:
    the significand rounded in the node's mode, with UNF and code 10, or
    11 when the rounding was inexact [pp. 64, 67, 71, 159-160], and INX
    when it was inexact. Its exponent field holds the biased exponent
    modulo 2^8 or 2^11. A tiny result's biased exponent is at most 0
    and above −2^8 in single precision, p. 160 giving −171 as the
    least, and above −2^11 in double, so the field determines it: a
    field E reads as E − 2^8, or E − 2^11, for E ≥ 1 and as 0 for E = 0
    (`wtl3164-unrounded`: the sheet gives the range and not the
    encoding [pp. 159-160]; the predecessor's unwrap examples fit it
    [WTL1164 p. 42]).
  - *IEEE mode, UNF CONTROL 1.* It is rounded [p. 67], which the model
    takes as IEEE 754's denormalized result, with UNF and, when inexact,
    INX (`wtl3164-unf-control`).

  In IEEE mode every underflow raises FPEX [p. 73].
- *Conversions to integer.* An operand out of range, or an infinity,
  gives the integer of its sign nearest the range, 0x7FFFFFFF or
  0x80000000, with IOVF; a NaN gives 0x7FFFFFFF with NaN
  (`wtl3164-conversions`: the sheet gives the exceptions and not the
  values [pp. 132, 161]; Weitek's predecessor gives these values
  [WTL1164 pp. 40-41], and the controller delivers the largest or
  smallest integer with IOVF's trap disabled [NS32580 pp. 7-8]). DFIX
  of 2147483647.5 gives 2147483647 with INX and code 6, DFIX of
  −2147483648.5 gives −2147483648 with INX and code 7, and DFIXR of
  2147483647.5 rounded to nearest is out of range.

The labelled arithmetic rules are section 16.3's readings. The fast
path's domain excludes every case in which one changes a value, and the
entries a lane records come from its outcome whichever path computed it
(sections 6.3, 6.4).

### 6.3 Reference arithmetic

**One wrapper per FPU.** `wtl3132_arith.c` and `wtl3164_arith.c` are the
only callers of SoftFloat, each through `src/fpu/softfloat_cm2.h`.
SoftFloat 3e is built with its controls and flags thread-local and with
round to odd (design §2.2; the Makefile's SoftFloat flags), so shard
threads compute independently. Every call into SoftFloat is preceded by
setting every control the result depends on, `softfloat_roundingMode`
and `softfloat_detectTininess`, and by clearing
`softfloat_exceptionFlags`, and is followed by reading the flags; no
wrapper relies on a value an earlier call or another wrapper left
(invariant I8). Each wrapper's entry saves SoftFloat's three
thread-local variables and its exit restores them, through
`cm2_softfloat_enter()` and `cm2_softfloat_leave()` in
`softfloat_cm2.h`, the one boundary every wrapper call passes, so a
wrapper leaves SoftFloat's state as it found it on every return path.
The wrappers use no host floating-point arithmetic: they handle values
as bit patterns, scale them by adjusting exponent fields in unsigned
integer arithmetic and compute with SoftFloat, whose arithmetic is
integer, so the host's floating-point controls cannot reach a wrapper's
result and a wrapper changes no host flag. No result takes SoftFloat's
own choice where the FPU's behavior differs from IEEE 754 or IEEE leaves
a choice: NaN results, NaN and out-of-range conversions to integer, and
compare results come from the FPU's rules, never from SoftFloat's
specialization. A wrapper takes one operation over the range's nodes,
with the operands and controls as arrays, and returns the results and
flags; every labelled rule of sections 6.1 to 6.3 that decides a value
is applied in it. The entries a lane records do not depend on which
path computed the lane. The WTL3132's wrapper reports its own, each of
which needs an operand, an addend, a result or a function that the fast
path's domain excludes (section 6.4). The WTL3164's come from
`w64_readings()`, a function of the lane's request and outcome that the
model calls for every lane, whichever path computed it (*Readings*,
below).

**WTL3132.** For fsubr, fsub, fadd, fmna, fmns and fmac:

1. *Operands.* A denormal becomes zero with its sign [WTL3132 p. 43].
   An operand whose exponent field is 255, an infinity or a NaN by
   IEEE's reading, is not detected as special [WTL3132 p. 43]. In fadd,
   fsub and fsubr, the functions that use the ALU only, its fraction is
   cleared, as the data sheet's clamp of NaNs to infinity does [WTL3132
   p. 14], and the result, 1.0 x 2^128 with the operand's sign, enters
   the operation as a finite value. In fmac, fmna and fmns it enters as
   the finite value 1.f x 2^128. Both are `wtl3132-special-operands`.
   Every operand is then exact in double precision. For example, fadd
   of 0x7FC00001 and 0xFF400000 is 2^128 − 1.5 x 2^127 = 2^126,
   0x7E800000.
2. *Operation.* The operation in double precision, rounded to odd: the
   product of two singles is exact, so fmac, fmna and fmns round once,
   with no rounding between the multiply and the add
   (`wtl3132-fused-rounding`: the data sheet bounds the error by 3 units
   in the last place and gives no internal width [WTL3132 p. 43; CMIS
   p. 9]). With ABin = 0.0 a fused function is a multiply: fmac's result
   is the IEEE product, zero's sign included [WTL3132 pp. 13, 43], and
   fmna's and fmns's the negated product (`wtl3132-zero-sign`).
3. *Rounding to 24 bits,* to nearest even [WTL3132 p. 43], with an
   unbounded exponent. The wrapper scales the double by 2^−e, e its
   unbiased exponent, into the binade [1, 2), converts it with
   `f64_to_f32()`, and scales the rounded value back by 2^e as a double
   for step 4; scaling by a power of two is exact, and a value in
   [1, 2) converts to a normal single. Rounding to odd in 53 bits and
   then to nearest even in 24 gives the correctly rounded result: the
   theorem needs both precisions at least 2, the wider at least two bits
   wider (53 ≥ 24 + 2), and an exponent range on each rounding that
   meets no limit [BOLDO08, §III.C, Theorem 3], which the scaling
   ensures. Every exact result of these functions on single operands is
   zero or a multiple of 2^-298 below 2^260, so the double rounded to
   odd is normal.
4. *Range.* A rounded magnitude of 2^128 or more gives the infinity of
   the result's sign and sets Status [WTL3132 pp. 27, 43, Fig. 32]. A
   result is *tiny* when its magnitude rounded by step 3 is below
   2^-126; a tiny result is zero with the result's sign and sets Zero
   when enabled (`wtl3132-underflow`: the data sheet replaces denormal
   results by zero and gives neither the sign nor whether it judges
   tininess before or after rounding [WTL3132 p. 43]). The two judgments
   part where the exact result lies below 2^-126 and rounds up to it:
   judged before rounding it is flushed, judged after it is delivered as
   2^-126, and the Status rules of section 6.1 follow the same test. So
   the wrapper records `wtl3132-underflow` for every nonzero exact
   result below 2^-126, flushed or not. The double rounded to odd lies
   below 2^-126 exactly when the exact result does: rounding to odd is
   monotone, leaves a double unchanged and gives an inexact value the
   neighbor with an odd last bit, and 2^-126 has an even one. Any other
   exact zero sum is +0 (`wtl3132-zero-sign`).
5. *Flags.* Zero for a zero result, Condition for a negative or zero
   result, Status by section 6.1.

The double rounding of steps 2 and 3 was checked against the host's
correctly rounded single results, wherever those were normal, on random
add, multiply and fused multiply-add cases, and on 730,304 constructed
fused multiply-adds whose exact result lies just off a single-precision
midpoint (host measurements §§9, 9.1). Rounding to odd differed in none.
The control, the same steps with the first rounding to nearest, differed
in 7 of 18,725,846 random fused multiply-adds, in every one of the
365,152 constructed cases built to expose it, and in no add or multiply.
A product of two singles is exact in double precision, so it is rounded
once either way, and a sum of two singles survives double rounding when
the wider precision has at least 2 x 24 + 1 bits [FIGUEROA95]; only the
fused functions tell the two roundings apart, and the constructed cases
are the test that does. Steps 1, 3 and 4 and the flags lie outside the
compared range and have their own tests (section 11.3).

The other functions:

- **fabs** clears the sign, flushes a denormal to +0 and gives +∞ for an
  operand with exponent field 255, and tests for zero only when M1 is 0
  [WTL3132 pp. 14, 27, 43].
- **float** converts bits 23:0 as a 24-bit two's-complement integer,
  exactly, ignoring bits 31:24 (`wtl3132-float-range`) [WTL3132 p. 42].
- **fix** rounds toward −∞ when M1 is 0 and to nearest when M1 is 1,
  ties to even by `wtl3132-fix`; clamps out-of-range values to
  0x007FFFFF or 0xFF800000; gives a 24-bit two's-complement result
  sign-extended to 32 bits; sets Condition on an out-of-range operand
  only when M1 is 1 and Encn is set; flushes a denormal to 0; and clamps
  an operand with exponent field 255 by its sign [WTL3132 pp. 27-28, 37,
  42].
- **flut** gives a seed for a reciprocal and changes no flag [WTL3132
  pp. 40-41]. For an operand of sign s, exponent field e and fraction
  index i, its top seven fraction bits:
  - 1 ≤ e ≤ 252: sign s, exponent field 253 − e and significand
    RNE8(2 / (1 + (i + 1/2) / 128)), where RNE8 rounds to eight
    significant bits, to nearest even; the significand lies in [1, 2)
    for every i, and the exponent field is formed in unsigned
    arithmetic after the range test, so no shift sees a negative value;
  - e = 0, a zero or a denormal, which the chip reads as zero:
    0x7FFFFFFF [WTL3132 p. 40];
  - e = 253 or 254, whose reciprocal lies below the normal range: zero
    with sign s;
  - e = 255: zero with sign s; the data sheet gives zero for an operand
    above 0x7F800000 [WTL3132 p. 40], and the model extends that to
    every operand with exponent field 255.

  The formula stands in for the seed ROM, whose contents no source
  gives; it, the denormal case, the two exponents the data sheet does
  not cover, the extension to every exponent of 255 and the signs of the
  zero results are `wtl3132-flut-table`, whose edge rules are chosen
  (section 16.3). Only TMC's divide uses flut [ARC61 tape 2, cm-optional
  `paris/hardware/fp/wtl3132/f6101/wtl3132-uc.lisp`, the divide macro],
  so its quotients are not bit-exact against hardware.

**WTL3164.** SoftFloat computes each single and double operation in the
node's rounding mode, with tininess judged after rounding
(`softfloat_tininess_afterRounding`), as the data sheet defines
underflow [WTL3164 p. 161]. The wrapper applies section 6.2's rules
around it, for each lane in this order:

1. *Classify the operands* as zero, denormal, normal, infinity, quiet
   NaN or signalling NaN, before anything changes them; the classes
   give NaN, and DNRM where the node's DNRM CONTROL is 1.
2. *Read a denormal operand as zero* with its sign, under either setting
   of DNRM CONTROL (`wtl3164-denormal-operand`). Minimum, maximum and
   the logical functions read bits and skip this step, and the wrap
   functions read their operand's fields.
3. *Compute* with SoftFloat, except where the FPU's rule decides alone:
   a NaN operand or an invalid operation gives the default NaN, a
   division by zero the infinity, a conversion to integer of a NaN, an
   infinity or an out-of-range value its clamp (`wtl3164-conversions`),
   and a compare its code. FLOAT converts with SoftFloat under round
   toward zero, whatever the node's mode. The integer and logical
   functions compute in unsigned 64-bit integer arithmetic, and the
   wrap functions by the paragraph below.
4. *Translate SoftFloat's flags* through `w64_exceptions()`, the one
   function that names both sets, by name and never by bit position:
   SoftFloat's inexact is bit 0, where the WTL3164 keeps integer
   overflow, and SoftFloat has no NaN, denormal or integer-overflow
   flag. `softfloat_flag_invalid` gives INV unless an operand is a NaN,
   `softfloat_flag_infinite` DVZ, `softfloat_flag_overflow` OVF and
   `softfloat_flag_inexact` INX; the wrapper adds NaN and DNRM from step
   1, UNF from step 5 and IOVF from the integer functions' own range
   tests. A lane with a source exception has a default or exact result,
   so it carries no result exception (section 6.2).
5. *Tiny results.* A result is tiny when SoftFloat raised underflow or
   returned a nonzero denormal: SoftFloat raises underflow only for an
   inexact tiny result, and returns an exact one as its denormal. A tiny
   result raises UNF and is, in FAST mode, zero with its sign and INX
   (`wtl3164-underflow`); in IEEE mode with UNF CONTROL 1, SoftFloat's
   denormal, INX when inexact (`wtl3164-unf-control`); and in IEEE mode
   with UNF CONTROL 0, the unrounded result below, INX when its rounding
   was inexact (`wtl3164-unrounded`). SoftFloat's overflow result is the
   infinity or the largest finite value the mode gives, which is the
   WTL3164's [WTL3164 p. 161], OVF enabled or not
   (`wtl3164-trap-results`).
6. *Code and FPEX.* The status code follows from the mask and the
   delivered result by section 6.2's rules. The lane's source FPEX bit
   is set when its source exceptions meet the node's enables, and its
   result FPEX bit when its result exceptions do, UNF counting as
   enabled in IEEE mode and DNRM under DNRM CONTROL 1. The source
   exceptions and their FPEX bit go to the issue's source load, and the
   result exceptions, their FPEX bit and the code to the stage.

A concurrent or chained instruction is two operations through these
steps, the multiplier's and the ALU's, the chained add taking its latch
operand as section 6.2 gives it; their masks are ORed for SR3 and FPEX.

**Readings.** The entries a WTL3164 lane rests on follow from what the
lane asked and what it gave. `w64_readings()`, in `wtl3164_arith.c`,
takes a lane's request (its operation, its operand bits and its node's
SR0 and SR2) and its outcome (value, exceptions and code) and returns
the entries of section 16.2 whose recording condition reads a lane. The
model calls it for every lane once the lane's outcome is known,
whichever path computed it; neither the wrapper nor the fast path
reports entries. So the two paths can record different entries for a
lane only by giving it different outcomes, which invariant I6 excludes.
The entries that the instruction alone decides, whatever its operands
and its nodes' controls, are the issue's (section 6.5). Each condition
reads the request and outcome directly, and three translations are
worth stating:

- a tiny result raises UNF in every mode (step 5), so UNF in the
  outcome is the tininess the wrapper judged on SoftFloat's result
  before step 5 changed it, and it gives `wtl3164-underflow` in FAST
  mode and `wtl3164-unf-control` or `wtl3164-unrounded` in IEEE mode,
  by UNF CONTROL;
- an overflow is OVF in the outcome, which gives
  `wtl3164-trap-results` where the node's OVF enable is set;
- `wtl3164-inx-enable` needs no value at all: the node's INX enable
  and a floating add, subtract, multiply or divide, the operations whose
  maps mark that enable, chained forms included (section 6.2).

The function reads one lane. `compute_lanes()`, the one place a
lane's outcome is computed on either path, calls it for every lane it
computes and notes the entries in the issue's facts, which record each
entry once at the end of the issue (section 12.1), so no caller has an
entry to remember. It classifies the operation through the one
exhaustive classification that also dispatches the wrapper's
computation, so a new operation cannot be left out of either.

**Unrounded results.** SoftFloat's tiny result has lost the significand
an unrounded number keeps. The wrapper therefore recomputes such a lane
in a wider format: it widens the operands exactly, single to `float64_t`
and double to `float128_t`, and computes the operation there, rounded
to odd (`softfloat_round_odd`); a conversion from double to single
precision rounds its operand directly, which is already exact in the
wider format. It scales the wide result into the binade [1, 2) by
setting its exponent field in integer arithmetic, which is exact, keeps
the unbiased exponent e, and rounds the scaled value to the target
precision in the node's mode with `f64_to_f32()` or `f128_to_f64()`; a
significand that rounds up to 2 adds one to e. The unrounded number is
the rounded significand's sign and fraction with the exponent field
(e + bias) mod 2^8 or 2^11, bias 127 or 1023 (`wtl3164-unrounded`;
section 6.2).
Rounding to odd in a format at least two bits wider than the target,
followed by any of the four IEEE roundings to the target, gives the
target's correctly rounded result: for round to nearest by [BOLDO08,
§III.C, Theorem 3]; for the directed modes because a value rounded to
odd lies between the same two consecutive target values as the exact
one, and equals a target value only when the exact one does, which is
all a directed rounding reads. 53 ≥ 24 + 2 and 113 ≥ 53 + 2, and the
exact results of single operations lie within 2^-300 to 2^300 and of
double operations within 2^-2200 to 2^2200, normal in the wider format.
The unwrap functions use the same rounding: the operand's value, exact
in the wider format, is rounded to the target with `f64_to_f32()` or
`f128_to_f64()` to nearest even, whatever the node's mode, FUDI and
DFUDI setting a sticky bit below the operand's fraction first
(`wtl3164-wrap`). For example, FMUL of 0x1F400000 by
0x1F000000, 1.5 x 2^-65 by 2^-65, is 1.5 x 2^-130, whose biased
exponent −3 wraps to 253: in IEEE mode with UNF CONTROL 0 the result is
0x7EC00000 with UNF and code 10; with UNF CONTROL 1 it is the denormal
0x000C0000 with UNF and code 4; in FAST mode it is +0, 0x00000000, with
UNF, INX and code 0.

### 6.4 The host floating-point fast path

`src/fpu/fpu_fast.c` computes, for one operation over up to one
block's lanes (`FPU_BLOCK_NODES`, the most the models hand it at once),
the lanes inside a *domain* where the host's IEEE single precision
equals the reference by construction, and hands every other lane to the
wrapper:

- both operands have an exponent field from 1 to 254: normal, so no
  denormal flush and no exponent-255 rule applies;
- the host's result has an exponent field from 2 to 254: finite, nonzero
  and at least 2^-125 in magnitude, outside the lowest normal binade,
  where an underflow reading could flush a result;
- the operation is a WTL3132 fadd, fsub or fsubr, or an fmac, fmna or
  fmns with ABin = 0.0, a product, negated for fmna and fmns; or a
  WTL3164 single-precision multiply, add or subtract, whichever
  instruction issues it, in a node whose SR0 selects round to nearest.
  The operands are the values the instruction captured, bypass applied
  (sections 6.1, 6.2), so the domain looks at values alone.

Inside the domain the host's result is the correctly rounded single
result, which both Weitek parts deliver for normal operands and a normal
result under round to nearest even [WTL3132 p. 43; WTL3164 pp. 157,
161], and no deviation or labelled rule of sections 6.1 to 6.3 changes
the result there (invariant I6). Flags come from values, never from the
host's flag register. On the WTL3132 an enabled instruction sets Zero
to 0 and Condition to the result's sign, and Status takes what section
6.1 gives an instruction that neither overflows nor underflows. On the
WTL3164 the status code is 4 or 5 for an exact result and 6 or 7 for an
inexact one. A product of two singles is exact in double precision, so
a product lane is exact when the single result widened equals the
double product. A sum of two singles whose exponents differ by at most
28 is exact in double precision, so such a lane is exact when the
widened result equals the double sum; a larger difference makes the
lane inexact. An inexact result raises INX, a result exception: the
sticky flag joins SR3, and where enabled FPEX rises, when the result
lands.

**Entries.** The fast path computes outcomes, never entries. On a
WTL3164 the model takes every lane's entries from `w64_readings()`
(section 6.3), so an in-domain FADD of 1.0 and 2^-25, inexact, in a node
whose SR2 enables INX records `wtl3164-inx-enable` with `fpu-host` on as
with it off, and raises FPEX either way. Every entry the WTL3132's
wrapper reports needs an operand, an addend, a result or a function the
domain excludes (section 16.2), so an in-domain WTL3132 lane has none.

**Host controls.** The kernel runs under round to nearest even with
flush-to-zero, alternate handling and input flushing off, set by
`cm2_fpenv_enter()`, which saves the thread's controls and flags, and
restored by `cm2_fpenv_leave()` (section 13). The pair brackets the
vector kernel alone: the lanes outside the domain go to the wrapper
after `cm2_fpenv_leave()`, which uses no host floating point (section
6.3), so every exit, with every lane in the domain, none or some,
leaves the embedding program's controls and flags as they were. On the
primary host the default controls judge tininess before rounding, AH
after, and FZ and FIZ flush (host measurements §9); the domain excludes
every case in which tininess or flushing could matter, so the result
depends only on the rounding mode, which the kernel sets.

**Cost.** On one thread of the primary host the domain kernel costs
0.29 to 0.30 ns per node, against 3.9 to 4.1 ns with the flag register
read once per vector and 5.6 to 6.4 ns for SoftFloat's `f32_add` (host
measurements §9). The fast path is `fpu-host`; with it off every lane
takes the wrapper.

### 6.5 Time: settling and the receive

**The clock.** A model's time in a section is the part's: the section's
count of clocked bundles c (`design-sprint-fpu.md` §6.8). A stage with
clock t takes effect at the end of cycle t, so the word at t + 1 sees
it: a register, temporary or status result with its flags, or a store's
word on the float bus in cycle t + 1.

**Settling to c.** `fpu_settle()` brings the range from its settled
clock s ≤ c to c, with p the clock at which the section's WTL3132 formed
its pending instruction:

1. Apply, to every node of the range, each result with clock at most
   c − 2, in clock order and, within a clock, the long stage before the
   result stage, the order of their acting words (a long operation's at
   least ten words before, a result's two); no two long stages share a
   clock (section 5.1). Applying a stage writes its targets,
   a WTL3164 result stage its D value before its C value, so the ALU's
   write wins a shared register [WTL3164 p. 45]; sets the written bits
   of the classes it writes; and empties it. A drive with clock t
   puts its word on the float bus in cycle t + 1: one with clock at most
   c − 3 is emptied, its cycle having passed with no word to take it,
   and one with clock c − 2 gives step 3 its bus word and is then
   emptied.
2. On a WTL3132, if the pending instruction is valid and p + 1 < c, it
   is cancelled, which frees its operand bank: word p + 1 carried no FPU
   field, or the part would have acted there.
3. On a WTL3132, if p < c − 1, form the instruction of cycle c − 1 from
   the latches, its operands read from the registers as they stand then
   and its float-bus word the drive with clock c − 2, or all ones, into
   bank (c − 1) mod 2, with the notes section 6.1 gives a forming: the
   bus's driver, a class the section has not written, what the result
   finishing in its first cycle writes. Word c decides it.
4. Apply the results with clock c − 1 and set the settled clock to c. A
   drive with clock c − 1 stays: its word is word c's float bus, and the
   receive at c empties its stage in the next control state.

On a WTL3164 steps 2 and 3 do nothing, since it issues only in its
dynamic words, and settling finds no stage due at the clock of an
acting word, whose commit applied it (section 5.3). The cost is one
pass over the eight stages and, on a
WTL3132, at most two instruction steps over the range's nodes; the
number of bundles since s does not enter, which lets the array skip
idle bundles in constant time (`design-array.md` §6.15).

**Why it equals stepping (invariant I4).** An eager model applies, in
each cycle t from s to c − 1, the results due, decides the WTL3132's
pending instruction and forms the instruction of t from the latches,
and does nothing else, since a bundle without FPU fields loads no latch
and issues nothing. Every instruction formed in such a cycle is
cancelled by the next, which is not a dynamic word, except the
instruction of cycle c − 1, which word c decides. The results apply in
the same order either way, and each instruction formed in cycle t takes
bank t mod 2 either way. On a WTL3164 the eager model applies, at
the end of each word, the stages due then and then the word's loads,
which is what commit does in an acting word and settling does for the
words between. With `sprint-lazy` off the part runs that
eager model literally: it calls `fpu_word()` with empty fields in every
bundle that carries none, and settling then only applies results
(`design-sprint-fpu.md` §6.8).

**The receive.** `fpu_word()` at clock c, after settling and after
SPRINT's operation, with each node's float-bus word and who drove it:

1. Start the next control state from the settled one, and empty in it
   the drive stage with clock c − 1, whose word this word's bus carried.
2. Latch: the static latch takes `fp_instr<8:0>` in a static word and
   the dynamic latch `fp_instr<23:0>` in a dynamic word, in the next
   control state, with their written bits.
3. On a WTL3132, decide the pending instruction: in a dynamic word it
   executes, computing its loads, its cycle-2 operands, its arithmetic
   and its stages (section 6.1); otherwise it is cancelled. Then form
   the instruction of cycle c from the latches as this word leaves them
   and the bus word, its registers read through the load list, into
   bank c mod 2.
4. On a WTL3164, in a dynamic word, issue (section 6.2): form the code
   word, from the code register for EXCR, and decode it; put the
   transfer's loads, a status load or RESET and the source exceptions
   into the load list; read the operands through `w64_end_of_word()`;
   compute; and, in the next control state, fill the result, long and
   drive stages, write the code register and move a long stage whose
   unload the word's use of the multiplier delays. A stop the word may
   raise is raised before anything is written.
5. Record the readings the decided or issued instruction rests on, for
   every node that exercises them, naming the node's even chip.

Each stage or bank written is one the current control state leaves
empty, which `fpu_word()` checks before writing it (invariant I5), and
loads go into the load list, so a stop at any point leaves the state
before the bundle (invariant I2).

**Commit.** `fpu_commit()` for word c applies, on a WTL3164, the long
stage and then the result stage with clock c, empties them in the next
control state and sets their written bits there, and then applies the
load list (section 5.3); on a WTL3132 it applies the load list alone.
After it the WTL3164's committed state holds every result due by the
end of c, which is the canonical state between c and c + 1 as far as
the stages go, so the next settling finds them applied. A stopped step
never commits, and the stages due at c stay for the next settling.

**Records and stops.** Settling records no inference and raises
nothing. An instruction records the readings its operands and result
rest on in the receive of the dynamic word that decides or issues it,
in which the part acts under both settings of `sprint-lazy`; the
WTL3132's pending instruction carries what its forming saw (the bus's
driver, a class the section has not written), so a forming in settling
records through the decision. A cancelled instruction records nothing.
So lazy and eager runs record the same entries at the same cycles, and
in strict mode stop at the same bundle. A model records through
`array_record()` and stops through `array_raise()` with the part's
action (`design-array.md` §7.4).

**Canonical state.** The model's canonical state between bundles c − 1
and c is its state settled to c: every result with clock at most c − 1
applied, a drive with clock c − 1 kept for word c's bus, the WTL3132's
instruction of cycle c − 1 pending, later stages kept. Every reader of
canonical state reaches the part through the array's funnel, which
settles it first (`design-sprint-fpu.md` §6.8; `design-array.md`
§7.8).

**Sharding.** Each shard runs the model for its own blocks: the range
view names the range's nodes, which are all a model indexes in the
whole machine's node arrays, the control state of the range's first
block and the range's scratch (section 7.1), the arithmetic runs
on the shard's thread with SoftFloat's thread-local state, and the fast
path sets and restores the thread's floating-point controls. A range
computes the same control state, written bits included, whatever its
blocks (invariant I1), so results and records do not depend on the
shard count.

## 7. Interfaces

### 7.1 `fpu.h`, the interface to the part

`src/fpu/fpu.h` is the models' whole interface; only the SPRINT part
includes it. It declares the per-node arrays and the constants of
section 5, among them the stage counts; the control state's structs,
`fpu_control_t` and the stages it holds, are generated from the part's
schema (section 5.4), whose types header includes `fpu.h`.

```c
/* The FPU fields of a bundle, which any SPRINT-OP may carry. */
typedef struct fpu_fields {
	bool		ld_stat;	/* LD STAT: load the static latch */
	bool		dynamic;	/* STALL negated: load the dynamic one */
	uint32_t	instr;		/* fp_instr<23:0> */
} fpu_fields_t;

/* What a model is created with; constant for the machine's life. */
typedef struct fpu_config {
	cm2_fpu_t	type;		/* CM2_FPU_WTL3132 or CM2_FPU_WTL3164 */
	uint32_t	nodes;		/* the machine's nodes */
	bool		host_fast;	/* fpu-host on in the machine's set */
} fpu_config_t;

/*
 * Each model's per-node arrays (5.2), block-major over the whole
 * machine: element k of a K-element field of node n at fpu_at(n, K, k).
 * The other model's pointers are NULL. A stage's slots are indexed by
 * its position (5.1).
 */
typedef struct fpu_nodes {
	uint32_t	*w32_reg, *w32_treg;
	uint8_t		*w32_flags;
	uint32_t	*w32_result, *w32_drive, *w32_operand;
	uint8_t		*w32_result_flags;
	uint64_t	*w64_reg, *w64_xyt;
	uint8_t		*w64_sr, *w64_lines;
	uint64_t	*w64_result_c, *w64_result_d, *w64_longop;
	uint8_t		*w64_result_exc, *w64_longop_exc;
	uint8_t		*w64_result_code, *w64_longop_code;
	uint32_t	*w64_drive;
	uint32_t	*load_value;	/* [b][FPU_LOADS_MAX][j]: scratch */
} fpu_nodes_t;

/* The nodes of a block, which the node arrays keep together. */
#define FPU_BLOCK_NODES	32

/* The index of element k of a K-element per-node field of node n. */
static inline size_t
fpu_at(uint32_t n, uint32_t elements, uint32_t k)
{
	return (((size_t)(n / FPU_BLOCK_NODES) * elements + k) *
	    FPU_BLOCK_NODES + n % FPU_BLOCK_NODES);
}

/*
 * Everything a model may reach while the part steps one range of one
 * section: nothing else. The part fills it for each call.
 */
typedef struct fpu_range {
	const fpu_config_t	*config;
	fpu_nodes_t		 nodes;
	uint32_t		 first;		/* the range's first node */
	uint32_t		 count;		/* nodes in the range */
	fpu_control_t		*control;	/* the range's first block's
						   control; settling rewrites
						   it, the receive reads it */
	fpu_control_t		*next;		/* the receive's next control */
	fpu_loads_t		*loads;		/* the receive's load list */
	array_step_t		*step;		/* records and stops; NULL
						   outside a receive */
	const array_action_t	*action;	/* the part's declaration */
} fpu_range_t;

/*
 * The work a dynamic word may stop on in the receive (6.2), for which
 * the part declares part-unmodeled (design-sprint-fpu.md 6.1).
 */
typedef enum fpu_may_stop {
	FPU_MAY_STOP_NONE,
	FPU_MAY_STOP_STATUS_LOAD,	/* wtl3164-status-load: a timing
					   setting other than cold boot's */
	FPU_MAY_STOP_CODE_LOAD,		/* wtl3164-code-load: code register
					   bytes that differ between nodes */
	FPU_MAY_STOP_COUNT
} fpu_may_stop_t;

/*
 * Decode time, from the fields and the configuration alone (I3). The
 * work a dynamic word may stop on in the receive.
 */
fpu_may_stop_t	fpu_may_stop(const fpu_config_t *config,
		    const fpu_fields_t *fp);

/*
 * Bring the range from its settled clock to c (6.5): rewrites the
 * range's node state and *control in place, records nothing, raises
 * nothing. Precondition: c is at least the settled clock. The part
 * then copies *control into the range's other blocks.
 */
void		fpu_settle(fpu_range_t *range, uint64_t c);

/*
 * Receive at clock c, before SPRINT's operation, on a settled range.
 * Whether the FPU drives the float bus in word c, and if so each
 * node's word in words[j]. Reads only.
 */
bool		fpu_bus_drive(const fpu_range_t *range, uint64_t c,
		    uint32_t *words);

/*
 * Receive at clock c, on a settled range. Status lines 0 to 4 of each
 * node in lines[j], as the board wires the chip's outputs as they
 * stand at the end of cycle c - 1 (design-sprint-fpu.md 6.6). Returns
 * the FPU_LINES_ facts the lines rest on, which the part records when
 * a capture takes them. Reads only.
 */
#define FPU_LINES		5	/* bit j of a node's byte is line j */
#define FPU_LINES_UNWRITTEN	0x1	/* a line reads a class the section
					   has not written:
					   fpu-power-up-zero */
#define FPU_LINES_HELD		0x2	/* a WTL3164 code that landed more
					   than one word before:
					   wtl3164-status-lines */

uint32_t	fpu_status_lines(const fpu_range_t *range, uint64_t c,
		    uint8_t *lines);

/*
 * Receive at clock c, after SPRINT's operation: the steps of 6.5. bus
 * holds each node's float-bus word in word c and source who drove it.
 * Writes only *next, *loads and the slots of stages and banks that
 * *control leaves empty; records and stops through range->step.
 * Returns the floating-point operations each FPU of the range performs
 * in the instruction this word executes, 0, 1 or 2: an add, subtract,
 * multiply, divide or square root counts one, a multiply-add two; 0 in
 * a word that executes none, or whose instruction the model does not
 * execute.
 */
uint32_t	fpu_word(fpu_range_t *range, const fpu_fields_t *fp,
		    uint64_t c, const uint32_t *bus, fpu_bus_t source);

/*
 * Commit word c: on a WTL3164, apply the long and result stages with
 * clock c and empty them in *next; then apply the load list to the
 * range's nodes, in list order (5.3).
 */
void		fpu_commit(fpu_range_t *range, uint64_t c);

/*
 * Restore's relation check for one section's control and nodes (5.4),
 * against n, the section's count of clocked bundles, which the part's
 * restore hook receives with the array's restored clocks.
 * CM2_ERR_INVALID naming the relation, the stage and the first node
 * that breaks it.
 */
cm2_status_t	fpu_check_state(const fpu_config_t *config,
		    const fpu_control_t *control, const fpu_nodes_t *nodes,
		    uint32_t first, uint32_t count, uint64_t n,
		    cm2_error_t *error);

/*
 * The trace's comment for a word's FPU fields: the fields by the
 * model's names, at most size - 1 characters and a NUL, ASCII only.
 * Returns the length it would have written, as snprintf() does.
 */
size_t		fpu_describe(const fpu_config_t *config,
		    const fpu_fields_t *fp, char *buf, size_t size);
```

**Contracts.** Every function takes a range of one section with
`count` at least 1, and indexes node state only by the nodes of the
range. None allocates, and none fails on guest input: guest values
reach host memory only through masks and total tables (invariant I7),
and every stage a receive writes is free (invariant I5). `fpu_word()`
checks that each stage and bank it writes is empty in `*control`
before writing it; a taken one, which invariant I5 excludes, fails the
array with `CM2_ERR_INTERNAL` through `fpu_fail()` (below), which calls
`array_fail()`, the parts' one failure funnel (`src/array/part.h`;
`design-array.md` §6.1), naming the stage, its position and the clock,
and writes nothing. A
record in strict mode raises `strict-inference` through the step, and
a stop `part-unmodeled` only for the work `fpu_may_stop()` named;
the part's discard then drops `*next` and `*loads`. The part names the
action for each `fpu_may_stop_t` from one table indexed by it, with a
static assertion over `FPU_MAY_STOP_COUNT`, so a new kind of stop
cannot reach the part without an action. `fpu_status_lines()` only
reports what the lines rest on; the part records it, and only when a
capture takes the lines (`design-sprint-fpu.md` §6.6). `fpu.c`
dispatches each call by `config->type` with a `switch` that lists both
FPU types and has no default, so the compiler checks that each call
reaches each model.

**Internal failures.** Every failure that only a bug in a model can
cause goes through one funnel, `fpu_fail()` in `fpu.c`: a stage or bank
a receive writes found taken, a load the configured model does not have
or a word with more than `FPU_LOADS_MAX` loads (`fpu_add_load()`), and a
WTL3132 receive that finds no instruction formed in the cycle before.
It formats the message and fails the step through `array_fail()`, so
the step is discarded and the array reports `CM2_ERR_INTERNAL`; a range
without a step, a benchmark driving a model directly, has nothing to
fail and ends the process. The caller returns at once, and
`fpu_add_load()` returns an index the discarded step may write, so no
failure leaves a bound broken.

**Floating-point operations.** `fpu_word()` returns the operations each
FPU performs in the instruction the word executes: the WTL3132's in the
dynamic word after the one that forms it, nothing for an instruction
that word cancels, and the WTL3164's in the dynamic word that issues
it, EXCR counting as the code register's word it issues. Each model
computes the weight where it decides what executes, from what it
decoded, so an instruction it does not execute weighs nothing:

- The WTL3132's `execute()`, which decides the instruction formed in
  the word before, takes it from the decoded `instr_t`: 2 for an
  arithmetic instruction that is fused (`KIND_ARITH` with `fused`), 1
  for another arithmetic instruction, and 0 for every other kind. The
  decode gives `KIND_RESERVED` to F = 100 and to an arithmetic F whose
  ABin is the reserved code 5, which the model records as
  `wtl3132-reserved-op` and does not execute (section 6.1), so both
  weigh 0. A static word cancels the instruction and calls no
  `execute()`.
- The WTL3164's `w64_word()` takes it in its switch over the issued
  row's kind, after the stops the word may raise: 2 for a chained or a
  concurrent row (`W64_KIND_CHAINED`, `W64_KIND_CONCURRENT`), a product
  and a sum; 1 for a row of one unit's result (`W64_KIND_RESULT`) whose
  operation is a floating add, subtract, multiply, divide or square
  root, by a switch over `w64_operation_t`, and for a divide or square
  root the divide unit accepts (`W64_KIND_LONG`); 0 for a long issue
  the divide unit ignores, which executes nothing
  (`wtl3164-divide-overlap`), and for every other kind. Both switches
  have no default, so the build's `-Wswitch-enum` makes them cover
  every enumerator.

`design-panel-page.md` §5.4 defines what counts and gives the table,
from the data sheets' function listings [WTL3132 p. 12; WTL3164
pp. 152-155]; the part counts the weight at commit
(`design-sprint-fpu.md` §6.9). Neither the fast path nor settling
changes a weight, since neither changes which instruction a word
executes (sections 6.4, 6.5).

**What the part guarantees** (`design-sprint-fpu.md` §§5.3, 6.2, 6.9):
the arrays for the configured model, charged at creation; one
`fpu_control_t` per block, equal in every block of a section; a scratch
next control state and load list per range; the call order of section
6.5, settling before every receive and before every reader of
canonical state; the float-bus word and its source as
`design-sprint-fpu.md` §6.6 defines them; and `fpu_commit()` before the
next control state is installed.

### 7.2 Configuration and identity

No configuration key is added. Design §9.4's `fpu` (`none`, `wtl3132`
or `wtl3164`) gives `fpu_config_t`'s `type`; the part creates no model
for `none` and refuses an FPU in a build without the models
(`design-sprint-fpu.md` §5.1). The FPU type is a parameter of the
part's schema, so a snapshot or test program of another type is refused
before any element is read.

### 7.3 The fast path

`fpu-host` is registered in `include/cm2/fastpath.h` by the part, with
SPRINT's four (`design-sprint-fpu.md` §7.7): it computes in-domain lanes
on the host's arithmetic (section 6.4), and its reference is the
wrapper. The harness runs every FPU test with it on and off, and a host
without the vector support of section 13 reports it unavailable.

### 7.4 Inference registry entries

Each labelled rule of section 16.2 is an entry of `src/core/inference.c`,
owned by this document and the section that states it. A model records
an entry through `array_record()` in the receive of the step whose
result rests on it, never ahead of the work (decision D7); entries are
appended to `cm2_inference_t` and never renumbered. A unit test per
entry exercises the rule and expects the record. Five WTL3164 entries
name readings that the data sheet settles, and no model records them:
`wtl3164-integer-position`, `wtl3164-status-select`, `wtl3164-nan`,
`wtl3164-precision-conversions` and `wtl3164-load-result-order`, whose
whole-register case p. 45 of [WTL3164] settles and whose other cases
`wtl3164-load-supersedes` carries (section 6.2). They keep their
numbers, since entries are never renumbered, and their registry text
says that the data sheet settles them. `wtl3164-trap-results` keeps its
number with the reading of section 6.2, the data sheet's overflow
result. The model also records
`float-bus-undriven-ones` and `float-bus-conflict`, SPRINT's entries,
for a load whose word came from such a bus (`design-sprint-fpu.md`
§6.6), from the source `fpu_word()` receives or the pending
instruction's `bus`.

### 7.5 Test programs, inspection and traces

- **Test programs.** The FPU fields have the bundle names `fp-instr`,
  `fp-ld-stat` and `fp-dynamic`, and the models' state is reached
  through `init sprint` and `expect sprint` lines with the schema paths
  of section 5.4, such as `node.wtl3132.reg` with `node=` and `index=`,
  or `control.fpu.mode` with `section=` (`design-sprint-fpu.md` §7.5).
- **Inspection.** The part's `sprint_read()` reads the models' state by
  schema path, from the part state the array's funnel settles first
  (`design-array.md` §7.8; `design-sprint-fpu.md` §7.1).
- **Traces.** The text trace's comment for a word's FPU fields comes
  from `fpu_describe()`: the WTL3132's function, Abin, Adst, IOCt, Encn
  and register fields by name, or the WTL3164's mnemonic from
  `w64_functions[]`, its registers and its transfer.

## 8. Compatibility and migration

Nothing cm2 writes holds FPU state except through the SPRINT part, so
no data, file or user migrates. What the design sets:

- **Snapshots.** The models' fields are part of the part's schema, so
  their layout lines enter the snapshot layout digest and a build reads
  only snapshots of its own layout (decision D28; `design-snapshot.md`
  §5.5); no converter is defined. A change to a model's state, such as
  another stage, changes the layout and so the digest.
- **Registries.** `fpu-host` and the entries of section 16.2 are
  appended, never renumbered, since inference numbers feed the test-run
  inference digest and order strict-mode stops; an entry the data sheet
  settles keeps its number and is not recorded (section 7.4).
- **Test programs.** The FPU names are optional in format version 1;
  a program without them means what it says.

## 9. Failure handling, diagnostics and debuggability

| Failure | Detected by | State left | What the user sees |
|---|---|---|---|
| a WTL3164 status load that would select another timing in some node | `fpu_word()`, before it writes | as after the previous bundle | stop `part-unmodeled`, part `sprint`, naming the action and the first such node's even chip |
| a WTL3164 code register load whose byte differs between the nodes of a section | `fpu_word()`, before it writes | the same | stop `part-unmodeled`, naming the action and the even chip of the first node whose byte differs from the range's first node's |
| a labelled rule in strict mode | `array_record()` in the receive | the step discarded | stop `strict-inference`, naming the entry |
| a labelled rule otherwise | the receive | the run goes on | the entry in the inference record, with its first cycle |
| a restored stage outside its canonical window or away from its clock's position, a third long operation or two whose earlier is not due at N, a nonzero free slot, or a written or timing bit the relations exclude | `fpu_check_state()` from the part's relation hook | nothing restored; the machine is discarded (decision D13) | `CM2_ERR_INVALID`, naming the relation, the stage and the first node that breaks it |
| a stage or bank a receive would write found taken, which invariant I5 excludes | `fpu_word()`, before it writes | the array failed; the caller destroys it (`design-array.md` §9) | `CM2_ERR_INTERNAL`, naming the stage, its position and the clock |
| an FPU configuration in a build without the models | `sprint_create()` | no machine | `CM2_ERR_UNSUPPORTED`, naming the FPU |
| a host without vector support | the fast-path registry | the reference runs | `fpu-host` reported unavailable |

No guest action causes a host failure: every guest-derived index is
masked or table-checked (invariant I7), every stage a receive writes is
free by construction (invariant I5), and the arithmetic is defined on
every operand bit pattern, each exponent field and shift formed in
unsigned arithmetic with guarded variable shifts (section 10). Guest
misbehavior the chip defines is machine behavior, not a failure: a
reserved WTL3164 encoding makes its transfer and nothing else, and a
long operation issued too early is ignored (section 6.2), each with its
inference record.

**Diagnostics.** A stop names the part, the action and the chip, and the
trace line of the stopping bundle shows the FPU fields with
`fpu_describe()`'s comment. A maintainer reads a node's FPU registers,
flags, status registers and each section's latches, mode and stages
through `sprint_read()` or an `expect sprint` line; turns `fpu-host` off
to separate the fast path from the wrapper; and turns `sprint-lazy` off
to separate settling from the per-cycle rules. The inference record
names every Weitek reading a run's results rest on, with the first
cycle each one mattered.

## 10. Security

The posture is the project's: a guest may ask the machine to do
anything, and nothing it asks may cause host undefined behavior, a
crash or an access outside memory the emulator owns (design §2.4). The
models add no subprocess, file access, network or secret.

**Trust boundaries.** Everything a model reads is guest-controlled or
file-borne: the FPU fields from microcode or test programs, the float-bus
words they produce, and restored state from snapshots and test programs.

**Guest-derived indices** (invariant I7; decision D12):

- register fields are 5 bits over 32 registers; the WTL3132's Adst,
  Abin, F and misc codes and the WTL3164's XCNT codes index tables with
  an entry for every value, and the WTL3164's decoder indexes nothing;
- a WTL3164 status register select of 12 to 15 and a code register
  byte of 6 or 7 match no row of `w64_functions[]`, so they decode as
  reserved, before any access; the code register's byte map has an
  entry for each of bytes 0 to 5;
- EXCR issues the code register's word through the same decoder once:
  a code register word whose row is not remembered, EXCR itself or a
  status or code register transfer, decodes as reserved (section 6.2),
  so no guest word makes the decoder recurse or loop;
- a stage's position is its clock modulo its ring's length, or for a
  long stage an index below two, and its targets come only from
  control state, whose restore checks them (section 5.4); the stages
  are fixed arrays of the control state;
- node indices come from the part's ranges.

**Arithmetic on guest bits.** Every operand bit pattern is defined:
denormals, exponent-255 operands, NaNs and out-of-range conversions
have rules (sections 6.1 to 6.3). Exponent fields and shifts are formed
in unsigned arithmetic, every variable shift is guarded, and no signed
overflow is relied on (`CLAUDE.md`). SoftFloat is called only through
the wrappers, with its inputs in range by construction.

**The host environment.** The fast path sets the thread's floating-point
controls on entry and restores the embedding program's controls and
flags on every exit, and each wrapper sets every SoftFloat control it
depends on at every call, so neither the embedding program nor the
models change the other's results (invariant I8).

**Resources and information flow.** The models allocate nothing after
creation; each call's work is bounded by the range's nodes and the fixed
number of stages, and no loop or recursion depends on a guest value. No
host value reaches guest-visible state: power-up state is zero, free
slots save as zero, and the load list reaches state only through commit.
The accepted residual risk is speed: a guest that computes outside the
domain makes every lane take the wrapper, about forty times the fast
path's cost but bounded (section 12.1).

## 11. Verification and testing

### 11.1 Layers

The part's tests, which run the models through SPRINT, are
`design-sprint-fpu.md` §11's; these test the models themselves:

| Layer | Where | What it covers |
|---|---|---|
| WTL3132 control | `tests/test_fpu_wtl3132.c` | the STALL rule at both ends of a run of dynamics; each row of section 6.1's cycle table; input, output and internal bypass; a floadrc's own C-bus operands and the C write it pre-empts, a flut's excepted; fclsr and fstsr through the load list; the misc functions, modes, mode changes and reserved codes; the flags and FPEX's polarity; power-up; a stop after a decision, which must leave the state of the bundle before; streams that schedule a result and a store in every word that can, which keep the result and drive stages at their windows' limits |
| WTL3164 control | `tests/test_fpu_wtl3164.c` | the code word the boards form: each latch bit set alone drives its own code word bit, AAIN and ABIN in the chip's order, and C3..C0 are zero; `w64_functions[]` against the instruction listing, row by row, no two rows overlapping, and every word no row matches reserved, a nonzero C3..C0 and a transfer's nonzero C12..C0 included; every XCNT code; the operand selects of each function, fixed selects that do not match decoding as reserved; every dynamic word under every static, each that decodes to a status or code register load marked by `fpu_may_stop()` (I1); X, Y and the latches always bypassed, registers bypassed per node, through `w64_end_of_word()`; a load, the ALU and the multiplier writing one register in one word; a half load, a status load of SR3 and of SR11 and RESET in a word a result lands in, the load last, and FPEX rising with TAKEN 0; the latencies; the divide unit's unload, its delay by a multiplier instruction and not by a divide, a second issue at issue + L − 2, ignored, and at issue + L − 1, accepted, DSR-in-progress at issue + 2, the first store no word sequence keeps from it, and in the word before the landing; the chained add's latch, with a chained multiply two words earlier and one word earlier; concurrent forms; status loads and stores of SR0 to SR11, SR11's carry, condition and FPEX TAKEN, RESET, the timing stop; code register stores, loads, a load that sets a bit of C3..C0, the differing-byte stop and EXCR; status codes, the ALU's code winning a shared clock; source and result FPEX timing, FPEX written in every node as 0 or 1 by every code-driving issue and landing, a source exception's flags in SR3 by the end of its issue word, and FPEX TAKEN as a STATUS-STORE in the landing word and the next reads it; streams that keep every stage at its window's limit: a result and a store issued in every word they can be, and a divide issued at issue + L − 1 so that two are in flight |
| Arithmetic | `tests/test_fpu_arith.c` | the wrappers against IEEE results inside the domain and against the data sheet's rules outside it (section 11.3); the double rounding of section 6.3 with its control and constructed cases; steps 1, 3 and 4 and the flags by their own cases; the WTL3164's NaN, overflow, underflow, unrounded and conversion results, its integer, logical, pass and wrap functions, its exceptions and status codes, by the cases of section 11.3; the unrounded results against an exact computation on random tiny cases in every rounding mode; `w64_exceptions()` on each SoftFloat flag alone and on all of them; a wrapper called after another has left different SoftFloat controls; distinctive host controls and flags and distinctive SoftFloat state around operations whose lanes take the fast path, the wrapper and both, every one found as it was on return (invariant I8); `w64_readings()` against each entry's recording condition, case by case, and the fast path's outcomes and entries against the wrapper's under random SR0 and SR2 (invariant I6) |
| State and decode | `tests/test_fpu_state.c` | `fpu_may_stop()` on every field value of each type, twice around a random state change (I3); `fpu_check_state()` against each relation of section 5.4, each broken once; restored states with each stage at either edge of its canonical window, which run on through streams that write every stage and must match the run that reached them, and one clock past each edge, at another position, with a third long operation, with two long operations whose earlier is not due at N or whose later is before N + 9, or with a nonzero free slot, which restore refuses (I5); a range built with a taken stage, on which `fpu_word()` fails the array and writes nothing; a machine saved at N = 0, a WTL3164 saved after status loads but before its first result lands, one saved with two long operations in flight, and one saved after a source exception raised FPEX before any code landed, which restore, run and save again identically; the saved form's slots under lazy and eager settling; `fpu_describe()` on every function code, with its truncation |
| Sources | `make check` | no file outside the two wrappers, `tests/` and `research/` includes `softfloat_cm2.h` (I8) |
| Test programs | `tests/sprint/fpu-*.cm2t` | the scenarios above as programs in the array's format, run under every engine pair |

Tests that read recovered files take them from `CM2_RUNTIME_DIR` and
`CM2_COLDBOOT_FIXTURE_DIR`, as the existing suites do, and are skipped
with a message when the variable is unset (`CLAUDE.md`).

### 11.2 Oracles

- **The WTL3132 data sheet** for every rule it states (section 11.3).
- **IEEE arithmetic.** The arithmetic tests link TestFloat's case
  generators (`genCases_f32_ab_next()` and the like, in the
  `libtestfloat.a` cm2 builds) and its independent slow reference,
  `slowfloat`. Inside the fast path's domain, both the wrapper and the
  fast path must give `slowfloat`'s correctly rounded result and the
  flags of section 6.4. `make check` runs `testsoftfloat` on SoftFloat
  itself (design §2.2).
- **The historical record.** TMC's routines give the timing each model
  must meet: when a result can be stored, when status is captured, the
  values cold boot reads back. A test rebuilds the word sequence from
  these facts in a test program; no TMC routine runs on the host.
- **The reference paths.** The wrapper is the oracle for the fast path,
  and the per-cycle rules run by `fpu_word()` in every bundle, with
  `sprint-lazy` off, for settling.

### 11.3 Pinned historical behavior

Every rule taken from a source has a test whose comment cites it:

1. **The STALL rule.** Three pins built from the 6.1.04 image's words
   (research survey §44, findings 12 and 13): `TA*REGS->REGS` leaves
   element 0's product in register 0, the probe's WTL3132 round trip
   matches on a WTL3132 machine, and the initialization's fmode takes
   effect with 0x5B8, each under the rule of section 6.1 and under the
   test-only build of the alternative.
2. **The WTL3132 data sheet's deviations** [WTL3132 pp. 14, 40, 43], one
   test each:
   - a result smaller than 2^-126 in magnitude becomes zero and sets
     Zero, with the labelled sign;
   - a denormal operand is flushed to zero with its sign, with no flag,
     in every function that takes one, fabs included;
   - an operand with exponent field 255 is not taken as a NaN or an
     infinity: fadd of 0x7FC00001 and 0xFF400000 gives 0x7E800000, and
     the fused functions take it as 1.f x 2^128; no function but flut
     returns a NaN, and a result with exponent field 255 has a zero
     fraction;
   - a result too large for the format is the infinity of its sign and
     sets Status;
   - rounding is to nearest, ties to even;
   - a fused result lies within 3 units in the last place of the exact
     result, the data sheet's bound, on random cases and on the
     constructed cases of `wtl3132-fused-rounding` below;
   - with ABin = 0.0, fmac is an IEEE multiply, zero's sign included;
   - fix rounds toward −∞ with M1 = 0;
   - flut gives 0x7FFFFFFF for a zero operand and zero for an operand
     above 0x7F800000.

   The other rules the data sheet states have their own pins: fabs,
   float and fix with their clamps, fstsr, fclsr's first-cycle clear,
   Encn, M8 and FPEX's polarity, a floadrc's C bus, the three bypass
   modes and the same-cycle rules (sections 6.1, 6.3).
3. **What TMC observed of the WTL3132.** An add that underflows raises
   FPEX, and a multiply that underflows does not [CMIS p. 37;
   `wtl3132-vp-macros.lisp`].
4. **The WTL3164,** each pin citing its page of [WTL3164] or its TMC
   file (section 6.2):
   - cold boot's three mode words read back as 0x48000000, 0x01000000
     and 0x28000000, SR1 being the code's 0x48 and not the change log's
     0x68 [`wtl3164-init-uc.lisp`]; the initialization's chained passes
     leave T0 and T1 zero [`wtl3164-init-uc.lisp`, step 5];
   - the decoder against the instruction listing: each listed row
     decodes to its entry, and every other encoding to the reserved one,
     a nonzero C3..C0 and a status or code register transfer with a
     nonzero C12..C0 included [pp. 6, 93-94, 105, 148, 150, 152-155];
   - the operand selects of TMC's FMUL, FADD-SUB (add, subtract,
     reverse subtract) and FDIV statics and of each MONADIC group,
     through the latch map [pp. 110-140; `basics.lisp`]; the words TMC
     issues under a static no row matches, each decoding as reserved
     and making its transfer: the double mod-pi reduction's load of Y's
     low half under DFLOAT's static, so the reduction's result is the
     routine's [p. 87; `mod-pi-imps.lisp`], and the register-file save
     and restore under 0x1FF, so a saved and restored register file
     comes back whole [`general-accessors.lisp`];
   - FCMP's codes 0, 4, 5 and 15, SR11 bit 5 for each condition as a
     STATUS-STORE two words later reads it, and the constant compare of
     X with Y [pp. 64, 83, 114; `compares.lisp`];
   - a delay-pipe stream of each divide and square root, whose captured
     status and stored results are the operation's, for L of 10, 16, 17
     and 30, the double divide's with its wait of 14 [p. 60;
     `mi-w64-pipes.lisp`; research survey §62.1]; the word streams of
     Paris's single and double tangent, four divides at issue + 9 and
     issue + 16, one gap a word longer where the executor's
     loop-closing word falls, every divide accepted and every quotient
     the operation's [`trig-imps.lisp`]; an unload that a multiplier
     instruction in word issue + L − 2 delays by one word [p. 59]; a
     second long issue at issue + L − 3 or issue + L − 2, which is
     ignored, and one at issue + L − 1, which is accepted [p. 60]; SR11
     bit 6 as stores at issue + 2 and in the landing word read it
     [pp. 58, 81];
   - Weitek's sum of eight products with the chained forms [p. 61]; a
     stencil prologue from `mi-general-stencil-2.lisp`; the verifier's
     chained multiply-add kernel, which leaves its expected 4.0,
     0x40800000 [ARC61 tape 2, cm-optional
     `verifiers/float/f6103/float-ch-mult-add-test.lisp`]. The kernel
     leaves 4.0 too if the chained add took the product of the chained
     word one earlier, so it pins the kernel's decoding and not the
     latch timing, which the sum of eight products and the stencil
     prologue pin (research survey §62.3);
   - FPEX: with DVZ enabled, a division by zero raises FPEX at the end
     of its issue word, so the capture after its result sees code 13
     with FPEX clear, and with OVF enabled an overflowing multiply
     raises it at the end of w + 2 [pp. 74-75; `mi-w64-pipes.lisp`];
     a STATUS-STORE of SR3 in the word after a division by zero reads
     DVZ [p. 75, figure 71]; a status load that sets FPEX TAKEN raises
     FPEX [p. 81];
   - with DNRM CONTROL 0, 1.0 times the smallest denormal gives +0 and
     changes no sticky flag [p. 73];
   - FLOAT of 16777219 gives 16777218 under every rounding mode
     [p. 130];
   - FPASS passes a signalling NaN unchanged and raises NaN; FABS of it
     gives the NaN with sign 0 [pp. 137, 159];
   - a 64-bit add from FADDI on the low words and the carry form on the
     high words, 0xFFFFFFFF + 1 carrying into the high word [pp. 81-82];
   - RESET zeroes SR0 to SR11 [p. 140];
   - a code register load of an FMUL's six bytes followed by EXCR, which
     issues the multiply [p. 102, example 8]; code register stores
     after a known instruction, by the byte map [pp. 93-94];
   - a load and a result that write one register in one word, the load
     winning, and a concurrent multiply-add on the shared CDADDR, the
     ALU's sum winning [p. 45].
5. **Cold boot's FPU probe** answers WTL3132 on a WTL3132 machine and
   WTL3164 on a WTL3164 machine through the part
   (`design-sprint-fpu.md` §11.3, item 2).

Steps 1, 3 and 4 of the WTL3132 wrapper and the flags have cases at
each binade edge, at 2^128 and 2^-126 before and after rounding, and at
each flag's boundary.

**Labelled readings.** Each entry of section 16.2 has a test that
exercises it and expects the record, at each case its alternative
decides differently (invariant I9). A test of a labelled reading names
its entry, so changing the reading changes the test with it. The
readings whose cases are the least obvious have these pins, each value
computed exactly from the operands (IEEE754 §§4, 7):

- `wtl3132-fused-rounding`: the constructed fused multiply-adds whose
  round-to-nearest intermediate lands on a single-precision midpoint
  round once, as round to odd computes, and the round-to-nearest
  control rounds them wrongly, so the test shows that it can see the
  difference (section 6.3). The data sheet's bound, in item 2, is the
  only historical claim about them.
- `wtl3132-underflow`: fmac of 0x20000001 by 0x1FFFFFFE with
  ABin = 0.0 has the exact result 2^-126 − 2^-172, which rounds to
  2^-126: the result is 0x00800000, not flushed, and Zero stays clear,
  where tininess judged before rounding would give +0 and set Zero. The
  instruction records the entry; in strict mode its dynamic word stops
  with `strict-inference` naming it and leaves the state before the
  bundle.
- `wtl3164-underflow`: FMUL of 0x1F400000 by 0x1F000000 is
  1.5 x 2^-130, exact. In IEEE mode with UNF CONTROL 0 it gives the
  unrounded 0x7EC00000 with UNF and code 10; with UNF CONTROL 1 the
  denormal 0x000C0000 with UNF and code 4; in FAST mode +0 with UNF,
  INX and code 0. DFMUL of 0x1FC8000000000000 by 0x1FC0000000000000,
  1.5 x 2^-1030, gives 0x7F98000000000000 with code 10,
  0x0000180000000000 with code 4, and +0 with code 0, likewise. FMUL of
  0x8D800000 by 0x0D800000, −2^-200, gives −0, 0x80000000, with UNF,
  INX and code 1 in FAST mode and 0xDB800000 with UNF and code 10 in
  IEEE mode with UNF CONTROL 0. DFMUL of 0x2000000000000001 by
  0x1FFFFFFFFFFFFFFE, whose exact result 2^-1022 − 2^-1126 rounds to
  the smallest normal magnitude under round to nearest and toward +∞,
  is not tiny there [WTL3164 p. 161]: 0x0010000000000000 with INX alone
  and code 6, in every mode. Under round toward zero and toward −∞ it
  is tiny: +0 with UNF, INX and code 0 in FAST mode; the unrounded
  0x000FFFFFFFFFFFFF with UNF, INX and code 11 with UNF CONTROL 0; the
  denormal 0x000FFFFFFFFFFFFF with UNF, INX and code 6 with UNF
  CONTROL 1. FMUL of 0x20000001 by 0x1FFFFFFE is the single case:
  0x00800000 where the double gives 0x0010000000000000, and 0x007FFFFF
  for 0x000FFFFFFFFFFFFF. Each tiny case records the entry its mode
  decides, `wtl3164-underflow` in FAST mode, `wtl3164-unrounded` with
  UNF CONTROL 0 and `wtl3164-unf-control` with UNF CONTROL 1; in strict
  mode its dynamic word stops with `strict-inference` naming it and
  leaves the state before the bundle.
- `wtl3164-trap-results`: FMUL of 0x7F000000 by itself gives +∞ under
  round to nearest and 0x7F7FFFFF under round toward zero, with OVF,
  INX and code 9, with the OVF enable set and clear alike; only the
  first records the entry.
- `wtl3164-conversions`: DFIX of +∞ and of 2^31 give 0x7FFFFFFF and
  DFIX of −∞ gives 0x80000000, each with IOVF and code 8; FIX of the
  quiet NaN 0x7FC00000 gives 0x7FFFFFFF with NaN and code 15; DFIX of
  2147483647.5 gives 2147483647 with INX and code 6, and records
  nothing.
- `wtl3164-wrap`: FDW of 0x00000001 gives 0x75000000, of 0x00400000
  0x00000000 and of 0x007FFFFF 0x007FFFFE [WTL1164 p. 41]; FUDE of
  0x7FFFFFFF gives 0x00400000 with code 6, of 0x00000000 0x00400000
  with code 4, and of 0x007FFFFF 0x00800000 with code 6 [WTL1164
  p. 42], in every rounding mode, none of them changing SR3 or raising
  FPEX with every enable set [p. 135].
- `wtl3164-denormal-operand`: FMUL of 0x80000001 by 1.0 gives −0,
  0x80000000, with code 1 and no sticky flag under DNRM CONTROL 0, and
  the same value with DNRM and code 12 under DNRM CONTROL 1, where FPEX
  rises at the end of the issue word.
- `wtl3164-exceptions`, `wtl3164-dnrm-fpex` and the enables: for each
  exception, one operation that raises
  it, run with SR2 holding that enable alone, or DNRM CONTROL for DNRM,
  and with SR2 clear: FPEX rises in the first run only, except for UNF,
  which raises it in both in IEEE mode; SR3 gains the operation's mask;
  and the delivered result is the same in both runs. The operations, in
  single precision and IEEE mode with UNF CONTROL 0: FADD of 0x7FC00000
  and 1.0 (NaN, 0x7FFFFFFF, code 15); FADD of 0x7F800000 and 0xFF800000
  (INV, 0x7FFFFFFF, code 14); FDIV of 1.0 by +0 (DVZ, +∞, code 13);
  FADD of 0x00000001 and +0 (DNRM, +0, code 12); FMUL of 0x7F000000 by
  itself (OVF and INX, +∞ under round to nearest, code 9); FMUL of
  0x0D800000 by itself, 2^-200 (UNF, the unrounded 0x5B800000, code
  10); FADD of 1.0 and 0x30800000 (INX, 1.0, code 6); FIX of 0x4F800000,
  2^32 (IOVF, 0x7FFFFFFF, code 8). The first four raise FPEX at the end
  of the issue word and the rest at the end of w + 2. Mixed cases:
  FADD of the signalling NaN 0x7FA00000 and 1.0 raises NaN alone and
  gives 0x7FFFFFFF; under DNRM CONTROL 1, FADD of 0x00000001 and 1.0
  gives 1.0 with DNRM alone and code 12, FDIV of 0x00000001 by +0
  raises DNRM and INV, code 14, giving 0x7FFFFFFF, and FADD of
  0x7FC00000 and 0x00000001 raises NaN and DNRM, code 15; under DNRM
  CONTROL 0, FMUL of 0x00000001 by 0x7F800000 raises INV alone, code
  14. In FAST mode the underflowing FMUL raises no FPEX with SR2 clear,
  and FPEX through INX with the INX enable set.
- `wtl3164-chained`: a chained FMUL-FADD with MBIN 0 passes X into the
  latch as FPASS does, a signalling NaN unchanged with NaN raised; a
  single product in the latch reads back through a later chained add
  as a register holding it would.
- `wtl3164-integer-results`: FMULIL of 65536 by 65536 gives 0 with IOVF
  and code 8, and FMULIM gives 1 with code 4; FADDI of 0x7FFFFFFF and 1
  gives 0x80000000 with IOVF and code 8 and carry 0, and of 0xFFFFFFFF
  and 1 gives 0 with code 0 and carry 1; FABSI of 0x80000000 raises
  IOVF.
- `wtl3164-logical`: MINMAX's minimum of +0 and −0 is −0, of 1.0 and
  −2.0 is −2.0, and of the unsigned integers 1 and 0xFFFFFFFF is 1; AND,
  MOV and SLL leave the lines with the code they held.
- `wtl3164-code-register`: a status load's code word put in the code
  register by code register loads makes EXCR a reserved instruction,
  which makes its transfer and changes no status register. A code
  register load of a NOP's six bytes, a status load of SR11 that sets
  FPEX TAKEN in one node, an FMUL, a status load that clears TAKEN and
  a code register store record the entry at the FMUL's word, and the
  store drives the FMUL's bytes; the same stream with TAKEN never set
  records nothing.
- `fpu-power-up-zero` for the code register's bytes: from power-up, a
  load of CR0 alone and a store of CR3 record the entry at the store,
  and a store of CR0 does not; EXCR after an FMUL records nothing.
  Restore refuses a state whose CR3 is unwritten with any of its code
  word bits set, and accepts one with CR0 written and nonzero and the
  other bytes unwritten and zero.
- `wtl3164-inx-enable`: FADD of 1.0 and 2^-25 with SR0 0x01 and SR2
  0x02, inside the fast path's domain, gives 1.0 with INX and code 6,
  raises FPEX and records the entry with `fpu-host` on and off, and in
  strict mode stops at the same bundle both ways.
- `wtl3164-same-clock-code`: a concurrent multiply-add whose product
  overflows and whose sum is +∞ shows code 2 to the capture in the next
  word, and records the entry; one whose two codes agree records
  nothing.
- `wtl3164-fpex-taken`: with OVF enabled, an overflowing FMUL issued at
  w sets FPEX TAKEN as a STATUS-STORE of SR11 at w + 2 reads it, and
  records the entry there; a store at w + 3 reads it set and records
  nothing.
- `wtl3164-load-supersedes`: a load of R5's high half in the word an
  ALU result into R5 lands leaves R5's low half the result's; a status
  load of SR3 in the word an inexact result lands leaves SR3 as loaded;
  RESET in the word an overflowing result with OVF enabled lands leaves
  FPEX TAKEN 0 with FPEX raised in that word. Each records the entry.

### 11.4 Differential, sharded and random runs

- **Fast path toggled.** Every FPU test and program runs with `fpu-host`
  on and off, and with the part's fast paths on and off
  (`design-sprint-fpu.md` §11.4). The runs must agree on canonical
  state, the inference record and modeled time.
- **Lazy against eager.** With `sprint-lazy` off the part calls
  `fpu_word()` in every bundle, the eager model of invariant I4.
- **Sharded against one thread,** with shard counts that split every
  section, under ThreadSanitizer (invariant I1). Among the starting
  states is a restored snapshot whose section has written some FPU
  classes and not others: every shard count reads the same written
  bits, from the one control state of the section, and records
  `fpu-power-up-zero` at the same cycle as the serial run.
- **Random streams.** The array's differential generator draws FPU
  fields on machines with FPUs: every function, Abin, Adst, IOCt and
  XCNT code, static and dynamic words in random runs, WTL3164 status
  loads with per-node bypass, rounding, FAST-mode and enable settings,
  and operands from every class: normal, denormal, zero, exponent field
  255, next to overflow, next to underflow and next to the domain's
  edges. `make check` runs it at its length and `make
  check-differential` at five times, comparing the default fast paths
  with none, bit for bit.
- **Arithmetic.** The fast path against the wrapper on random and
  boundary vectors (invariant I6).

### 11.5 Fuzzing and sanitizers

- `fuzz_sprint` (`tests/fuzz/fuzz_sprint.c`) takes a saved form of the
  part, the models' state included, followed by bundle commands with
  FPU fields; restore must refuse the state or accept it, and an
  accepted state runs the commands with the fast paths on and off,
  which must agree. It reaches every stage, slot, written-bit and
  timing check of `fpu_check_state()` and every guest-derived index
  (invariant I7); an accepted state that fails the array with
  `CM2_ERR_INTERNAL` is a bug the fuzzer reports, since a restored
  state inside the windows leaves every stage a receive writes free
  (invariant I5).
- `make check-asan` and `make check-ubsan` run the whole suite; the
  project requires both for the floating-point models, arithmetic and
  bit-level code, and `make check-tsan` for the sharded path
  (`CLAUDE.md`).

## 12. Performance

### 12.1 Cost model

An FPU instruction costs, per node of the range, its arithmetic and its
bookkeeping: the operand capture into a bank, the result's stage and its
application, and the loads. Measured rows come from the kernels of host
measurements §9, on one thread of the primary host loaded to load
averages of 79 to 81, without the step's bookkeeping:

| Work, per node and instruction | 256 nodes | 2,048 nodes | Basis |
|---|---|---|---|
| fast path: an add with the domain test and the flags from the value | 0.29-0.30 ns | 0.29-0.30 ns | measured |
| the WTL3132 wrapper's shape: an add in double precision rounded to odd, then to single | 11.3-12.2 ns | 13.4-14.7 ns | measured |
| SoftFloat `f32_add`, `f32_mul`, `f32_mulAdd` | 5.6-5.9, 4.0, 7.2-7.4 ns | 5.7-6.4, 4.0-4.2, 7.3-7.9 ns | measured |
| operand capture and stage application: about four 32-bit copies | 0.24-0.27 ns | | estimated: four row copies at the measured 0.061 to 0.067 ns |
| the WTL3164's entries, `w64_readings()`: mask arithmetic over each lane's outcome bytes, operand exponent fields, SR0 and SR2, and one OR per block | 0.1-0.3 ns | | estimated: about twenty vector operations per group of four to sixteen lanes, at four a cycle and 4.5 GHz |
| settling and the control state, per acting word | 20 to 40 ns per word for the part's whole control | | estimated (`design-sprint-fpu.md` §12.1) |

For a single-precision Paris add at 8,192 processors (256 nodes), the
32 instructions cost 2.4 to 2.5 µs on the fast path and 2.0 to 2.2 µs of
bookkeeping, inside the part's 28 to 38 µs (`design-sprint-fpu.md`
§12.1); with every operand outside the domain the arithmetic alone
costs at least 93 to 100 µs (estimated: 32 times 256 times the
wrapper's shape). The WTL3164's double-precision work is not measured;
`sprint-fpu-dadd` measures it.

### 12.2 Budgets

| # | Budget | Basis |
|---|---|---|
| F1 | the fast path: at most 0.6 ns per node per instruction on a WTL3132 and 0.9 ns on a WTL3164 | twice the measured kernel; the WTL3164 adds the estimate for `w64_readings()` |
| F2 | the WTL3132 wrapper on an add, multiply or fused multiply-add: at most 30 ns per node per instruction | about twice the measured shape at 2,048 nodes |
| F3 | the models' memory: at most 399 bytes per node | Q4, section 5.3 |
| F4 | the models' suites, inside the part's 30 s in `make check` | `design-sprint-fpu.md` §12.2, S6 |

A budget that a measurement misses is a design question: the kernel or
the layout changes, and this section changes with it.

### 12.3 Benchmarks

`cm2-bench` measures the models in two ways:

- **Kernels.** `fpu-host-kernel` and `fpu-wrapper-kernel` run one
  operation through `fpu_word()` over 256 and 2,048 nodes, in the domain
  and outside it, with the bookkeeping included, against F1 and F2; they
  are the measured rows of section 12.1 under the model's own code.
- **Streams.** The part's `sprint-fpu-add` (WTL3132), `sprint-fpu-dadd`
  (the WTL3164's double-precision add) and `sprint-fpu-edges` (every
  lane outside the domain) measure the models inside the part's
  bundles (`design-sprint-fpu.md` §12.3).

Each reports host time per node and instruction with the header
`cm2-bench` prints (host, OS, compiler, flags), with `fpu-host` on and
off. Changes to the models' kernels come with before-and-after numbers
from these workloads (`CLAUDE.md`).

**Build time.** The models add six C files under `src/fpu/`, the
platform layer's one and no schema of their own; the arithmetic files
are the largest, a few hundred lines each (estimated).

## 13. Portability

- **The host floating-point environment.** `src/platform/fpenv.h`
  declares `cm2_fpenv_available()`, `cm2_fpenv_enter()` and
  `cm2_fpenv_leave()`: enter saves the thread's controls and flags and
  sets a fully defined control word, leave restores both.
  `src/platform/fpenv.c` holds one branch per architecture under `#if`:
  on AArch64 it writes FPCR whole: round to nearest, every trap enable
  off, and FZ, FZ16, AH, FIZ, DN and NEP clear; on x86-64 it writes
  MXCSR whole: round to nearest, every exception masked, FTZ and DAZ
  clear. On any other architecture `cm2_fpenv_available()` is false and
  the fast path declines every lane, so the reference path runs. The
  domain excludes every case in which the controls the two hosts lack
  in common could matter (denormals, tininess, underflow), so the fast
  path's results are the same on both.
- **Vectors.** The domain kernel uses 128-bit vectors through
  `src/platform/simd.h`, which the array's kernels use, extended by the
  single-precision lanes and compares the kernel needs, with NEON on
  arm64. A host without them reports `fpu-host` unavailable and runs the
  reference path, which is portable C17.
- **SoftFloat** is portable C, built with thread-local state and round
  to odd (design §2.2).
- **Byte order.** 64-bit values and halves are formed by shift and mask,
  never by reinterpreting bytes.
- **Threads.** The models run on the array's shard workers and start no
  thread of their own.

## 14. Dependencies

No new dependencies. SoftFloat 3e and TestFloat 3e are vendored, both
BSD-3-Clause (design §2.2), and cm2's build of SoftFloat enables the
round-to-odd mode section 6.3 uses (`-DSOFTFLOAT_ROUND_ODD` in the
Makefile). TestFloat is linked by the tests only. The models also use
the C standard library and the platform layer.

## 15. Alternatives considered

**A separate FPU part.** The FPU could be an array part of its own
beside SPRINT. The float bus and the status lines run between the two
chips inside one word: SPRINT drives the bus an FPU load takes in the
same word, and latches the word an FPU store drives. Two parts would
need the frame to carry a bus between parts within a step and an order
between their hooks, a mechanism for one pair of chips. Models called
by the part make the bus internal by construction
(`design-sprint-fpu.md` §15).

**Loads in the part's effect buffer.** The models could write their
loads into SPRINT's effect buffer, as one more kind of effect. The part
would then have to know where each FPU register lives to install it, or
the interface would carry a generic effect format between the two. A
load list owned by the model, which `fpu_commit()` installs, keeps each
side's next state in its own types, and the part's buffer stays
SPRINT's.

**WTL3164 timing per node.** The WTL3164's status registers could select
each node's latency, I/O mode and FPEX timing, with stages per node.
That covers settings no recovered code loads, at the price of per-node
stage tables, windows and settling for every floating-point word, and
it gives up invariant I1. The model stops a status load that would
select another timing instead (section 6.2), which keeps the stages
shared.

**A pooled schedule.** Work in flight could sit in a pool of slots,
taken at issue and freed when the work lands, sized by the most work
the latencies let a run keep in flight. The pool's capacity is then a
property of every state restore accepts, not of the stream that would
have produced it: a restored state can fill the pool and leave the next
issue without room, so restore needs a capacity rule that mirrors the
allocator, the receive a failure path for a full pool, and the saved
form a canonical slot order. Stages selected by the acting word's
clock make the place each piece of work goes a function of its clock,
so a state inside the windows always has room (invariant I5) and the
saved form has one order by construction (section 5.1).

**The STALL rule's alternative.** STALL works as documented, cancelling
the instruction of its own word, and the static field reaches the chip
one word ahead of the dynamic, so word k's dynamic pairs with the static
latched in word k + 1. It fits every recovered word, including the
pins of section 11.3, item 1. It loses because it leaves TMC's own
account unexplained: TMC calls the board's stall timing broken and pads
its runs "to NOP the dyn latches", which the rule of section 6.1
explains and this one does not [`cmis/uc/f6101/mi-fpu-pipes.lisp`]. The
two differ only in `wtl3132.c`'s pairing of the latches, which the
test-only build swaps.

**Lenient WTL3164 decoding.** The decoder could ignore the select bits a
row fixes and take every pattern of a function's other selects, as some
decoders of reserved encodings do. Group 0 would then read any pattern
with ABIN set as EXCR, and the words of section 6.2 that run under 0x1FF
or under a stale DFLOAT static would issue the code register's word in
place of their own: the router's send-to-queue index processor would
move none of its data, time sharing would neither save nor restore the
register file, and the double mod-pi reduction would keep the wrong
constant in Y. The strict decoding follows the listing and gives those
routines their results; the other words found to decode differently
write a register their routine does not read (research survey §62.3).
The sheet's "unpredictable" leaves either open, so the choice is
labelled (`wtl3164-undefined-op`).

**Decode-time stops for functions without a known meaning.** The model
could stop on any static whose function it does not implement, naming
the function. The data sheet gives every listed function a meaning, and
Paris's integer multiplies issue FMULIL, its minimum and maximum
MINMAX, and its router's send path ILOG, FMULIL and FADDI [ARC61 tape
2, cm-optional `paris/hardware/router/f6102/sprint-router.lisp`], so a
stop would end runs the chip completes. With one table of the listing
every word decodes, and the interface has no decode-time stop.

**Masking the writes a load supersedes.** The receive could clear, in
the next control state, every write of the stages due at the end of its
word whose target the word's loads write, by a table from each
`FPU_WRITE_` bit to its target. That table is a list whose
completeness the sheet's priority rests on, and it must grow with every
write bit. Commit applying the stages due at the end of the word before
its loads gives the same priority by construction, needs no table, and
leaves the receive unable to edit a stage on a load's account
(section 5.3).

**A code register per node.** The chip keeps the older word in a node
whose FPEX TAKEN is set, so code registers could differ between nodes,
and EXCR would issue different instructions in one section. That gives
up invariant I1 for a trap-handler mechanism no recovered code uses:
under the strict reading TMC's code never issues EXCR. One code word
per section, written in
every node, keeps control uniform, and the difference is labelled
(`wtl3164-code-register`).

**The status queues.** SR4 to SR10 could follow each result's
destination and unit status as the chip's queues do [WTL3164
pp. 76-80], which needs a destination and a unit code per stage and
per node, and the queue rules for every unit. No recovered code reads
them; TMC's save and restore copy them as they are. Holding what a
status load wrote costs nothing and is labelled
(`wtl3164-status-registers`).

**Host floating point with the flag register.** The host's arithmetic
could compute every lane, with the flags read from FPSR. It costs 15.2
to 16.0 ns per node with the flags read around each scalar operation and
3.9 to 4.1 ns with NEON and one read per vector, against 0.29 to 0.30 ns
for the domain kernel (host measurements §9), and it still needs the
wrapper for every Weitek deviation. The domain makes the flags a
function of the value, so no flag register is read.

**SoftFloat for every lane.** With no fast path, every operation takes
the wrapper, about forty times the domain kernel's cost (section 12.1),
and a floating-point Paris add's arithmetic alone exceeds its modeled
time several times over. The fast path is defined equal to the wrapper,
so it adds speed without adding a second definition.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| The STALL rule is wrong for word sequences no recovered code uses | Medium | a guest's FPU sequence computes differently from hardware | the rule is one function, labelled `wtl3132-stall` and recorded in every dynamic word; the alternative runs the pins in a test build; the matrix board's PAL equations or a logic trace would settle it (section 16.3) |
| The Weitek edges (the WTL3132's flushed sign, tininess and exponent-255 operands; the WTL3164's FAST-mode flush, UNF CONTROL 1's rounding, conversion clamps and wrap details) differ from hardware | Medium | edge results differ; no in-domain result changes | each is a labelled rule recorded at use; the fast path's domain excludes them |
| The WTL3164's exception readings differ from hardware: NaN without INV, DNRM CONTROL 1's FPEX, the class of an inexact zero, the INX enable, FPEX TAKEN's timing | Low | a status code, an FPEX or an SR3 or SR11 bit differs for an operation with a NaN or denormal operand or an enabled exception; Paris's exception handling captures the codes | each reading is its own entry, recorded wherever it decides (section 16.2); the data sheet gives the priority, the classification and the timing [WTL3164 pp. 64, 73-75, 81, 161]; the translation from SoftFloat's flags is one function tested flag by flag |
| The FAST-mode underflow sets no sticky flag on the chip | Medium | SR3's UNF and INX differ after every Paris underflow, since cold boot selects FAST mode; the result and the status code are the same | `wtl3164-underflow`, recorded at every FAST-mode tiny result; a status store of SR3 after a known underflow on a WTL3164 would settle it |
| The flut seed table differs from the ROM | High | quotients differ from hardware in their last bits | `wtl3132-flut-table`, recorded at every flut; a ROM dump or a table in TMC's material would settle it |
| The boards clock the WTL3164's divide unit at CLK, not twice CLK | Low | long operations land later, and TMC's pipes would read results before they land | `wtl3164-divide-timing`, recorded at every long issue; TMC's waits and its tangent and logarithm divides fit only twice CLK (section 6.2; research survey §62.1); a board's DIVCLK wiring would settle it |
| A reserved WTL3164 encoding does something on the chip | Low | the router's send-to-queue index processor, the time-sharing save and restore of the register file and the double mod-pi reduction, whose words match no row, would compute differently | `wtl3164-undefined-op`, recorded at every reserved issue; TMC shipping those routines makes the transfer-only reading the likely one (section 6.2) |
| The boards stall the WTL3164 in words without a dynamic part | Low | captures of such slots read code 4 on hardware | `wtl3164-status-lines`, recorded where a capture takes a held code; TMC's capture latencies pin the codes (section 11.3, item 4) |
| Many WTL3164 dynamic words have BADDR 1 or 3 and no transfer, so `fpu_may_stop()` marks them | Medium | bundles that may stop run on the serial path and end the sequencer's run-ahead (`design-sprint-fpu.md` §6.2; `design-array.md` §6.13), slowing WTL3164 code | research survey §62 counts such words in the 6.1.04 image; `TODO.md` tracks measuring their cost against the alternatives of section 16.3, item 4; decode cannot see the latched static that would narrow the set (invariant I3), and narrowing the mark would break invariant I1 |
| The chip delivers PARIS60's biased overflow result under an enabled OVF, not the data sheet's | Medium | every overflowing Paris operation on a WTL3164 machine, which cold boot's SR2 runs with OVF enabled, delivers a different value | `wtl3164-trap-results`, recorded at every overflow with OVF enabled; the reading is one rule in the wrapper; a status and result dump of an overflow on a WTL3164, or a TMC routine that relies on the scaled result, would settle it (section 16.3) |
| The microcode issues floadrc in sequences the C-bus rule decides | Low | an operand differs from hardware | `wtl3132-c-bus` and `wtl3132-same-cycle`, recorded at use; a static count of floadrc words in the image would show whether any exists (`TODO.md`) |

### 16.2 Labelled readings

Each row is an entry of `src/core/inference.c` (section 7.4), recorded
when a result rests on it. SPRINT's entries, `float-bus-undriven-ones`,
`float-bus-conflict` and `wtl3132-status-wiring` among them, are
`design-sprint-fpu.md` §16.2's.

| Entry | Section | Rule | Recorded when |
|---|---|---|---|
| `fpu-power-up-zero` | 5.2 | unwritten FPU state reads 0 | a class its section has not written is read |
| `wtl3132-encn` | 6.1 | Encn drives Encn0; Encn1 is 0 | an instruction with Encn set executes |
| `wtl3132-stall` | 6.1 | the instruction formed in word w executes iff word w + 1 is dynamic | a dynamic word issues |
| `wtl3132-c-bus` | 6.1 | a C-bus operand other than a floadrc's own, MBin as well as ABin, takes the result written in the instruction's second cycle, or 0; a floadrc forming then does not reach it | such an operand is read |
| `wtl3132-misc` | 6.1 | fclsr and fstsr write no register; fstsr's upper bits 0; per-instruction Status under M8 | the rule decides a result |
| `wtl3132-reserved-op` | 6.1 | a reserved code writes nothing; its transfer happens | one executes |
| `wtl3132-underflow-status` | 6.1 | an underflowing fadd, fsub or fsubr sets Status; nothing else does | it sets Status, or a fused instruction underflows |
| `wtl3132-m2-underflow` | 6.1 | with M2 set, every underflowing arithmetic instruction sets Status | M2 is set and an instruction underflows |
| `wtl3132-mode-bits` | 6.1 | M6, M9, M12 and M7, M10 change nothing | an fmode sets M6, M9 or M12 or clears M7 or M10 |
| `wtl3132-mode-change` | 6.1 | an instruction computes under the mode in effect when decided | one is decided within three words after an fmode, by `mode_clock`, once the mode has been written |
| `wtl3132-same-cycle` | 6.1 | a C and a D write of one register leave the D word; a temporary read in the cycle of its write gives the old value; a pre-empted C write takes the loaded word; fclsr's clear follows a Status update of its cycle | one occurs |
| `wtl3132-special-operands` | 6.3 | an exponent-255 operand is finite: 2^128 with its sign in fadd, fsub and fsubr, 1.f x 2^128 in the fused functions | one decides a result |
| `wtl3132-fused-rounding` | 6.3 | the fused functions round once | one executes with a nonzero addend |
| `wtl3132-underflow` | 6.3 | tininess is judged after rounding; a flushed result keeps its sign | a nonzero exact result lies below 2^-126, flushed or not |
| `wtl3132-zero-sign` | 6.3 | an exact zero sum is +0; with ABin = 0.0, fmna and fmns give the negated product | one occurs |
| `wtl3132-float-range` | 6.3 | float reads bits 23:0 | bits 31:24 are not their sign extension |
| `wtl3132-fix` | 6.3 | fix's ties go to even | a tie is rounded |
| `wtl3132-bypass-precedence` | 6.1 | with M3 and M0 set, an instruction loading Aadd = Cadd in the cycle a C write to that register finishes takes A from the float bus, not the finishing result | such an instruction is decided |
| `wtl3132-monadic-flags` | 6.1 | under Encn, fabs with M1 set writes Zero and Condition 0, fix and float with M1 set write Condition 0 for an operand in range, and with M1 clear fix and float leave both flags unchanged | fabs under M1, or fix or float, executes with Encn set |
| `wtl3132-flut-table` | 6.3 | the seed is a formula; a denormal reads as zero; exponents 253 to 255 give zero with the operand's sign | every flut |
| `wtl3164-bypass` | 6.2 | a result bypassed between data types the data sheet does not allow gives its bits | an operand reads a register through the bypass, whatever the two data types: no stage records one |
| `wtl3164-status-lines` | 6.2 | a word without a dynamic part drives no status code, so the lines hold the latest result's code across it | a capture takes a code that landed more than one word before |
| `wtl3164-divide-timing` | 6.2 | the divide clock runs at twice CLK, so L is 10, 16, 17 and 30 | a divide or square root issues |
| `wtl3164-divide-overlap` | 6.2 | a long issue while a long operation is due two or more words later is ignored: it writes nothing, raises nothing, drives no code and occupies no unit, its transfer happens and the code register takes its word; one issued later is accepted and both complete (p. 100 calls the results of an overlapping issue unpredictable; TMC's tangent and logarithm IMPs rely on the issue at issue + L − 1 being accepted) | a long issue is ignored, or is accepted while another long operation is in flight |
| `wtl3164-io-mode` | 6.2 | I/O mode 0 transfers as mode 8 | a store executes in a node whose I/O mode is 0 |
| `wtl3164-chained` | 6.2 | a latch holds a product as a register would; MBIN 0 passes X or Y as FPASS or DFPASS does | a chained form executes |
| `wtl3164-compare` | 6.2 | a compare reads a denormal as zero and raises no DNRM under either setting of DNRM CONTROL; a greater or less compare of unordered operands raises NaN, not INV | a compare reads a denormal, or a greater or less compare reads a NaN |
| `wtl3164-conversions` | 6.2 | a conversion to integer of an infinity or an out-of-range value gives 0x7FFFFFFF or 0x80000000 by its sign, with IOVF; of a NaN, 0x7FFFFFFF with NaN | the clamp decides a result |
| `wtl3164-undefined-op` | 6.2 | a code word no row of the listing matches writes nothing, raises nothing, drives no code and occupies no unit; its transfer happens and the code register takes its word | one issues |
| `wtl3164-status-registers` | 6.2 | SR4 to SR10 and SR11's bits 3:0 hold what a status load or RESET wrote | a STATUS-STORE drives SR4 to SR11 |
| `wtl3164-status-store` | 6.2 | STATUS-STORE drives 0 in bits 23:0 | one executes |
| `wtl3164-same-clock-code` | 6.2 | when an ALU result and a multiplier or divide-unit result land at the end of one clock, the lines keep the ALU's code, which the pins show at the end of that clock | the two codes differ in some node |
| `wtl3164-underflow` | 6.2, 6.3 | in FAST mode a tiny result is zero with the result's sign, sets UNF and INX, and raises no FPEX for UNF | a result is tiny in FAST mode |
| `wtl3164-exceptions` | 6.2 | a NaN operand raises NaN, not INV | an operand is a NaN |
| `wtl3164-denormal-operand` | 6.2 | a denormal operand reads as zero with its sign under DNRM CONTROL 1 too | a floating operand is denormal |
| `wtl3164-trap-results` | 6.2, 6.3 | an overflow with OVF enabled delivers the data sheet's infinity or largest finite value, not IEEE 754's trap-enabled result scaled by 2^-192 or 2^-1536 | a result overflows in a node whose OVF enable is set |
| `wtl3164-integer-results` | 6.2 | FADDI and the integer MONADIC functions raise IOVF on signed 32-bit overflow, FMULIL when its product exceeds 32 bits, FMULIM never; FADDI's four forms, FNEGI, FADDIC and FNEGIB write the carry, and FABSI, FMULIL and FMULIM leave it | an integer function issues |
| `wtl3164-logical` | 6.2 | the logical functions other than MOV drive no code; minimum and maximum compare 64-bit sign-magnitude values and give the first operand on a tie | a logical function or MINMAX issues |
| `wtl3164-wrap` | 6.2, 6.3 | an unwrap rounds to nearest even whatever the mode, FUDI and DFUDI with a sticky bit below the fraction; no wrap function sets a sticky flag or raises FPEX; FDW and DFDW pass an operand that is not denormal; every wrap function drives its result's class code | a wrap function issues |
| `wtl3164-code-register` | 6.2 | the code register is one word per section, written in every node even where FPEX TAKEN is set; a word that is not remembered, or that no row matches, issues from it as reserved | a remembered word writes the code register while some node of the section has FPEX TAKEN set, or EXCR meets a word that is not remembered or that no row matches |
| `wtl3164-mode-change` | 6.2 | an operation in flight completes under the modes it issued with | a word's loads write SR0, SR1 or SR2, a status load of one of them or RESET, while a stage is due after it |
| `wtl3164-dnrm-fpex` | 6.2 | under DNRM CONTROL 1 a denormal operand raises FPEX as an enabled source exception does | a floating operand is denormal in a node whose DNRM CONTROL is 1 |
| `wtl3164-inx-enable` | 6.2 | the INX enable changes no result | the node's INX enable is set for an instruction whose status map marks it |
| `wtl3164-status-classes` | 6.2 | codes 0 to 7, 10 and 11 class the delivered value and 8, 9 and 12 to 15 outrank them: a zero drives 0 or 1 even when inexact, and an integer result's code classes its value | a delivered zero is inexact, or an integer result drives a code |
| `wtl3164-long-source-fpex` | 6.2 | a long operation's source exceptions raise FPEX, set FPEX TAKEN and join SR3 at the end of its issue word | a long operation raises a source exception |
| `wtl3164-fpex-taken` | 6.2 | a result exception sets FPEX TAKEN with FPEX, at the end of the word its result lands in | a STATUS-STORE of SR11 issues in the word in which a result that raised FPEX in some node lands |
| `wtl3164-unf-control` | 6.2, 6.3 | in IEEE mode with UNF CONTROL 1 a tiny result is IEEE 754's denormal | a result is tiny in IEEE mode with UNF CONTROL 1 |
| `wtl3164-unrounded` | 6.2, 6.3 | an unrounded number's exponent field holds the biased exponent modulo 2^8 or 2^11, a field E reading as E − 2^8 or E − 2^11 for E ≥ 1 and as 0 for E = 0; an unrounded result raises INX when its rounding was inexact | a result is tiny in IEEE mode with UNF CONTROL 0, or an unwrap issues |
| `wtl3164-transfer-bits` | 6.2 | a status or code register load ignores bus bits 23:0 | such a load's bits 23:0 are not zero in some node |
| `wtl3164-load-supersedes` | 6.2 | a load is the last writer of its word: a load of one half leaves a landing result's other half, a status load leaves the loaded value, RESET leaves every status register zero | a half register load writes a register a result landing in its word writes, or a status load or RESET issues in a word a result lands in |

Decision D7 asks the owner of a recorder to list where it records more
than a result needs. In these rows the recording condition can hold
while the rule and its alternative give the same result, so a record may
name an entry no result needed, though it never misses one:

- `wtl3132-stall`, in every dynamic word, of which only those at the
  ends of a run decide anything;
- `wtl3132-c-bus`, for an operand the alternative reading would give
  the same word;
- `wtl3132-fused-rounding`, `wtl3164-chained` and `wtl3164-conversions`,
  for a result the alternatives give alike;
- `wtl3132-mode-bits` and `wtl3132-mode-change`, whatever the bits mean
  for the instructions that follow;
- `wtl3164-bypass`, for a read whose register the write leaves
  unchanged, or a bypass between data types p. 101 allows;
- `wtl3164-divide-timing`, for a divide whose result nothing reads
  near its landing;
- `wtl3164-status-registers`, for a store of SR4 to SR11 whose held
  values nothing reads;
- `wtl3164-status-store`, in the word that issues every STATUS-STORE,
  whether or not anything reads bits 23:0 of the word it drives;
- `wtl3132-underflow`, for a positive result that both tininess tests
  flush, where neither the test nor the sign decides anything;
- `wtl3164-underflow`, for a FAST-mode tiny result in a node whose SR3
  already holds UNF and INX;
- `wtl3164-unrounded`, for an exponent field the alternative encodings
  read alike and an unrounded result whose rounding was exact;
- `wtl3164-exceptions`, for a NaN operand in a node whose SR3 already
  holds INV and whose INV enable is clear;
- `wtl3164-status-classes`, for an integer result whose code every
  reading gives alike;
- `wtl3164-integer-results`, `wtl3164-logical` and `wtl3164-wrap`, in
  every issue of their functions, of which only overflows, codes, ties,
  roundings that depend on the mode and operands that are not denormal
  decide anything;
- `wtl3164-divide-overlap`, for an accepted issue whose results nothing
  reads;
- `wtl3164-code-register`, for a write made while some node has FPEX
  TAKEN set whose word nothing reads before a write every node takes;
- `wtl3164-load-supersedes`, for a status load or RESET in a word whose
  landing result writes no bit the load changes;
- `wtl3164-mode-change`, for a stage whose result the old and the new
  modes give alike.

### 16.3 Chosen readings

Each question below has a chosen reading, a labelled rule or a stop,
recorded or raised wherever a result rests on it, and the evidence
named would reopen it. The no-FPU probe's reading is
`design-sprint-fpu.md` §16.3's.

1. **The STALL rule.** Section 6.1's rule, `wtl3132-stall`, with
   section 15's alternative kept in a test-only build. Both fit every
   recovered word; this one also explains TMC's account of the board's
   stall timing, which the alternative leaves unexplained (section 15).
   The matrix board's PAL equations or a logic trace of a static word
   followed by a dynamic would reopen it.
2. **Encodings the WTL3164's listing does not give.** Reserved: such a
   word makes its transfer and nothing else, and a row's fixed selects
   must match (`wtl3164-undefined-op`). The data sheet calls reserved
   codes unpredictable [WTL3164 p. 102]; the strict reading is the one
   under which TMC's words that match no row make their transfers: the
   router's send-to-queue index processor, the time-sharing save and
   restore of the register file and the double mod-pi reduction's load
   of Y (section 6.2; research survey §62.3). A logic trace of a
   reserved word on a WTL3164 would reopen it.
3. **The Weitek arithmetic edges.** The WTL3164's follow its data sheet
   [WTL3164 pp. 64, 67, 71, 73, 130-135, 159-161], and what the sheet
   leaves open is labelled, taken from the WTL3164's predecessor
   [WTL1164], the controller [NS32580] or IEEE 754: the FAST-mode
   underflow's sign and flags, UNF CONTROL 1's rounding, the unrounded
   exponent's encoding, the conversion clamps' values and the wrap
   functions' values, whose flags and rounding follow the WTL3164's own
   map [WTL3164 p. 135]. The WTL3132's edges are the labelled rules of
   section 6.3. The fast path depends on none of them. Test vectors from
   a working WTL3132 or WTL3164 would reopen them.
4. **A WTL3164 status load that selects another timing, and a code
   register load whose byte differs between nodes.** Each stops as
   `part-unmodeled` before it changes anything (section 6.2). TMC's
   routines load cold boot's timing settings, zeros or a code register
   they saved; Paris's EXP and EXP2 change only SR0's rounding mode and
   then load cold boot's SR0; its front-end accessors and diagnostics
   can load other values and then stop (research survey §62.3).
   Modeling them would
   give up invariant I1 (section 15). The stop marks every dynamic word
   that can decode to such a load, which costs the sequencer's run-ahead
   at each (section 16.1); the alternatives, a labelled rule that
   ignores the other timing bits, or decode that tracks the static
   latch against invariant I3, wait on the measurement `TODO.md`
   tracks. A recovered routine that loads another timing would reopen
   the stop.
5. **The divide clock.** Twice CLK (`wtl3164-divide-timing`): TMC's
   waits and the latencies its pipes name fit Weitek's figures for that
   clock and fall far short of once CLK's [WTL3164 p. 60; CMIS
   pp. 31-32]. TMC's delay pipes issue the next long operation at
   issue + L − 1, the earliest word the figures for twice CLK accept,
   except the double divide's pipe, whose three extra words put its
   next divide at issue + L + 1, and every pipe captures the status at
   issue + L + 1. Paris's tangent and logarithm divides come at
   issue + L − 1 too, or a word later where the IMP executor's
   loop-closing word falls between them (section 6.2; research survey
   §62.1). The divide-clock wiring of a WTL3164 board would settle it.
6. **The status lines in a word without a dynamic part.** No code
   (`wtl3164-status-lines`): if the boards held STALL- asserted in such
   words, the slot would show code 4 [WTL3164 pp. 64, 84], and TMC's
   captures, one word after each result, are met either way. STALL-
   cancels the next instruction [WTL3164 p. 21], so the boards cannot
   assert it in a word that precedes a dynamic one without cancelling
   TMC's own instructions (research survey §62.1). The boards' STALL
   wiring or a logic trace would settle it.
7. **The flut edge cases.** The formula and the edge rules of section
   6.3, `wtl3132-flut-table`: a zero or denormal operand gives
   0x7FFFFFFF, exponent fields 253 and 254 give zero with the operand's
   sign, and every operand with exponent field 255 gives zero with its
   sign. Each extends a case the data sheet states: the chip reads a
   denormal as zero, the reciprocals of exponents 253 and 254 lie below
   the normal range, and the data sheet's zero for an operand above
   0x7F800000 covers the rest of exponent 255. A dump of the seed ROM or
   a seed table in TMC's material would reopen them.
8. **The WTL3164's code register per section.** One code word per
   section, written in every node (`wtl3164-code-register`): a node
   whose FPEX TAKEN is set keeps an older word on the chip [WTL3164
   p. 87], which would make EXCR differ between the nodes of a section.
   Under the strict reading TMC's code never issues EXCR. A recovered
   trap handler that does would reopen it.
9. **The WTL3164's status queues.** SR4 to SR10 and SR11's divide status
   hold what a status load wrote (`wtl3164-status-registers`): no
   recovered routine uses their values, and TMC's save and restore copy
   them as they are (section 15). A recovered routine that uses them
   would reopen it.
10. **The WTL3164's overflow result under an enabled OVF.** The data
    sheet's infinity or largest finite value (`wtl3164-trap-results`),
    against PARIS60's release note, which describes IEEE 754's biased
    result on machines with double-precision accelerators [PARIS60
    p. 707]. The sheet gives one overflow result and marks the OVF
    enable as changing no result [WTL3164 pp. 110-139, 161]; Paris's
    routines pass the chip's result through unchanged, which does not
    choose between the two (section 6.2). A WTL3164's result for an
    overflow with OVF enabled, or a TMC routine that relies on the
    scaled result, would settle it.
11. **Timing the WTL3164's sources leave between two words.** The
    status code SPRINT's capture takes when two units finish together
    is the ALU's, the code at the end of the landing word
    (`wtl3164-same-clock-code`); FPEX TAKEN is set with FPEX
    (`wtl3164-fpex-taken`); a load is the last writer of its word
    (`wtl3164-load-supersedes`). DSR-in-progress needs no entry: the
    one word where the model's edge and the chip's differ, the word
    after a long issue, no STATUS-STORE of SR11 can reach (section
    6.2). Each is the order or the edge
    the model's two-phase step gives without another stage, and each
    differs from the alternative only in the word it names (section
    6.2). A logic trace of the boards' capture, or of a status store in
    the named word, would settle them.

## 17. References

Source tags are the manual's ([cm2-manual.md](cm2-manual.md),
references), with these conventions: CMIS, NS32580, WTL3164, WTL1164,
FPALG and PARIS60 pages are PDF pages, WTL3164's equal to its printed
pages; WTL3132 pages are PDF pages, the printed page plus 2; VAS87
pages are printed pages. The SHA-256 of every
recovered file cited here is listed in research survey §44, §57 or §62,
which record the evidence behind the design's readings.

- [VAS87] A. Vasilevsky, *User Manual for the Sprint Chip and Weitek
  Chip*, Thinking Machines Corporation, file
  `>ALEX>sprint>user-manual.text.7`, listing of 27 July 1987, 30 printed
  pages, TMC proprietary; `archive.org/details/alexalexsprintus00unse`
  (research survey §37). Printed page n is PDF page 2n + 1. Cited
  pp. 22, 25, 29.
- [CMIS] Bob Lordi, *CMIS Reference Manual*, version 5.2, 2 October
  1989, pp. 9, 30-32, 37.
- [WTL3132] Weitek, *WTL 3132/WTL 3332/XL-3132 32-Bit Floating Point
  Data Path*, October 1988, pp. 9, 11-18, 20, 22-24, 27, 28, 30-32, 35,
  37-43, 61.
- [NS32580] National Semiconductor, *NS32580 Floating-Point Controller*,
  pp. 7, 8, 20-22.
- [WT3X64] Weitek, WTL3164/WTL3364 product-update slides; research
  survey §57 compares them with the data sheet.
- [WTL3164] Weitek, *3164/3364 64-Bit Floating-Point Data Path Units*,
  November 1989, 208 pages, SHA-256
  `e531992be7bb3a5e0457e614a94f7ec9c8d6192a997f5559a77c4e66e812a4e4`;
  pp. 6, 7, 15-28, 42-45, 47-84, 87, 90-94, 100-102, 105-106, 109-140,
  148, 150, 152-161, 177, 207 and figures 28-29, 58, 66, 71 and
  147-148; research survey §57 maps them.
- [WTL1164] Weitek, *WTL 1164/WTL 1165* preliminary data, undated, 46
  pages, SHA-256
  `924f171c56b73f465148b442dd5f52cb0d86c91897ce772a4cf932d82ab4081f`;
  pp. 40-42 (research survey §57).
- [PARIS60] *Paris Reference Manual*, version 6.0, p. 707, in the
  appended Paris release notes for version 6.1, January 1992.
- [FPALG] `fp-algorithms.text`, 27 July 1987, pp. 81, 83.
- [BOLDO08] S. Boldo, G. Melquiond, "Emulation of a FMA and Correctly
  Rounded Sums: Proved Algorithms Using Rounding to Odd", *IEEE
  Transactions on Computers* 57(4), 2008, pp. 462-471,
  doi:10.1109/TC.2007.70819; §III.C, Theorem 3 (To_Odd_Even_is_Even),
  read in the authors' copy, https://guillaume.melquiond.fr/doc/08-tc.pdf,
  retrieved 2026-10-25, SHA-256
  `6e45a56cfa0d8a36671678a0770bc7d6e515dac8950e3c6fd359a071241e9f22`.
- [FIGUEROA95] S. A. Figueroa, "When Is Double Rounding Innocuous?",
  *ACM SIGNUM Newsletter* 30(3), July 1995, pp. 21-26,
  doi:10.1145/221332.221334; the bound for addition as restated in
  P. Roux, "Innocuous Double Rounding of Basic Arithmetic Operations",
  *Journal of Formalized Reasoning* 7(1), 2014, pp. 131-142, Theorem 20.
- [IEEE754] *IEEE Standard for Binary Floating-Point Arithmetic*,
  ANSI/IEEE Std 754-1985, IEEE, 1985: §4, rounding; §7, exceptions,
  with §7.4 underflow and its two tininess tests; printed p. 5 for §4
  and pp. 10-12 for §7. Read in the copy at
  https://www.ime.unicamp.br/~biloti/download/ieee_754-1985.pdf,
  retrieved 2026-10-26 (UTC), SHA-256
  `07a89cb207f5f8fae92f52a656c659cd531328af5c87c1f7b41f0d86ab115aae`.
- [ARC61] CMSS 6.1 distribution, tape 2, cm-optional; a file named in the
  text by its name alone is the one of that name in the tables of
  research survey §§44, 57 and 62.
- [ARC611] CMSS 6.1.1 distribution, paths relative to `cm-runtime-6104/`:
  `microcode-cm2/paris-ucode.cs`, the 6.1.04 image, and
  `microcode-cm2/paris-ucode.mis`, its symbol file, decoded with
  `research/ucdecode.rb` and counted by
  `research/sprint-fpu/sprint-words.rb` (host measurements §§9, 9.1).
- "manual §n" is [cm2-manual.md](cm2-manual.md), "design §n" is
  [design.md](design.md), "research survey §n" is
  [research-survey.md](research-survey.md), and "host measurements §n"
  is [host-measurements.md](host-measurements.md).

# Timing design

Modeled time is part of the machine state (design §1.2): guests read
clocks, the performance monitor counts time, and whether a FIFO is full
when the front end writes it depends on how fast each side runs. This
document specifies the one cost model that gives every microcycle its
modeled duration, the unit in which the machine counts time and its
exact conversion to the front end's nanoseconds, the front end's
quantum, the FEBI's waiting limits, and the version that identifies all
of it. The key idea is that a microcycle's duration is a pure function
of four values the sequencer itself produces for each microword (its
cycle-length code, its refresh control, its synchronization control and
its new-page signal) and of a small timing state that advances in
closed form, so time never depends on array data, and a stretch of
identical loop periods can be timed without stepping it.

Decisions every reader must know:

- **The machine counts ticks.** A tick is one period of the high-speed
  clock the Nexus sends every sequencer, a quarter of a CM clock period
  (manual §9.1). Machine time is an unsigned 64-bit tick count from the
  machine's creation. The front end counts nanoseconds; conversion
  between the two is exact rational arithmetic in 64-bit integers, and
  every conversion rounds up (section 6.1).
- **A word's timing record times the slot after it.** The board
  registers CLK-CNTL, REF-CNTL and SYNC-CNTL a second time before its
  clock state machine (companion §2.5, §3.8; SEQSCH sheet 20), so the
  four timing values of the word issued in slot k decide the length of
  slot k+1, the slot in which the array executes that word's bundle.
- **The clock state machine sees no opcode.** Its drawn inputs are the
  registered cycle-length, refresh and synchronization codes, the last
  ORed with the Nexus's low-speed clock; the low-speed clock itself;
  RUN, BREAKPOINT and CONTINUE; the trap and new-page signals; and the
  refresh request. Three inputs have no net drawn, and no input carries
  a line of the nanoinstruction or a write enable (SEQSCH sheet 20;
  research survey §27, finding 7). The drawing therefore supports the
  reading that a memory write lasts what its word's CLK-CNTL says, so
  that the cost model needs no array decode, but it does not settle it:
  the state machine's program is not drawn, and the 1991 boards may
  differ from the drawing (manual §22, question 22). The reading is
  labelled (sections 6.3, 16.2).
- **Several sections share one slot.** In a machine of two or four
  sequencers the bundle carries the mask of the sections whose cores
  execute, and the slot is timed from their pending records: the
  longest cycle, an LS edge when any synchronizes, a refresh only when
  all allow it. An unclocked section keeps its pending record. With one
  section the reduction is the identity (section 6.7;
  `design-partitions.md` §6.8).
- **A page fault is the sequencer's NEW PAGE signal.** The new-page PALs
  compare the row lines of the address a word loads into MADDR with the
  lines MADDR holds (SEQSCH sheet 29), so whether a slot is lengthened
  to 8 ticks is a fact of the sequencer's state, carried in the timing
  record (section 5.3; `design-sequencer.md` §6.7).
- **Refresh is a periodic request served at allowed boundaries.** The
  Nexus requests a refresh every 224 ticks; the request waits in a latch
  until a slot whose word allows refresh ends, and an 8-tick refresh
  follows. Both numbers are labelled choices: the cost is the one TMC's
  1991 clock test admits (research survey §33, finding 11), and the
  interval is calibrated to the IMP manual's 3.5% overhead (section
  6.4).
- **Labelled readings are identified by the version, not the registry.**
  Every run rests on the tick table, the refresh rule and the other
  readings of this document from its first slot, so recording them per
  use would record all of them at cycle 0 and make strict mode stop
  every run at once. The cost-model version names them instead, and
  every result that depends on time records the version (design §11.3).
  A version is data: a profile of parameters and rule switches, pinned
  by a digest of the profile and a digest of the model's results on a
  fixed corpus, so a change of rule cannot slip in unnoticed. An
  ordinary version, one numbered below 1000, is frozen once a kept
  recording names it, one that a release writes or one that a dated
  research record cites, and no build drops it. Numbers from 1000 up
  belong to research builds, and cm2's tree never contains one (section
  6.11).
- **Accesses, slots and events are cut by one rule.** An access stamped
  T follows every slot that begins before T's first tick and precedes
  every other; a slot's effects are visible from the first whole
  nanosecond after its start; a FEBI event keeps its exact nanosecond
  stamp and runs before an access at T exactly when it is due by T
  (section 6.6).
- **One function times a slot, and every shortcut is defined by it.**
  The closed-form advance over loop periods that idle skipping uses is
  specified as equal to applying the slot function once per slot, and a
  property test holds it to that (sections 6.5, 11.3).
- **The front end's quantum is 1 ms; its instruction time is not the
  model's.** A running guest yields every 1,000,000 ns of modeled time,
  a labelled choice that no source fixes for a Sun front end (section
  6.8). The time one guest instruction takes belongs to the front-end
  machine, and each recording's header holds it as the front end
  reported it (`design-frontend.md` §§5.3, 5.7). The model computes
  nothing from it, so no version names it.

## 1. Context

### 1.1 The problem

Design §11.3 fixes the shape of the cost model: one deterministic model,
always on, that gives every microcycle a duration from the microword's
cycle-length field, stretched by DRAM page faults and refresh, plus the
front end's quantum, all under a version. It leaves the details to this
document: the unit of time, how ticks become nanoseconds, how long each
code lasts, when a page fault occurs and what it costs, when refreshes
happen, how synchronization with the Nexus clock stretches a cycle, how
the performance monitor's counting rates follow from the timeline, and
what the version covers. Four other documents depend on it:
`design-frontend.md` for the quantum and the reach (§§6.5, 6.6),
`design-febi.md` for the waiting limits and the advance operations
(§7.1), `design-sequencer.md` for the slot function its idle skipping
must reproduce in closed form, and `design-partitions.md` for the slot
that several sections share (§6.8).

The sources are thin. The board's clock state machine is a programmed
part whose program is not on the drawings (SEQSCH sheet 20), so every
tick count rests on TMC's documentation and microcode comments (evidence
map §9). The refresh interval is given only as a share of time (IMP
p. 19). The design keeps each reading labelled and puts all of them
under one version, so a better source changes the model visibly.

### 1.2 Where it sits

```text
   microword w (slot k)                     front end
        |                                       |
   design-sequencer.md: datapath view,      stamps in ns
   NEW PAGE at the MADDR load                   |
        |                                       |
   design-microword.md: formation  -->  timing record of w
        |                                       |
        v                                       v
   +-----------------------------------------------------------+
   | cost model (this document)                                 |
   |   slot function: record of w + timing state -> slot k+1    |
   |   period advance: p records x n periods, closed form       |
   |   conversions: ticks <-> ns; the front end's quantum;      |
   |   FEBI waiting limit and EEPROM busy time; version         |
   +-----------------------------------------------------------+
        |                     |                       |
   machine time (ticks)   performance-monitor     the scheduler's
   in core                events per slot         advance (design-
                          (design-sequencer.md)   sequencer.md §6.12)
```

The sections of design.md this document refines:

- **§1.2, modeled time is machine state:** the tick unit and the timing
  state (sections 5.1, 5.2).
- **§8.3, idle skipping charges skipped cycles exactly:** the period
  advance (section 6.5).
- **§11.1, determinism:** no host time in any rule (invariant T2).
- **§11.2, one timeline:** conversions and the access cut (sections
  6.1, 6.6).
- **§11.3, the cost model and its version:** the slot function, page
  faults, refresh, synchronization, the shared slot, the front end's
  quantum, the version (sections 6.2 to 6.11).
- **§15, D9 and D17:** invariants T1 and T3.

### 1.3 Terms

- **Tick.** One period of the high-speed clock the Nexus supplies to
  every sequencer. Four ticks make one CM clock period (manual §9.1).
- **LS edge.** A rising edge of the low-speed clock, the CM clock. The
  model places LS edges at tick multiples of four.
- **Slot.** The interval of modeled time in which the sequencer executes
  one microword and the array executes the bundle of the word before it.
  Slot k is the slot of the word issued in cycle k (design-array's issue
  numbering, `design-array.md` §1.3).
- **Timing record.** The values of one word that only the cost model
  reads: `clk_cntl`, `ref_cntl`, `sync_cntl` and `new_page`, one record
  per section (`design-microword.md` §5.5, as refined in section 5.3).
- **Pending record.** The timing record of the last word a section's
  core issued; it times that section's next slot. The model keeps the
  timing codes nowhere else, so D-bus source 4 reads them from it
  (`design-sequencer.md` §5.1).
- **Clocked mask.** The bundle's `clocked` member: bit s is set when
  section s's core executes in the slot. Only the clocked sections'
  pending records time the slot (section 6.7; `design-partitions.md`
  §5.5).
- **Refresh request.** A pulse from the Nexus that asks the sequencer to
  let the DRAMs refresh (companion §3.8; SEQSCH sheet 20).
- **Period.** A sequence of p consecutive slots that a loop repeats with
  the same timing records (`design-sequencer.md` §6.9).
- **Cost-model version.** A small integer and a name that identify every
  parameter and rule of this document.

### 1.4 What it builds on

- The configuration's `clock-hz` key, validated by the configuration
  parser (`include/cm2/config.h`, `cm2_config_t.clock_hz`; design §9.4).
- The tick count of each CLK-CNTL code, from the field table's `ticks=`
  attributes, emitted by the microword generator as
  `microword_clk_cntl_ticks[16]` (`research/microword-fields.txt`
  CLK-CNTL; `design-microword.md` §5.3).
- The timing record that formation fills for each section
  (`design-microword.md` §5.5, §6.5).
- The front-end contract's types: stamps and completions in nanoseconds
  (`design-frontend.md` §5.1), and the quantum in the stream header and
  in HELLO (`design-frontend.md` §§5.3, 6.6).
- The FEBI's requirements of this document (`design-febi.md` §7.1).

### 1.5 Scope

In scope: the time unit and conversions; the slot function (cycle
length, page faults, synchronization, refresh), and its reduction over
the sections a shared slot clocks; the per-slot events the performance
monitor counts; the closed-form period advance; the access cut,
visibility and the order of FEBI events; the front end's quantum; the
FEBI's HBUS waiting limit and EEPROM busy time; clock-select requests;
the version.

Out of scope, with their owners: computing NEW PAGE and the performance
monitor's register (`design-sequencer.md`); the scheduler's advance loop
and idle skipping (`design-sequencer.md` §6.9, §6.12); which sections a
slot clocks, and why several sections share one slot
(`design-partitions.md` §5.5, §6.8); router timing, which no source
gives, so that the router adds no cost (`design-router.md`); the
FEBI's use of its limits (`design-febi.md` §6); the front end's master
bus timer, a property of the 600MP (`design-frontend.md` §5.2); the
front end's instruction time, a property of the front-end machine
(`design-frontend.md` §5.7).

## 2. Requirements

### 2.1 Functional

- **F1.** Represent machine time as a tick count and convert it exactly
  to and from the front end's nanoseconds, rounding up
  (`design-febi.md` §7.1).
- **F2.** Give each slot a length from the pending records' CLK-CNTL
  codes.
- **F3.** Lengthen a slot whose word signalled NEW PAGE to at least 8
  ticks.
- **F4.** End a slot whose word set SYNC-CNTL on an LS edge.
- **F5.** Serve refresh requests after slots whose words allow refresh,
  at a fixed cost, from a fixed request schedule.
- **F6.** Time a slot from the pending records of the sections it
  clocks, and keep each unclocked section's pending record for that
  section's next executed slot (section 6.7).
- **F7.** Report per slot the events the performance monitor counts:
  the slot, the LS edges, refreshes and page faults.
- **F8.** Advance over n repetitions of a period of p records with a
  result equal to applying the slot function n·p times, in O(p · (r + 1))
  time for the r refresh requests that fall in them, and in O(p) time,
  whatever n is, when no slot of the period allows refresh.
- **F9.** Order front-end accesses against slots and FEBI events by one
  rule: the access cut, visibility from the first whole nanosecond after
  a slot's start, and events at their exact stamps (`design-febi.md`
  §6.1).
- **F10.** Supply the front end's quantum.
- **F11.** Supply the FEBI's HBUS waiting limit for each code and mode,
  and its EEPROM busy time (`design-febi.md` §7.1).
- **F12.** Accept a Nexus clock-select request only when it names the
  configured clock.
- **F13.** Identify every parameter and rule by a cost-model version,
  which every time-dependent result records.

### 2.2 Non-functional

- **N1. Exactness.** The slot function, the period advance and the
  conversions use integer arithmetic only, and every addition and
  multiplication is checked against overflow (design §1.2).
- **N2. Determinism.** No host clock, thread or address enters a rule
  (design §11.1).
- **N3. Cost.** The slot function at most 5 ns per slot on the primary
  host; the period advance at most 20 ns per refresh request it passes
  plus 50 ns (budgets, section 12).
- **N4. Portability.** C17 with 64-bit unsigned arithmetic, no
  `__int128`, no floating point (section 13).
- **N5. Labels.** Every reading that no source settles is labelled in
  this document with its evidence and covered by the version.

### 2.3 Non-goals

- Calibrating the model against the published costs of manual §9.3,
  which is a revision of this document under another version
  (section 6.11; `docs/plan.md`).
- Router timing beyond the clock codes of ROUTE's microwords: no source
  gives petit-cycle lengths or delivery times, and router timing claims
  are withheld until one does (`design-router.md`).
- Timing of the I/O system beyond its words' own clock fields: no I/O
  action stalls a word, and the framebuffer's vertical-sync raster
  counts its section's bundles, not ticks (`design-framebuffer.md`
  §§6.10, 15.3).
- The front end's own timing beyond its quantum: its instruction time,
  QEMU's virtual clock, the 600MP's holds and its master timer belong to
  `design-frontend.md` (§§5.2, 5.7, 6.3, 6.6).
- Electrical timing: setup and hold, the global line's rise time, the
  FIFO chips' flag latencies (design §1.4).

## 3. Design overview

### 3.1 The core idea

The clock state machine on the sequencer board decides each cycle's
length from a handful of registered inputs (SEQSCH sheet 20). The cost
model is a transcription of that structure: a pure slot function whose
inputs are exactly the timing values the sequencer forms for each word
and the timing state, and whose output is the slot's start and length
and the events it contains. Because the inputs exclude array data, time
is a function of the bundle sequence and sequencer state alone (design
D17), and run-ahead cannot change it.

The timing state is small: the start of the next slot, each section's
pending record and whether a refresh request waits. Everything else
about time is derived: requests arrive at the multiples of the refresh
interval, so the next one follows from the start; the performance
monitor's real-time count is the number of LS edges between two tick
counts; and a front-end nanosecond is a rational multiple of a tick.
That smallness
is what makes a closed form possible. While a loop repeats a period of
identical timing records, the only things that vary from period to
period are the start time's phase against the LS edges and the refresh
schedule, and both advance by arithmetic.

### 3.2 Diagram

```text
  pending records of the clocked     timing state
  sections (their last words)
  clk  ref  sync  new_page           next_start       refresh_pending
    \    |    |      /                    |                  |
     v   v    v     v                     v                  v
   +------------------------------------------------------------------+
   | slot(k, mask), over the sections s in mask:                      |
   |   len  = max of ticks(clk_s), each raised to 8 where new_page_s  |
   |   end  = next_start + len; if any sync_s: next LS edge >= end    |
   |   pend = refresh_pending or a request in (next_start, end]       |
   |   if every ref_s allows and pend: end += 4; served               |
   |   events: 1 slot, LS edges in (start, end], refreshes, faults    |
   |   next_start = end; pending_s = record of word k for s in mask   |
   +------------------------------------------------------------------+
```

### 3.3 Data flow

1. The sequencer executes word k in slot k. Before it commits, it
   computes the word's datapath view, NEW PAGE among it
   (`design-sequencer.md` §6.7), and formation fills the word's timing
   record (`design-microword.md` §6.5).
2. The scheduler calls the slot function once for slot k, with the
   bundle's clocked mask and the executing words' records. The function
   times slot k from the clocked sections' pending records, those of the
   words their cores issued last, and stores the records of slot k's
   words as those sections' pending records.
3. The slot's events go to the performance monitors of the cores that
   execute: before the slot commits, `seq_pm_advance()` counts them in
   each core's committed mode into the core's delta, unless the word
   loaded or cleared the count (`design-sequencer.md` §6.1, §6.2).
4. The scheduler compares the next slot's start with the first tick of
   the front end's target and stops when the next slot would begin at
   or after it (section 6.6).
5. When the sequencer finds a loop it can skip, it hands the mask, the
   period's records and the number of periods to the period advance,
   which returns the timing state after them and their events (section
   6.5).

### 3.4 Where the pieces live

```text
include/cm2/
  timing.h          the tick unit, the conversions, the version, the
                    front-end parameters (sections 5.1, 7.1)
src/core/
  timing.c          the profile table, the slot function, the period
                    advance, conversions, waiting limits
  timing_impl.h     the profile, the slot results and the internal
                    interface (sections 5, 7.2)
  timing.schema     the timing state's schema (section 5.2;
                    design-state-schema.md 5.6)
  timing_state_types_gen.h, timing_state_gen.h, timing_state_gen.c
                    generated from it: the timing state, its saved
                    form, checks and comparison
tests/
  test_timing.c     unit, property and pinned tests (section 11)
tools/cm2-bench.c   the timing workloads of section 12
```

## 4. Invariants

**T1. Time only advances.**
- *Statement.* `next_start` never decreases; every slot has length at
  least 4 ticks; the period advance never returns an earlier state.
- *Why it holds.* Every term added is a positive constant or a rounding
  up; the code has no subtraction from `next_start`.
- *What would violate it.* A rounding down to an LS edge, or an overflow
  that wraps.
- *How it is checked.* Every addition to a tick count goes through one
  checked helper. The slot function and the period advance return no
  status, so an overflow stops through `cm2_fatal()`, naming the
  operation and its operands. No input reaches it: every tick count a
  run holds or computes lies within the tick bound, a period and a slot
  past the max tick, below 2^58 at 7 MHz (section 5.1), and restore
  refuses a later start (section 5.2). The property tests assert
  monotonicity over random records.

**T2. No host time.**
- *Statement.* No rule reads a host clock, sleeps or depends on a thread
  schedule.
- *Why it holds.* The functions take their inputs as arguments; the
  file imports no clock symbol, which the build's import allowlist
  enforces for all of libcm2 (design §11.1).
- *What would violate it.* A clock call in `timing.c`.
- *How it is checked.* The import check.

**T3. Time depends only on timing records and timing state.**
- *Statement.* The slot function's result is a function of the clocked
  mask, the pending records, the timing state and the profile.
- *Why it holds.* Its signature takes nothing else: no array view, no
  decoded cycle, no sense output.
- *What would violate it.* A cost that reads array data, which design
  D17 requires to be reported as a sense output instead.
- *How it is checked.* By the signature; review rejects a new argument.

**T4. The period advance equals stepping.**
- *Statement.* For every timing state s, clocked mask m, period of
  records P, count n and limit, `period_advance(s, m, P, n, limit)`
  applies some number n' of periods, the largest n' ≤ n whose every slot
  begins before the limit and before the max tick (section 5.1), and
  returns the state and the summed events that applying `slot()` with
  the mask m n'·|P| times returns.
- *Why it holds.* Section 6.5 derives it. No refresh can be served
  between two refresh requests, nor while a request waits in a period
  no slot of which allows refresh, so in both stretches the slots'
  lengths depend only on their records and on the start's phase modulo
  4, and the advance jumps over them by arithmetic. Every other period
  it steps with the slot function itself, so every request is served
  at the boundary stepping serves it at. A jump while no request waits
  covers only periods that end strictly before the next request,
  because a slot that ends exactly at a request sees it (section 6.2,
  step 3).
- *What would violate it.* A period advance that served a request at a
  different boundary than the slot function would, a jump over a period
  that ends exactly at a request while none waits, a jump with a
  request waiting over a period that could serve it, or one that
  ignored the phase.
- *How it is checked.* A property test over random periods, phases,
  refresh states and counts compares the two, with the cases of a
  period that ends exactly at a request and of periods that forbid
  refresh in every slot, with and without a request waiting, pinned
  (section 11.3); it is part of the idle-skipping pair (design §12.1).

**T5. Nothing is visible early.**
- *Statement.* A machine boundary converted to nanoseconds rounds up; a
  nanosecond stamp converted to its first tick rounds up; a slot's
  effects are visible from the smallest whole nanosecond strictly after
  its start; a FEBI event runs before an access exactly when its stamp
  is at or before the access's. So no completion returned to the front
  end precedes the boundary it reports, no slot that begins at or after
  a stamp runs before the access, no access at or before a slot's start
  sees its effects, and no event later than a stamp is seen at it.
- *Why it holds.* Section 6.1 defines exactly three conversions, each
  rounding up, and nothing else converts; events keep their nanosecond
  stamps and are compared in nanoseconds (section 6.6).
- *What would violate it.* A floor conversion of a completion, a
  visibility stamp equal to an integral start, or an event drained up to
  a slot's end.
- *How it is checked.* Unit tests at exact multiples, one tick before
  and after, at integral and nonintegral slot starts, with an event
  later than a stamp within its first tick, and at the overflow edges.

**T6. The version names the model.**
- *Statement.* An ordinary version, one numbered below 1000, is frozen
  once a kept recording names it, one that a release writes or one that
  a dated research record cites. From then on any change that could
  change a result computed under it, to its rules, its switches, its
  tick table, a parameter a result depends on or a result itself, is a
  new version, and no build drops the frozen one. Before that, such a
  change re-pins the version in place, its pinned digests with it. Two
  changes re-pin even a frozen version, because neither changes what it
  specifies: a fix that brings the implementation back to this document
  re-pins the behavioural digest, and removing a profile member that
  decides no result re-pins the profile digest while the behavioural
  digest stays. A research version, one numbered from 1000 up, is never
  in cm2's tree; only the research build that its dated record names
  reproduces it (section 6.11).
- *Why it holds.* Every version is a profile of parameters and rule
  switches (section 6.11), and two digests are pinned beside each
  version number: SHA-256 of the serialized profile, the CLK-CNTL tick
  table included, and SHA-256 of the model's results on a fixed corpus,
  the slot function's and the period advance's outputs and the
  conversions' over states, records and stamps a seeded generator makes.
  A changed parameter changes the first; a changed rule changes the
  second, even when no parameter moved.
- *What would violate it.* Editing a parameter or a rule and the pinned
  digests together without changing the number once the version is
  frozen; re-pinning a frozen version's digest for a change that is
  neither a fix nor the removal of a member that decides nothing;
  dropping a frozen version from the build; or a research version, or a
  version with no pinned digests, in the version table. Review catches
  the first three, because section 9's table states each version's
  parameters and digests and marks the frozen ones; the tests catch the
  last two.
- *How it is checked.* `test_timing_profile_digest` and
  `test_timing_behavior_digest` walk the version table itself
  (`cm2_timing_profile_at()`, section 7.2) and fail for an entry
  without pinned digests, as for pinned digests without an entry; the
  profile test fails for an entry numbered 1000 or more (section 11.2).

## 5. Data model

### 5.1 Time

```c
/* Machine time: ticks of the high-speed clock since the machine's creation. */
#define CM2_TICKS_PER_LS_PERIOD	4u	/* manual 9.1 */

/* The latest time the front end names (design-frontend.md 5.2). */
#define CM2_TIME_MAX_NS		((UINT64_C(1) << 63) - 1)
```

Machine time is `uint64_t` everywhere it crosses an interface, named
with a `_tick` or `_ticks` suffix, as front-end time is `uint64_t` with
`_ns`. The clock is a `uint32_t` count of Hz, `clock_hz`, as the
configuration gives it (`cm2_config_t.clock_hz`), and a version lists
the clocks it supports as such counts (section 6.9); no other type
describes a clock. A tick lasts 250,000,000 / `clock_hz` nanoseconds,
35.714... ns at 7 MHz.

Machine time ends where the front end's does. Every time the front end
sends or receives is at most `CM2_TIME_MAX_NS`, 2^63 − 1 ns, about 292
years (`design-frontend.md` §5.2), and the **max tick** at a clock F is
the first tick of that stamp:

```text
max tick = ceil((2^63 - 1) * F / 250,000,000)
         = 258,254,417,031,933,723 at 7 MHz, below 2^58
```

**The tick bound.** No tick a run holds or computes passes the max tick
by more than a period and a slot: 32 · 25 + 25 = 825 ticks in version 1,
since a period has at most 32 slots (`CM2_ARRAY_PERIOD_MAX`,
`design-array.md` §7.1) and a slot lasts at most 25 ticks (section 6.2).
A tick the state holds, the next slot's start, passes the max tick by at
most a slot, because the scheduler runs only slots that begin before a
stamp's first tick (section 6.6) and restore refuses a later start
(section 5.2). The period advance computes ticks at most a period past
such a tick, its starting state's or the end of a period it applies,
whose last slot begins before the max tick; the next refresh request, by
which it bounds a jump, lies at most I = 224 ticks past its start
(section 6.5). So a tick count cannot wrap; the checked helpers stop the
process on an overflow, which only a bug can reach, rather than wrap
silently (invariant T1). Every clock a version supports is below
500 MHz, where the max tick and the tick bound past it fit 64 bits.

### 5.2 The timing state

```c
/*
 * The cost model's state: everything time depends on besides the timing
 * records. Canonical machine state, generated from src/core/timing.schema
 * (below) with its members in saved-form order: snapshots hold the
 * saved form cm2_timing_save() writes, and cm2_timing_restore() parses
 * it and checks every member.
 */
typedef struct cm2_timing_state {
	uint64_t		next_start_tick;	/* next slot's start */
	cm2_timing_record_t	pending[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		sections;		/* 1, 2 or 4 in use */
	bool			refresh_pending;	/* a request waits */
} cm2_timing_state_t;
```

The members a slot reads, `next_start_tick` and the pending records,
come first. An order with the pending records after `sections`, which
puts them at byte 13 of the struct rather than byte 8, measured slower
on the front end's idle workload, so the schema keeps this order, and
the saved form follows it.

- `pending[s]` is the timing record of the last word section s's core
  issued; it times the next slot that clocks section s. It is the
  model's one copy of a word's CLK-CNTL, REF-CNTL and SYNC-CNTL after
  the word's slot, which D-bus source 4 reads (`design-sequencer.md`
  §5.1), so no second copy can disagree with it. After construction
  every record is the reset word's (code 0, refresh allowed, no
  synchronization, no new page), and a sequencer reset makes the
  records of the reset cores' sections the reset word's again
  (`design-sequencer.md` §6.5).
- `refresh_pending` says a request has arrived and not been served.
- The next request is not stored. Requests arrive at the multiples of
  the refresh interval I (section 6.4), and every one up to
  `next_start_tick` has been taken into `refresh_pending` or served, so
  the next is (`next_start_tick` div I + 1) · I, and a request arrives
  in an interval (a, b] exactly when a div I ≠ b div I.
- The records of sections at or beyond `sections` are the reset word's:
  init sets them, and no function changes them, since no slot clocks
  such a section and a reset mask cannot name one.

The state is declared once, in its state schema file
(`design-state-schema.md` §5.6), whose context `cm2_timing_context_t`
holds the profile and the clock. The section count is the state's own
parameter field, which restore holds to the machine's. The timing
record's `power_up` reset is the reset word's record, all zero, which
construction and `cm2_timing_reset_pending()` apply, so the record has
one definition. The types header includes `cm2/bundle.h`, which gives
the record, generated into `cm2/bundle_gen.h`, and
`CM2_ARRAY_MAX_SECTIONS`:

```text
# SPDX-License-Identifier: BSD-2-Clause
# The cost model's state, in saved-form order.
output src/core/timing_state_types_gen.h src/core/timing_state_gen.h src/core/timing_state_gen.c
include cm2/bundle.h
uses core/timing_impl.h
context cm2_timing_context_t

owner cm2_timing_record struct=declared
	means A word's timing codes, as microword-gen writes them.
reset power_up
field clk_cntl u4 ctype=uint8_t role=canonical check reset.power_up=0
field ref_cntl bool role=canonical reset.power_up=0
field sync_cntl bool role=canonical reset.power_up=0
field new_page bool role=canonical reset.power_up=0

owner cm2_timing_state hooks=relations restore
	means When the next slot starts, each section's pending record, the
	means sections in use, and whether a refresh request waits.
reset power_up
field next_start_tick u64 role=canonical reset.power_up=0
	means the next slot's start, in ticks
field pending owner:cm2_timing_record count=CM2_ARRAY_MAX_SECTIONS role=canonical reset.power_up=nested
	means the record of the last word each section's core issued
field sections u8 ctype=uint32_t role=parameter
	means the sections in use: 1, 2 or 4
field refresh_pending bool role=canonical reset.power_up=0
	means a refresh request waits
```

The state holds no host value and no pointer. A snapshot holds it in its
**saved form**, the encoding of its fields in schema order
(`design-state-schema.md` §5.3), `CM2_TIMING_STATE_BYTES` (26) bytes,
the length state-gen derives from the schema, which `cm2_timing_save()`
writes through the generated `cm2_timing_state_encode()` and restore
alone reads:

| Bytes | Content |
|---|---|
| 0-7 | `next_start_tick`, least significant byte first |
| 8-23 | `pending[0]` to `pending[3]`, four bytes each: `clk_cntl`, then `ref_cntl`, `sync_cntl` and `new_page`, each 0 or 1 |
| 24 | `sections` |
| 25 | `refresh_pending`, 0 or 1 |

Restore, the generated `cm2_timing_state_restore()`
(`design-state-schema.md` §6.3), parses the bytes into a local copy,
checking each member as it reads it and then the relations between
members, and only then assigns it to the machine's, so a refusal changes
nothing. It reads each flag as a byte and refuses one other than 0 or 1
before it forms the `bool`, so no `bool` is ever formed from untrusted
bytes: storing any other byte into a `bool` is undefined behavior, which
no check after the store could catch. The sequencer's registers follow
the same rule (`design-sequencer.md` §5.9). Restore refuses, naming the
member and leaving the state as it was, each of these saved forms, none
of which `cm2_timing_save()` writes for a state a run reaches:

- a length other than the saved form's;
- a flag byte other than 0 or 1;
- a section count other than the machine's, a copy of the configuration,
  which is a mismatch (design D10) and fails with `CM2_ERR_MISMATCH`
  whatever else in the form is wrong, records of sections the machine
  lacks included, since the parse's parameter preflight
  (`design-state-schema.md` §6.2) compares the count before any element
  is checked;
- a `next_start_tick` beyond the max tick at the machine's clock plus
  the version's longest slot, 25 ticks in version 1 (sections 5.1,
  6.2). No run leaves a later start, since it runs only slots that
  begin before a stamp's first tick, and the bound keeps every tick a
  restored run holds or computes within the tick bound (section 5.1);
- a pending record whose CLK-CNTL code is above 15 or undefined, since
  a word with an undefined code never executes (section 6.3) and so
  never becomes pending;
- a pending record of a section at or beyond `sections` that is not the
  reset word's;
- a request waiting while `next_start_tick` is below I: requests arrive
  at the multiples of I after tick 0, the first at tick I (section 6.4),
  so none can have arrived before it.

The check of a CLK-CNTL code is the record field's check hook, whose
refusal names the code. The other three rules are the state's relation
hook (`design-state-schema.md` §5.4), which runs after the whole form is
read. The reset word beyond `sections` and the waiting request compare
fields, and `sections` follows the records in the form. The bound on
the start depends on the clock, and the relation hook's refusal can
state the bound, which a check hook's fixed reason cannot. Each refusal
names the values it compared. Every check thus states a
property that the saved form of every run's state has. A state that
passes keeps every invariant the functions rely on, so the slot function
and the period advance never fail on it, nor do the conversions on a
tick a run from it reaches (section 7.2).

### 5.3 The timing record

`design-microword.md` §5.5 generates `cm2_timing_record_t` from the
field table's `timing` members. This document needs four of them:

```c
typedef struct cm2_timing_record {
	uint8_t		clk_cntl;	/* CLK-CNTL: the next slot's length */
	bool		ref_cntl;	/* REF-CNTL: no refresh may follow it */
	bool		sync_cntl;	/* SYNC-CNTL: end it on an LS edge */
	bool		new_page;	/* its MADDR load opens a row */
} cm2_timing_record_t;
```

The record carries NEW PAGE, not the page mode. NEW PAGE is the
registered output of the new-page PALs on the sequencer board, which
combine the comparison of the row lines
with the page mode (SEQSCH sheet 29). The sequencer computes it where it
loads MADDR, with the page mode it applies there, and the record carries
the result (`design-sequencer.md` §6.7). The page mode then has one
reader, the sequencer, and the inference about which page mode applies
to a word's own load, `page-mode-same-word`, is marked by the sequencer
where it decides NEW PAGE and recorded by the array with the bundle,
like the sequencer's other marks (`design-sequencer.md` §6.13). The
field table declares it as `member timing new_page 1 view`
(`design-microword.md` §5.2).

The division of the page-fault rule follows the division of the work.
Which words fault is a fact of the sequencer's lines and page mode,
computed by the sequencer under its registry entry `seq-new-page-rows`,
and outside the cost-model version. How long a faulting slot lasts is
this document's rule, part of the version (sections 6.3, 6.11).

### 5.4 The profile

```c
/*
 * Every parameter of one cost-model version. One static const instance
 * per version; a machine holds a pointer to the instance it was created
 * with.
 */
typedef struct cm2_timing_profile {
	uint32_t	version;		/* the cost-model version */
	const char	*name;			/* "cm2-cost-1" */
	uint8_t		clk_ticks[16];		/* per CLK-CNTL; 0: undefined */
	uint8_t		page_fault_ticks;	/* 8 */
	uint8_t		refresh_ticks;		/* 8 */
	uint32_t	refresh_interval_ticks;	/* 224 */
	uint64_t	fe_quantum_ns;		/* 1,000,000 */
	uint64_t	hbus_limit_step_ns;	/* 12,800 */
	uint64_t	eeprom_write_ns;	/* 1,000,000 */
} cm2_timing_profile_t;
```

`clk_ticks` is a literal table in the profile, since C cannot
initialize a static array from an extern one. A test holds the newest
version's table equal, entry by entry, to the generated
`microword_clk_cntl_ticks[]` (section 11.2), so the field table remains
the one description of the tick counts a fresh machine runs by
(`design-microword.md` invariant I1): a change there fails that test
until a profile follows it, and since version 1 is frozen, that profile
is a new version's (invariant T6). A frozen version keeps the table it
was frozen with, which its profile digest pins (section 6.11). The
clock is not in the profile: it comes from the configuration, and
section 6.9 lists the clocks a version supports.

The profile holds no front-end instruction time. The model computes
nothing from the time a guest instruction takes; the front-end machine
gives it, and each recording's header holds it (section 6.8).

### 5.5 Slot results

```c
/* What one slot, or a run of periods, contained. */
typedef struct cm2_timing_events {
	uint64_t	slots;		/* microcycles */
	uint64_t	ls_edges;	/* LS edges crossed, in refreshes too */
	uint64_t	refreshes;	/* refresh cycles served */
	uint64_t	page_faults[CM2_ARRAY_MAX_SECTIONS];
} cm2_timing_events_t;

/* The slot the sequencer just issued a word into. */
typedef struct cm2_timing_slot {
	uint64_t		start_tick;	/* when the slot began */
	uint64_t		end_tick;	/* when the next slot begins */
	cm2_timing_events_t	events;
} cm2_timing_slot_t;
```

`ls_edges` counts the LS edges e with `start_tick < e <= end_tick`, the
edges that fall during the slot and its refresh, if any. Over a run of
slots the counts add, because the intervals are disjoint and adjacent.

## 6. Algorithms and behavior

### 6.1 Units and conversions

The tick rate is four times the configured CM clock (manual §9.1: five
TMC sources agree on 4 high-speed ticks per CM clock period; the board
has no divider between the two clocks, SEQSCH sheet 20). With
F = `clock_hz`, one tick is 250,000,000 / F ns. Three conversions
exist, and nothing else converts:

- **Completion of a boundary.** `cm2_time_ns_ceil(t)`: the smallest
  nanosecond count not earlier than tick t, ceil(t · 250,000,000 / F).
  Completions and event times returned to the front end use it, so the
  front end's next stamp cannot fall before a boundary the machine
  reached (`design-frontend.md` §6.6).
- **First tick of a stamp.** `cm2_time_tick_ceil(ns)`: the first tick not
  earlier than ns, ceil(ns · F / 250,000,000). Advancing to a stamp runs
  the slots that begin before this tick (section 6.6).
- **First nanosecond after a tick.** `cm2_time_ns_after(t)`: the
  smallest nanosecond count strictly later than tick t. It is
  `cm2_time_ns_ceil(t)`, plus one when tick t falls on a whole
  nanosecond. A slot's effects are visible from it (section 6.6).

Each conversion splits its argument by quotient and remainder, so no
intermediate exceeds 64 bits. For a tick t, with q = t div F and
r = t mod F, the nanosecond count is
q · 250,000,000 + ceil(r · 250,000,000 / F), and tick t falls on a
whole nanosecond exactly when r · 250,000,000 is a multiple of F, the
remainder the ceiling already computes, so `cm2_time_ns_after()` needs
no other division. For a stamp ns, with q = ns div 250,000,000 and
r = ns mod 250,000,000, the first tick is
q · F + ceil(r · F / 250,000,000). Each remainder product is below
2^32 · 2^28 = 2^60 for any clock a `uint32_t` holds; the product of
the quotient, the final sum and the increment of `cm2_time_ns_after()`
are checked.

**Range.** Every conversion refuses a clock of 0 Hz with
`CM2_ERR_INVALID`. `cm2_time_tick_ceil()` refuses a stamp above
2^63 − 1 ns with `CM2_ERR_INVALID` at every clock, so no first tick
passes the max tick (section 5.1). Every tick a run reaches lies within
the tick bound of section 5.1, which the scheduler's cut, the period
advance's implicit limit (section 6.5) and restore's check (section
5.2) keep. Such a tick converts to less than 2^63 + 13,000 ns at 7 MHz,
so `cm2_time_ns_ceil()` and `cm2_time_ns_after()` never fail on a tick
a run reaches. Their check, which fails with `CM2_ERR_INTERNAL`
beyond 2^64 − 1 ns, past tick 516,508,834,063,867,445 at 7 MHz, guards
against a bug. At a clock of 500 MHz or more, which no version supports
and only a direct caller of the conversions can name, the check on the
result of `cm2_time_tick_ceil()` refuses a tick above 2^64 − 1 with
`CM2_ERR_INVALID` (arithmetic checked by computation).

Slots are cut in ticks: a stamp, a deadline or a limit is compared with
a slot's start through its first tick. FEBI events are ordered in
nanoseconds: an event runs before an access when its stamp is at or
before the access's, and before a slot when its first tick is at or
before the slot's start, which is the same as comparing its stamp with
the start exactly, since the start is a whole tick (section 6.6). No
other comparison mixes the units.

The machine's tick 0 is the front end's time 0. A machine is created
halted at tick 0; the front end's first `fe_begin()` names a start time,
and the halted machine advances to it in constant time (section 6.6).

*Worked example,* at 7 MHz: tick 7 is exactly 250 ns. Tick 1 completes
at ceil(35.71) = 36 ns. A stamp of 36 ns has first tick
ceil(36 · 7,000,000 / 250,000,000) = ceil(1.008) = 2, so the slot that
begins at tick 1 runs before an access stamped 36 ns, and the one that
begins at tick 2 runs after it. The slot that begins at tick 1 is
visible from `cm2_time_ns_after(1)` = 36 ns; the one that begins at tick
7 follows an access at 250 ns and is visible from 251 ns.

### 6.2 The slot function

`cm2_timing_slot()` is called once for every slot, with the bundle's
clocked mask m and the timing records of the words the slot issues. It
times the slot from the pending records of the sections in m, then
stores the issued words' records as those sections' pending records:

1. **Length.** For each section s in m, `len_s =
   clk_ticks[pending[s].clk_cntl]`, raised to `page_fault_ticks` when
   `pending[s].new_page` is set; `len` is the largest `len_s`.
2. **End.** `end = next_start + len`. When the pending record of any
   section in m sets `sync_cntl`, `end` rises to the next LS edge at or
   after it, the next multiple of 4.
3. **Requests.** A request in (`next_start`, `end`], a multiple of I in
   that interval (section 5.2), makes `refresh_pending` true, so several
   requests that arrive while refresh is forbidden merge into one
   waiting request (section 6.4).
4. **Refresh.** When the pending record of every section in m allows
   refresh (`ref_cntl` clear) and `refresh_pending` is true, a refresh of
   `refresh_ticks` follows: `end` grows by it, `refresh_pending` clears
   and `events.refreshes` is 1. A request during the refresh, between
   the old `end` and the new one, makes `refresh_pending` true again, to
   be served after a later slot.
5. **Events.** One slot; `ls_edges` = floor(end / 4) − floor(start / 4);
   `page_faults[s]` = 1 for each section s in m whose pending record set
   `new_page`, and 0 for every other section.
6. **Commit.** `next_start = end`; for each section s in m,
   `pending[s]` becomes the record of the word section s's core issued
   in this slot. The pending record of a section outside m stays, and
   times the next slot that clocks that section.

With one section, m is 1 in every slot and each step reads one record.
The function reads nothing but its arguments and the profile and
allocates nothing. A slot's length is between 4 and 14 ticks, plus at
most 3 for synchronization and 8 for refresh, 25 in all. A mask that is
zero or names a section beyond `sections` is a bug in the caller and
stops through `cm2_fatal()`; the scheduler forms the mask from the cores
that execute, at least one (`design-partitions.md` §5.5).

**Why a word's record times the next slot.** The pipeline register
latches CLK-CNTL, REF-CNTL and SYNC-CNTL, and a second F374 latches them
again before the clock state machine, so the machine acts on a word's
codes one microcode clock later (companion §2.5, §3.8; SEQSCH sheets
20, 27). The new-page signal is registered by NEWPG C at the same edge
(SEQSCH sheet 29). The slot the codes time is the one in which the
word's nanoinstruction runs on the array, which a 1991 timing patch
describes in the same terms (companion §3.8, ARC611
`patch/paris/f6104/ucode-timing-patch.lisp`). A section whose core runs
no slot clocks nothing, so its last word's codes wait for its next slot
(section 6.7).

### 6.3 Cycle lengths, page faults and synchronization

**Tick counts.** Each CLK-CNTL code's count is the documentation's
table: code 0 4 ticks, 4 6, 5 5, 7 7, 8 8, 10 12, 12 10, 13 9, 14 14,
15 11, and codes 1, 2, 3, 6, 9 and 11 undefined (companion §3.8;
rev-4-uwdefs). The evidence map rates the table Conflicting: the field's
own documentation string promises nine lengths, and IMP p. 19 gives 4 to
13 ticks (evidence map §9). The FPLS program that decides the counts is
not drawn (SEQSCH sheet 20). The model takes the table, labelled. A word
with an undefined code is undefined and never executes
(`design-microword.md` §6.3), so the slot function never meets one.

**Memory writes.** IMP p. 19 says a write takes 8 ticks, the assembler's
rule gives a STORE 7, and a graphics microcode comment counts 8 (manual
§9.2). The clock state machine is U334, an 82S105B on sheet 20, clocked
by the Nexus's high-speed clock. Its drawn inputs are the four CLK-CNTL
bits, REF-CNTL and SYNC-CNTL, registered a second time by U378, the last
ORed with the Nexus's low-speed clock by U294; the low-speed clock
itself, NEX LSCLK H, on I0; RUN, BREAKPOINT and CONTINUE; COMP TRAP and
XNEW PAGE; and the refresh request, synchronized by two flip-flops.
Inputs I2, I5 and I6 have no net drawn. No input carries a line of the
nanoinstruction, a write enable, or a cube or I/O control (SEQSCH sheet
20; research survey §27, finding 7, whose record
`historical/notes/seq-image-counts-2026-10-23.md` tables the pins).
*Labelled reading:* a write cannot lengthen a cycle by itself; it lasts
what its word's CLK-CNTL says, 7 ticks for the assembler's STOREs. The
drawing supports the reading but does not settle it: it holds if the
undrawn inputs are unused and the 1991 boards match the drawing here
(manual §22, question 22), and the program that decides what U334 does
with its inputs is not drawn. Design §11.3's inference about write
length rests on this reading; the tick count itself is uncertain, as
above.

**Page faults.** A slot whose word's MADDR load signalled NEW PAGE lasts
at least 8 ticks: "reading CM memory on a different DRAM page ... 8
ticks" (IMP p. 19; manual §5.4). *Labelled reading:* the stretch is a
maximum, not an addition, so a 4-tick word becomes 8 ticks and a 14-tick
word stays 14. That is the reading under which manual §9.1's estimate of
23 ticks per bit-serial add bit on two pages holds, and the IMP sentence
gives a total, not an increment. NEW PAGE is computed by the sequencer
(`design-sequencer.md` §6.7), so which words fault is a fact of the
sequencer's MADDR lines and page mode, never of array data. SPRINT's
per-node indirect accesses drive the DRAM pins without the sequencer's
comparison, which is why the 1991 indirect-addressing microcode follows
each run of them with an explicit 8-tick cycle "forcing a full ras/cas
cycle" (manual §5.3, ARC61 tape 2 `cmis/uc/f6101/mi-ia.lisp`); in the
model such a run costs what its words' codes say, and design §11.3's
inference that indirect accesses leave no row open holds by construction.

**Synchronization.** SYNC-CNTL "forces synchronization with the Nexus
clock" (rev-4-uwdefs, SYNC CNTL). On the board U294 ORs the registered
bit with the Nexus's low-speed clock, and the low-speed clock also
reaches the clock state machine directly on I0 (SEQSCH sheet 20;
research survey §27, finding 7); how the program combines the two is
not drawn. *Labelled reading:* a slot whose word set SYNC-CNTL ends on
the first LS edge at or after its unsynchronized end, the LS edges
being the tick multiples of 4 counted from the machine's origin.
While every length is a multiple of 4, as in the wait loops that use the
bit, synchronization costs nothing; after a 5-, 7- or 9-tick slot it
costs up to 3 ticks.

**Traps, breakpoints and halts.** A trap cycle has the length its codes
give (*labelled reading:* COMP TRAP, which reaches the clock state
machine, changes nothing the model times). A sequencer held at a
breakpoint, held in reset or halted runs no slots, and its section is
outside every bundle's mask; modeled time passes over it without events
(sections 6.6, 6.7). The clock state machine that takes RUN, BREAKPOINT
and CONTINUE also makes the state clocks (output F6) and the board's
low-speed clock, which U142 sends to the processor boards (output F0;
research survey §16.3, finding 26; §27, finding 7). That is the
evidence for `design-partitions.md`'s inference
`halted-section-unclocked`: a section whose sequencer runs no slot is
not clocked (`design-partitions.md` §6.2).

### 6.4 Refresh

**What the sources give.** The Nexus sends each sequencer its refresh
requests on NEXUS REFRESH, which two flip-flops synchronize into the
clock state machine (SEQSCH sheet 20; evidence map §9). REF-CNTL code 0
lets a refresh follow a cycle and code 1 forbids it (rev-4-uwdefs). A
refresh costs 4 or 8 ticks and the refresh overhead is 3.5% of time, 7%
with rev 2 Nexus boards (IMP p. 19). No source gives the interval.

**The model.** A request arrives every I = 224 ticks, at the tick
multiples of I. A single latch holds an arrived request until it is
served, so requests that arrive while refresh is forbidden merge. A
request is served after a slot in which the pending record of every
clocked section allows refresh, by a refresh of W = 8 ticks that runs no
microword and issues no bundle. *Labelled choice:* W = 8 ticks, IMP's
longer cost and the value TMC's 1991 clock test admits (it accepts two
to three real-time counts per refresh; research survey §33, finding 11),
and I = 224 ticks, which keeps W / I at IMP's 3.57% for the rev 3 Nexus
the configuration names (design §9.4), in every supported clock, since
both are counted in ticks. I = 224 ticks is 8 µs at 7 MHz. With W = 8
the model gives exactly two real-time counts per refresh, the band's
lower edge; whether the board instead aligns the refresh's end to an LS
edge is open (section 16.3). The merging rule is a labelled reading of
the latch in the request path. (I and W name the interval and the
refresh's width here and in section 6.5; F is the clock, section 6.1.)

A refresh is a slot boundary event, not a slot: the performance monitor
counts it in refresh mode and as LS edges in real-time mode, and the
microcycle count does not include it (section 6.2, step 5).

*Worked example,* at I = 224. A wait loop of 4-tick slots that all allow
refresh, starting at tick 0: requests arrive at 224, 448, and so on. The
slot that ends at 224, the 56th, sees the first request and serves it,
so the slot after it starts at 232. The slots from 232 end at 236, 240
and so on; the 54th ends at 448, sees the second request and serves it,
and the next starts at 456; the third is served after the slot that
ends at 672. After the first interval, which holds 56 slots, every 54
slots take 224 ticks, 216 of microcycles and 8 of refresh: the 3.57% of
W / I.

### 6.5 The period advance

Idle and active skipping need the timing state after n repetitions of a
loop period whose timing records are the same in every repetition,
without stepping n · p slots (`design-sequencer.md` §6.9, §6.17). The
cores that run are the same in every slot of a period, so the clocked
mask m is too (`design-partitions.md` §6.10). The period advance is
specified as equal to stepping (invariant T4) and computed as follows.

```text
period_advance(state, m, records[0..p-1], n_max, limit_tick, F):
    # records[j] holds the records of the period's j-th word for the
    # sections in m; the slot of word j is timed by records[j-1]
    # (records[p-1] for j = 0), so the pending records of the sections
    # in m must equal records[p-1] on entry.
    require state.pending[s] == records[p-1][s] for every s in m
    precompute for each phase f in 0..3 (start modulo 4):
        L[f][j]   length of slot j over the sections in m,
                  synchronization included, with no refresh
        D[f]      sum of L[f][j] over the period; P[f] phase after it
        B[f]      start of the period's last slot, counted from the
                  period's start
    A = some slot j of the period allows refresh: records[j-1]
        allow it in every section in m
    limit = min(limit_tick, max tick at F)    # the implicit limit
    n = 0
    loop:
        if n = n_max:  return state, n, events
        if state.refresh_pending is false or A is false:
            # no refresh can be served in the periods a jump covers
            if state.refresh_pending is false:
                end_bound = (state.next_start div I + 1) * I
            else:
                end_bound = none    # arriving requests merge
            k = periods_before(state, D, P, B, end_bound, n_max - n,
                               limit)
            if k > 0:
                advance next_start by those k periods; n += k
                continue
        # a request waits and the period can serve it, or the next
        # period reaches the next request or the limit
        copy = state; step one period on copy slot by slot with slot()
        if the period's last slot began at or after limit:
            return state, n, events
        state = copy; n += 1
```

**The jump's bound.** `periods_before()` returns the largest k, at most
its count bound, such that k whole periods from `state.next_start` end
strictly before `end_bound` and the last slot of the k-th begins
strictly before `limit`; 0 when the first period already fails either
test. While no request waits, `end_bound` is the next request, the first
multiple of I after `state.next_start` (section 5.2). While a request
waits in a period that cannot serve it, no request bounds the jump,
since each one that arrives merges into the waiting one, and there is no
`end_bound`. `limit` is the caller's `limit_tick` or the max tick at the
machine's clock, whichever is earlier (section 5.1). No stamp's first
tick passes the max tick, so the implicit limit changes no advance that
a stamp bounds. The implicit limit keeps every tick an advance computes
within the tick bound (section 5.1), but it does not make an unlimited
advance cheap: the cost is at least one stepped period per refresh
request served, so a period that allows refresh, advanced with no
`limit_tick`, steps through about 1.2 · 10^15 requests at 7 MHz on its
way to the max tick, and callers bound the modeled interval with
`limit_tick`. A period that never allows refresh costs at most two jumps
and two stepped periods whatever the limit. With E(k) the end of the
k-th period and S(k) the start of its last slot, both from the tables
(E(k) = E(k − 1) + D[f(k − 1)] and S(k) = E(k − 1) + B[f(k − 1)], with
f(i) the phase after i periods), every slot has a positive length, so E
and S grow with k and each test holds for every k up to a largest one.
The function finds it without trying each k: it tries the first period
alone, counts by one division per test the later periods that fit, which
all have one length, and takes the smaller count (the steady span,
below). The strict test against the next request leaves a period that
ends exactly at it, while none waits, to the slot function: that
period's last slot sees the request (section 6.2, step 3), and only
stepping serves it there.

*Example,* at I = 224: a period of one 4-tick slot that allows refresh,
from tick 0 with no request waiting, so that the next request is at
224. E(k) = 4k, so E(55) = 220 passes and E(56) = 224 fails, being
equal to the request: k = 55. The advance then steps the 56th period
with the slot function; its slot, from 220 to 224, sees the request and
serves it, and the next slot starts at 232, as in section 6.4's
example. With `limit_tick` 50 instead, S(k) = 4(k − 1) gives S(13) = 48
and S(14) = 52, so k = 13: the 13th slot begins at 48, before the
limit, and ends at 52, after it, as a slot that begins before the cut
runs whole (section 6.6).

*Example with a request waiting,* at I = 224: a period of one 5-tick
slot that forbids refresh, from tick 0 with no request waiting,
`n_max` 10^6 and no `limit_tick`. The first jump covers 44 periods, to
tick 220, since E(45) = 225 is past the request at 224. The 45th period
is stepped: its slot, from 220 to 225, sees the request and cannot
serve it. With a request waiting and A false, the second jump covers
the other 999,955 periods at once, to tick 5,000,000, and the requests
from 448 on merge into the waiting one. Stepping reaches the same state
in 10^6 slot calls (arithmetic checked by computation).

**Why it equals stepping.** While no refresh is served, step 4 of the
slot function adds nothing, and each slot's end is `start + len`,
rounded to an LS edge when a record asks. That end depends only on the
records and on the start's phase modulo 4, so the length of a whole
period depends only on its starting phase, and the phase after it is a
function of the phase before: the precomputed tables give exactly what
the slot function would. No refresh is served in two stretches, and
the advance jumps over those alone:

- **No request waits.** Between the service of one request and the
  arrival of the next, `refresh_pending` is false. A jump covers only
  periods that end strictly before the next request: a slot that ends
  exactly at the request sees it (section 6.2, step 3), so the period
  that holds such a slot is stepped with the slot function itself. The
  jump reaches no request, so `refresh_pending` stays false, as
  stepping leaves it.
- **A request waits and no slot of the period allows refresh.** Step 4
  serves nothing in any slot of such a period, whatever arrives, and
  every such period is identical, so the jump equals stepping however
  many requests it passes. Each request merges into the waiting one
  (section 6.2, step 3), so after the jump `refresh_pending` is still
  true, as stepping leaves it. A slot allows refresh only when the
  records that time it allow it in every section in m (section 6.7);
  the records of sections outside m have no say.

Every other period, one that begins with a request waiting and has a
slot that can serve it, or one that reaches the next request or the
limit, is stepped with the slot function, so every request is served
at the boundary stepping would serve it at. A stepped period runs on a
copy and is kept only when its last slot began before the limit, so
the advance applies whole periods, as the skipper needs. Events add
over k jumped periods: k · p slots, each clocked section's page faults
per period times k, LS edges from the start and end ticks, no
refreshes. The pending records of the sections in m end as
records[p-1], where they began, and those of the other sections do not
change, as stepping leaves them.

**The steady span.** A period with no synchronized slot has the same
lengths from every phase, since each slot ends at start + len; a period
with a synchronized slot ends at one phase whatever its start, since
that slot ends on an LS edge. Either way every period after the first
has the lengths D[P[0]] and B[P[0]], so `periods_before()` tries the
first period alone and counts the later ones that pass each test with
one division: one table step and two divisions.

**Cost.** Each jump while no request waits covers the interval to the
next request, at most I ticks, in constant time, and each stepped
period costs p slot calls. With a slot that allows refresh, each
request costs at most one jump and two stepped periods, so a run of n
periods costs O(p · (r + 1)) for the r requests that fall in it, about
(time covered) / I: a 1 ms yield at 7 MHz covers 28,000 ticks and 125
requests, so with p = 3 it costs about 375 slot calls, against 6,750
when stepping every slot, 54 slots of 4 ticks between two requests
(estimate from the arithmetic; section 6.4's example). A period longer
than half the refresh interval meets a request in every period or every
other one, so the advance steps half a period to a period of slot calls
for each period it applies: for the blinking display's address scan,
whose period averages about 120 ticks at 7 MHz (research survey §65,
finding 4), 12 to 27 slot calls a period (*estimate* from the
arithmetic: half its 25 slots to all of them, and the request's own
slots), where stepping runs 25 slots with their interpreter and array
work (`design-sequencer.md` §12). A period in which no slot allows
refresh costs O(p) however long the run: at most a jump to the next
request, the stepped period that receives it, a
jump with the request waiting, and the stepped attempt that the limit
refuses, unless the count ends the advance first. The implicit limit
makes that hold also when the caller gives no limit and an unbounded
count.

The advance never reads a host clock and allocates nothing. Its inputs
are bounded: p is at most the array's `CM2_ARRAY_PERIOD_MAX` (32,
`design-array.md` §7.1), and the time an advance covers ends at its
limit, the max tick at the latest.

### 6.6 The access cut, events and halted time

**The cut.** An access stamped T, at nanoseconds, is ordered after every
slot that begins before tick `cm2_time_tick_ceil(T)` and before every
slot that begins at or after it. This is design §11.2's rule, "Advancing
the machine to time T executes every microcycle that begins before T",
stated in ticks; it is the boundary cut `design-febi.md` §6.1 uses. A
slot that begins before T and ends after it has run when the access is
applied, so the machine's next slot can start later than T; the access's
completion is still computed from its stamp, never from that boundary.
Two accesses are on opposite sides of a slot exactly when its start is
before the later stamp and at or after the earlier stamp. Repeated
accesses at one stamp see one slot prefix and preceding stream
operations at that stamp.

**Visibility.** A slot's effects, its FIFO changes and the FEBI sampling
boundary of its commit among them, carry the slot's start s. An access
sees them from `cm2_time_ns_after(s)`, the first whole nanosecond after
s, which is the first stamp whose first tick lies after s
(section 6.1). The next slot still starts where the slot function put
it: visibility does not change a slot's length.

**FIFO operations.** Under the cut, a FIFO operation of the front end
and an operation of a microword are totally ordered: the microword's
first if its slot began before the stamp's first tick, the front end's
otherwise. `design-sequencer.md` §5.6 builds the FIFO interface on that
order, and there is no same-edge case to rule on (`design-febi.md`
§7.2).

**Waiting transfers.** A FEBI transfer that cannot complete at its stamp
waits for the earliest candidate stamp C at which a fresh access would
succeed. The first candidate after a slot that pushed a word is
`cm2_time_ns_after()` of its start, and at C the transfer is exactly a
fresh access, cut at b = `cm2_time_tick_ceil(C)`
(`design-sequencer.md` §6.12). An accepted transfer completes at C; b
is not converted back to nanoseconds.

**Deadlines and limits.** A waiting transfer has an absolute HBUS
expiry H, its stamp plus the profile's duration (section 6.10), and
possibly a master deadline D, both in nanoseconds. A candidate is
accepted only when `b < cm2_time_tick_ceil(H)` and, when D exists,
`b < cm2_time_tick_ceil(D)`: neither boundary admits acceptance, so
readiness at an expiry does not win. H wins at an earlier tick; D wins
at an earlier or tied tick, H == D included. Ordinary HBUS expiry
completes at H, and master expiry, TIMEOUT, at D. If H < D within one
tick, the target is canceled at H, TIMEOUT is chosen with completion D,
and unrelated work advances to D for the reply's state without a retry
of the target; the timeout condition and disable-on-error apply at D,
and no side effect of HBUS expiry applies at H (`design-febi.md` §6.1,
`febi-deadline-abort`). Every reply lies at or after the stamp and,
when D exists, at or before D.

**FEBI events.** An event keeps its exact stamp E in nanoseconds, such
as an EEPROM write's completion (section 6.10). It runs before a slot
exactly when it is due by the slot's start, and the events still queued
that are due by T run before the access at T. The scheduler never runs
events up to a slot's end or a later `next_start`, so a slot that spans
T never exposes an event later than T, even when E and T share their
first tick, and the same cutoff holds while no slot runs
(`design-sequencer.md` §6.12).

**Derived times stay in range.** Every time derived from a stamp T,
whether an expiry H, a deadline D or an event's E, is at most
`CM2_TIME_MAX_NS`. The front end's funnel admits a stamp only when T
plus the larger of the stream's quantum plus its bus timeout, and the
reach, the longest time the FEBI adds to a stamp (section 6.10), is at
most `CM2_TIME_MAX_NS` (`design-frontend.md` §6.5). A candidate C lies at or
before the earlier of H and D, since the slot it follows began before
that time's first tick (`design-sequencer.md` §6.12). So
`cm2_time_tick_ceil()` refuses none of these times, and no comparison of
this section can fail.

**The order in brief.** Every rule above compares a slot's start, in
ticks, with the first tick of a stamp, or an event's stamp with another
stamp:

| Question | Rule |
|---|---|
| Does a slot that starts at tick s run before an access at T? | s < `cm2_time_tick_ceil(T)` |
| From when does an access see that slot's effects? | from C = `cm2_time_ns_after(s)` |
| Is a waiting transfer accepted at a candidate C? | b = `cm2_time_tick_ceil(C)` is below the first tick of H and of D |
| Which expiry wins? | H at an earlier tick; D at an earlier or the same tick |
| Does an event at E run before a slot that starts at s? | `cm2_time_tick_ceil(E)` ≤ s |
| Does an event at E run before an access at T? | E ≤ T |

*Worked example,* at 7 MHz, where tick t lies at t · 250/7 ns
(arithmetic checked by computation). A host pops an empty output FIFO
at T = 1,000 ns, exactly tick 28, with HBUS code 15, so H = T + 204,800
= 205,800 ns, and the 600MP's master deadline D is the same stamp. Every
slot that begins before tick 28 runs before the pop, the slot that
begins at tick 28 follows it, and the FIFO is empty, so the pop waits.
H and D have first tick 5,763, since 205,800 · 7 / 250 = 5,762.4.

- If the microcode's first push comes in the slot that begins at tick
  5,761, which lies at exactly 205,750 ns, the candidate is C = 205,751
  ns, whose first tick b = 5,762 is below 5,763: the pop is accepted and
  completes at 205,751 ns.
- If it comes only in the slot that begins at tick 5,762, at about
  205,785.71 ns, then C = 205,786 ns and b = 5,763, the expiries' own
  tick, where readiness does not win. H and D tie, D wins, and the pop
  returns TIMEOUT at 205,800 ns.
- Had the deadline been D = 205,810 ns, 10 ns after H within the same
  tick, D would still win, but the pop is canceled at H, before any
  target effect, and returns TIMEOUT with completion D. No configured
  stream has such a deadline, since the funnel refuses a bus timer
  other than the 600MP's (`design-frontend.md` §5.2), but the rule
  orders it all the same. Unrelated work advances through D for the
  reply: the slot that begins at tick 5,762 runs, since it begins before
  D's first tick, and its word stays in the FIFO, since the canceled pop
  is not retried. An EEPROM commit at E = 205,805 ns runs before the
  reply, since E ≤ D; one at E = 205,815 ns does not, although its first
  tick, 5,763, is D's and the slot at tick 5,762 ends after D: events
  run by their stamps, never up to a slot's end.

**Halted time.** A sequencer that is halted, held in reset or held at a
breakpoint runs no slots. When no core runs, the machine is in halted
time, and advancing it to T sets `next_start` to `cm2_time_tick_ceil(T)`
when that is later, in constant time. While no slot runs, refreshes are
served as their requests arrive (*labelled reading:* the DRAMs keep
being refreshed while the sequencer stops), so on resuming no request
waits. The pending records become the reset word's records only on a
reset, through `cm2_timing_reset_pending()` with the mask of the reset
cores' sections (`design-sequencer.md` §6.5); a halt by clearing RUN
keeps them, so the first slot after RUN is timed by the last word
issued. A core that is not running while others run keeps its section's
pending record in the same way: its section is outside every bundle's
mask, and the record times the section's next executed slot (section
6.7).

### 6.7 Several sections

A machine of two or four sequencers has as many sections, and the cores
that run share every slot (`design-partitions.md` §6.8). The slot
function reduces over the sections of the bundle's clocked mask, the
sections whose cores execute in the slot (section 6.2):

- the slot lasts as long as the longest of their cycles, each with its
  page-fault stretch;
- it ends on an LS edge when any of their pending records sets
  SYNC-CNTL;
- a refresh follows when every one of their pending records allows it;
- a page fault is counted for each of them whose pending record set
  NEW PAGE;
- each of their pending records becomes the record of its core's word,
  and the pending record of every other section stays as it is.

With one section the mask is 1 in every slot and the reduction reads
that section's record alone, so a machine of one sequencer has no case
of its own. *Labelled reading* (section 16.2): every sequencer has its
own clock state machine, fed by the same high-speed and low-speed clocks
from the Nexus (SEQSCH sheets 20, 42), and ganged sequencers are
inferred to step in the same cycle (manual §3.2), so the cycle of a
gang is the longest its members ask for. Independent partitions share
the slot as well, so one partition's long words stretch the slots of
another; real partitions time their own words, and
`design-partitions.md` §6.8 gives why the model shares one clock and
where the user-facing documentation states the coupling.

### 6.8 The front end's quantum

**Quantum.** A running guest yields one quantum after its last delivery
point (design §10.2). *Labelled choice:* the quantum is 1,000,000 ns.
It bounds the delay of a machine event to one quantum plus one bus
timeout, 1.2048 ms with the 600MP's 204.8 µs timer
(`design-frontend.md` §6.6), and it costs about 1,000 yields per modeled
second, which `design-frontend.md` §12.2 estimates at under 1% of host
time at real-time speed. Plan gate FR's budget allows a machine slowdown
of about 80 at this quantum (`design-frontend.md` §12.1); a shorter
quantum is the documented remedy if the gate fails, at the price of
more yields (`design-frontend.md` §17.1), and it is a new cost-model
version, since version 1 is frozen (section 6.11). The launcher reads
the quantum from `cm2-emu config`, which prints it from the newest
version's profile, and passes it to QEMU, which reports it in HELLO;
the stream's header records it, and the native API's stream has none
(`design-frontend.md` §§5.1, 7.1, 7.4).

**The instruction time is not the model's.** QEMU's instruction
counting advances its virtual clock by 2^N ns per guest instruction
(`design-frontend.md` §6.6). How long a guest instruction takes is a
property of the front-end machine: the launcher's table of machines
gives it, QEMU runs at it, HELLO reports it, and each recording's
header holds it (`design-frontend.md` §§5.3, 5.7, 6.6). The model
computes nothing from it. Every stamp is already a time on the front
end's clock, and the machine advances to a stamp the same way whatever
rate produced it, so the rate is no part of a version (section 6.11).
Replay takes every stamp from the recording, and carries the recorded
rate in its stream without computing anything from it.

### 6.9 Clocks and clock-select requests

A cost-model version lists the clocks it supports. Version 1 supports
one: `clock-hz` 7,000,000, the CM-2's clock (manual §9.1, RN611 p. 12),
which design §9.4's configuration requires for the CM-2. A configuration
naming another clock is refused when the machine is created, with
`CM2_ERR_UNSUPPORTED`.

The Nexus's R3 clock select can request another crystal at run time
(manual §3.3, §9.1; `design-febi.md` §8.3). The FEBI hands such a write
to this module as a prepared change. *Rule:* a request that names the
configured clock is accepted and changes nothing, which is cold boot's
case, since rev 3 code 0 selects 7 MHz on a CM-2 (manual §9.1); any
other request is a modeled stop, `clock-change`, raised before the
register or the clock changes, because the tick rate is part of the
machine's identity (design §1.3) and a run that changed it would
compare with nothing.

### 6.10 The FEBI's waiting limit and EEPROM busy time

`design-febi.md` §7.1 asks for two parameters it uses but does not own.

**HBUS waiting limit.** CSR bits 3:0 select the FEBI's HBUS time limit,
whose unit no source gives (manual §10.2; `design-febi.md` §1.3, U1).
*Labelled choice:* code c gives a duration of (c + 1) · 12,800 ns, in
synchronous and asynchronous mode alike, and a transfer stamped T has
the absolute expiry H = T plus that duration. The largest code then
equals the 600MP's 204.8 µs master timer (`design-frontend.md` §5.2).
The shortest limit, 12,800 ns, outlasts a tick at every supported
clock, as `design-febi.md` §6.1 requires of every limit;
`cm2_timing_init()` stops with a fatal error on a profile and clock
that break that rule.
Codes 0-14 reach HBUS expiry before the 600MP timer. Code 15 has
H == D; master expiry wins and returns TIMEOUT at D, with the FEBI
timeout condition set (section 6.6). A stream without a master deadline
reaches HBUS expiry at every code. The sequencer board acknowledges
every FIFO access whatever the FIFOs hold (research survey §31), so FIFO
traffic reaches the limit only through a read of an empty output FIFO,
which waits under `design-febi.md`'s `febi-fifo-wait`. The rule is a
model, not a calibration; a FEBI drawing or a timed capture settles it
(`design-febi.md` §16.3, U1).

**HBUS completion.** *Labelled reading:* an enabled, acknowledged
register or FIFO transfer adds no fixed HBUS delay; an immediate input
push completes at its stamp, as posting requires (design §10.2), and so
does a push to a full input FIFO, whose word is lost (`design-febi.md`
§6.2, `febi-ififo-full`); and synchronous and asynchronous modes have
the same transaction effects (`design-febi.md` §6.1). The acknowledge
timing is unknown (manual §22, question 6). The reading is part of the
cost-model version, not a registry entry.

**EEPROM write.** An accepted FEBI EEPROM byte commits 1,000,000 ns after
its stamp (`design-febi.md` §5.5). *Labelled choice:* the board's part
is an AT28C17 (manual §10.2), whose write-cycle time was not taken from
a data sheet; what the part's family does while busy is no evidence for
the FEBI's busy-read rule, which is `design-febi.md`'s
(`febi-eeprom-write`). The only program that writes the EEPROM waits
for not-busy, so any finite time serves it. The completion is an event
with its exact stamp in the scheduler's queue (section 6.6), and it
bounds idle skipping (`design-sequencer.md` §6.9).

**Reach.** The longest time the FEBI adds to a stamp is the larger of
the longest HBUS waiting limit, over all 16 codes in both modes, and the
EEPROM write time: 1,000,000 ns in version 1, the EEPROM's, against
204,800 ns for HBUS code 15. `cm2_cost_model_frontend()` computes it
from the profile through the two functions that give those durations
(section 7.2), so it cannot disagree with them. The front end's funnel
admits a stamp only when the stamp plus the larger of its stream's bus
timeout and the reach is at most `CM2_TIME_MAX_NS`
(`design-frontend.md` §6.5), so every H, D and E lies in the cost
model's range (section 6.6).

### 6.11 The version

The cost model has a version: a number and a name (design §11.3). This
document defines version 1, `cm2-cost-1`, with the parameters of
sections 6.2 to 6.10 and the tick table of the field table at the digest
`design-microword.md` §17 names. Version 1 is frozen (below).

**A version is a profile.** Every version is one constant
`cm2_timing_profile_t` (section 5.4): its parameters and, where two
versions' rules differ, a switch in the profile that selects the rule.
The code holds one path per switch value and nothing version-specific
outside the profile, so a build that keeps an old version keeps its
profile, not a copy of the code. Version 1 has no switch; the first
version that changes a rule adds one, whose value in version 1's
profile selects version 1's rule. The versions a build contains are the
entries of one version table, `timing_versions[]` in
`src/core/timing.c`, each a profile and the clocks it supports:
`cm2_timing_profile_lookup()` searches it, and the tests walk it
through `cm2_timing_profile_at()` (section 7.2), so no second list of
versions exists to fall out of step with it.

**What is in it.** Every rule of section 6 that decides a slot's time, a
conversion or an event's stamp, every parameter and the tick table, the
labelled readings of section 16.2 included. Which words the sequencer
marks NEW PAGE is not: that is the sequencer's behavior, identified by
its registry entry `seq-new-page-rows` (section 5.3). Neither is the
scheduler's loop, which is defined as equal to stepping, nor the front
end's instruction time, from which the model computes nothing (section
6.8).

**A version's results** are the times the model gives under it: each
slot's start, length and events, each conversion, each event's stamp,
the reach and the quantum, and everything a run derives from them.

**Pinned digests.** Two digests are pinned beside each version's number
(invariant T6). The profile digest is SHA-256 of the serialized
profile, its tick table included. The behavioural digest is SHA-256 of
the results of the slot function, the period advance and the
conversions, each timing state in its saved form (section 5.2), on a
fixed corpus that a seeded generator makes: timing
states, records and periods that cover every defined code, both refresh
states, every phase, periods that end exactly at a request, and stamps
at integral and nonintegral boundaries. A rule change that alters any
result changes the behavioural digest even when no parameter moved, so
it cannot pass under an old number.

Every result that depends on modeled time records the version: the
front end's recordings (in their header, beside the quantum and the bus
timer, `design-frontend.md` §5.3), snapshots (`design-snapshot.md`),
traces and test programs that expect a time, and the stop records of a
run. A result recorded under one version fails to compare with a run
under another, naming both versions, rather than drifting
(design §11.3).

**Which version a machine runs.** A machine's version is chosen when
the machine is built and never changes while it runs. Every builder
passes it in `cm2_machine_params_t.cost_model`, where 0 stands for the
newest, `CM2_COST_MODEL_VERSION` (`cm2_machine_params_cost_model()`):

| What builds the machine | Its version |
|---|---|
| `cm2-emu serve` without `-r`, `cm2-emu boot`, `cm2-bench`, and the user-mode route if it is ever built (design §10.4) | the newest: each leaves `cost_model` 0 |
| `cm2-emu replay` | the one the recording's header names (`design-frontend.md` §5.3) |
| `cm2-emu serve -r`, and through it `cm2-launcher restore` | the one the machine snapshot's identity names (`design-snapshot.md` §5.4) |
| any other caller of `cm2_machine_create()` | the one it names, or the newest for 0 |

The test-program runner builds the array alone, with no sequencer and no
timing state (`src/array/testrun.c`), so a test program runs under no
version. `fe_replay()` refuses, before the first access, a recording
whose version is not its machine's, so a caller that builds the machine
itself cannot replay under another version. No configuration names a
version: the cm2 configuration describes the CM-2 (design D30), and a
version describes the model of its time. `cm2-emu config` prints the
quantum of the newest version, the one `serve` builds a fresh machine
with (`design-frontend.md` §7.1). A recording or a machine snapshot that
names a version the build lacks, or 0, is refused before a machine is
built, naming the version (sections 9, 10).

**Ordinary and research versions.** Versions numbered from 1 to 999 are
ordinary: they are cm2's own, in its tree, and the rules below for
freezing, changing and keeping a version bind them alone. Numbers from
1000 up are research versions, which only research builds contain
(*Research builds*, below).

**What freezes a version.** An ordinary version is frozen once a kept
recording names it: one that a release writes, or one that a dated
research record cites. A research record is a point-in-time report that
is never edited, so the version it cites must keep the meaning it had
when the record was made. Version 1 is frozen: research records cite
recordings made under it (research survey §§48, 63).

**What changes the version.** Once an ordinary version is frozen, any
change that could change one of its results is a new version: a change
to its rules, its switches, its tick table or a parameter a result
depends on, and any refinement of a labelled reading. No build drops a
frozen version, so a kept recording that a build can read replays under
the version it names. Before a version is frozen, a calibration change
re-pins it in place: the profile and both pinned digests change
together under the same number, and the test suite's recordings that
name it are made again. A version is therefore added only when the
newest is frozen, and every version but the newest is frozen.

Two changes re-pin a frozen version's digests under its own number,
because neither changes what the version specifies:

- *A fix.* Fixing an implementation that departed from this document is
  never a new version, because the version names the specification. The
  fix re-pins the behavioural digest in section 9's table, and the test
  suite's recordings it changes are made again; a research record's
  recording still replays exactly with the build the record names.
- *A member that decides nothing.* Removing a profile member from which
  the model computes no result re-pins the profile digest alone: the
  behavioural digest stays as it was, and every recording made under
  the version gives the same times in any build that reads its format.

**Research builds.** Version numbers from 1000 up are reserved for
research builds. A research build that changes a profile gives the
changed profile such a number, so its recordings never name a version
whose results they do not have. cm2 never freezes or keeps a research
version: its tree contains none, which the profile test checks over the
version table (`CM2_TIMING_RESEARCH_VERSION_MIN`, sections 7.2, 11.2),
so a build of the tree refuses a recording or a snapshot that names one,
as a version it lacks. Only the research build that the dated record
names, the cm2 commit it was made from and the change applied to it,
reproduces a research version and replays its recordings
(research-methods §1). A research run that changes only the front end's
rate changes no profile: research survey §63's runs at 32 and 64 ns per
guest instruction rightly name version 1, and the record gives each
run's rate, which their headers, of recording format version 2, do not
hold (`design-frontend.md` §8.1).

## 7. Interfaces

### 7.1 The public header

```c
/* The cost-model version this build creates machines with by default. */
#define CM2_COST_MODEL_VERSION		1u
#define CM2_COST_MODEL_NAME		"cm2-cost-1"

/*
 * The smallest nanosecond count not earlier than tick, at clock_hz.
 * Fails with CM2_ERR_INTERNAL when the result exceeds 2^64 - 1 ns, and
 * with CM2_ERR_INVALID for a clock_hz of 0. Pure.
 */
cm2_status_t	cm2_time_ns_ceil(uint64_t tick, uint32_t clock_hz,
		    uint64_t *ns, cm2_error_t *error);

/*
 * The first tick not earlier than ns, at clock_hz. ns comes from
 * outside: a stamp above CM2_TIME_MAX_NS fails with CM2_ERR_INVALID, as
 * do a clock_hz of 0 and a result above 2^64 - 1 ticks, possible only
 * above 500 MHz. Pure.
 */
cm2_status_t	cm2_time_tick_ceil(uint64_t ns, uint32_t clock_hz,
		    uint64_t *tick, cm2_error_t *error);

/*
 * The smallest nanosecond count strictly later than tick, at clock_hz:
 * cm2_time_ns_ceil(tick), plus one when tick falls on a whole
 * nanosecond. Fails as cm2_time_ns_ceil() does. Pure.
 */
cm2_status_t	cm2_time_ns_after(uint64_t tick, uint32_t clock_hz,
		    uint64_t *ns, cm2_error_t *error);

/* The front end's parameters of a cost-model version. */
typedef struct cm2_frontend_timing {
	uint64_t	quantum_ns;	/* the yield interval */
	uint64_t	reach_ns;	/* the longest FEBI delay (6.10) */
} cm2_frontend_timing_t;

/*
 * The front-end parameters of a version; CM2_ERR_UNSUPPORTED for a
 * version this build does not contain.
 */
cm2_status_t	cm2_cost_model_frontend(uint32_t version,
		    cm2_frontend_timing_t *out, cm2_error_t *error);
```

The launcher reads `quantum_ns` as `cm2-emu config` prints it and
passes it to QEMU, whose HELLO reports it, and `cm2-emu` writes the
quantum into the recording header. The session refuses a HELLO whose
quantum differs from the version's. Replay builds its machine under the
recording's version and refuses one this build lacks
(`design-frontend.md` §§5.2, 5.3, 6.6, 7.1). The native API's stream
has no quantum (`design-frontend.md` §5.1). The machine
core gives `reach_ns` to the funnel, whose time bound includes it on
every stream (section 6.10; `design-frontend.md` §6.5); the version
fixes it, so replay applies the bound the recording was made under.

### 7.2 The internal interface

```c
/* Select a version's profile for a clock; refuses an unsupported pair. */
cm2_status_t	cm2_timing_init(cm2_timing_state_t *state,
		    uint32_t version, uint32_t clock_hz, uint32_t sections,
		    const cm2_timing_profile_t **profilep, cm2_error_t *error);

/* The first version number reserved for research builds (6.11). */
#define CM2_TIMING_RESEARCH_VERSION_MIN	1000u

/* The profile of a version, or NULL when the build does not contain it. */
const cm2_timing_profile_t	*cm2_timing_profile_lookup(uint32_t version);

/*
 * The profile of the version table's entry at index, in the table's
 * order, or NULL at or past the table's end.
 */
const cm2_timing_profile_t	*cm2_timing_profile_at(size_t index);

/* The max tick at a supported clock: the first tick of 2^63 - 1 ns. */
uint64_t	cm2_timing_max_tick(uint32_t clock_hz);

/*
 * Time a slot that clocks the sections of clocked, from their pending
 * records, then make the given records of those sections pending.
 * Cannot fail on a canonical state: records come from formation, which
 * keeps them canonical.
 */
void		cm2_timing_slot(const cm2_timing_profile_t *profile,
		    cm2_timing_state_t *state, uint8_t clocked,
		    const cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS],
		    cm2_timing_slot_t *slot);

/*
 * Advance over up to max_periods repetitions of a period of p slots
 * that each clock the sections of clocked, whose records period[0..p-1]
 * are given in order, stopping before a period one of whose slots would
 * begin at or after limit_tick or the max tick at clock_hz, whichever
 * is earlier, so that only whole periods apply. Requires the pending
 * records of those sections to equal period[p - 1]. Returns the
 * periods applied and their events.
 */
uint64_t	cm2_timing_advance_periods(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, cm2_timing_state_t *state,
		    uint8_t clocked,
		    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS],
		    uint32_t p, uint64_t max_periods, uint64_t limit_tick,
		    cm2_timing_events_t *events);

/* Let modeled time pass with no slot (no core runs), up to tick. */
void		cm2_timing_idle_until(const cm2_timing_profile_t *profile,
		    cm2_timing_state_t *state, uint64_t tick);

/* Make the pending records of mask's sections the reset word's. */
void		cm2_timing_reset_pending(cm2_timing_state_t *state,
		    uint8_t mask);

/* Whether section's pending record is the reset word's. Pure. */
bool		cm2_timing_reset_word_pending(const cm2_timing_state_t *state,
		    uint32_t section);

/* The HBUS waiting limit of a CSR code, and the EEPROM write time, in ns. */
uint64_t	cm2_timing_hbus_limit_ns(const cm2_timing_profile_t *profile,
		    uint32_t code, bool asynchronous);
uint64_t	cm2_timing_eeprom_write_ns(const cm2_timing_profile_t *profile);

/* Whether a clock-select request names the configured clock. */
bool		cm2_timing_clock_request_ok(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, uint32_t requested_code);

/* The size of the state's saved form (section 5.2), from state-gen. */
#define CM2_TIMING_STATE_BYTES	CM2_TIMING_STATE_SAVED_BYTES

/* Write the state in its saved form. */
void		cm2_timing_save(const cm2_timing_state_t *state,
		    uint8_t bytes[CM2_TIMING_STATE_BYTES]);

/* The state's 64-bit digest over its saved form. */
uint64_t	cm2_timing_digest(const cm2_timing_state_t *state);

/*
 * Replace the state with a saved one through cm2_timing_state_restore():
 * parse the saved form into a local state, check every member, the start
 * against the max tick at clock_hz, and only then assign it.
 */
cm2_status_t	cm2_timing_restore(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, cm2_timing_state_t *state,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);

/*
 * The check a snapshot restore makes once it knows T, the snapshot's
 * time: the next slot starts no later than the first tick at or after
 * t_ns plus the profile's longest slot, as at every rest point
 * (design-snapshot.md 6.2). CM2_ERR_INVALID naming both ticks.
 */
cm2_status_t	cm2_timing_check_at(const cm2_timing_state_t *state,
		    const cm2_timing_profile_t *profile, uint32_t clock_hz,
		    uint64_t t_ns, cm2_error_t *error);
```

The generated `cm2_timing_state_layout()` writes the saved form's layout
text for the snapshot layout digest (`design-state-schema.md` §8;
`design-snapshot.md` §5.5).

The contracts:

- **`cm2_timing_init`** fails with `CM2_ERR_UNSUPPORTED` for a version
  the build lacks or a clock the version does not support, and with
  `CM2_ERR_INVALID` for a section count other than 1, 2 or 4 (section
  6.7). On success the state is at tick 0 with the reset word's pending
  records in every section and no waiting request.
- **`cm2_timing_profile_lookup`** returns the constant profile of a
  version the build contains and NULL for any other number, 0 among
  them. It searches the version table, `timing_versions[]`, and the
  profile test reads the newest version's tick table through it
  (section 11.2).
- **`cm2_timing_profile_at`** returns the profile of the version
  table's entry at `index`, and NULL for an index at or past the
  table's end, so a caller walks the table from 0 until NULL. Pure. The
  profile and digest tests walk the table through it, not through a
  list of their own (section 11.2).
- **`cm2_timing_max_tick`** returns ceil((2^63 − 1) · `clock_hz` /
  250,000,000), the tick `cm2_time_tick_ceil()` gives for the stamp
  2^63 − 1 ns (section 5.1). A clock of 0 Hz or of 500 MHz or more,
  where the result and the tick bound past it would not fit 64 bits, is
  a bug in the caller, since the machine's clock is one a version
  supports, and stops through `cm2_fatal()`.
- **`cm2_timing_slot`** and **`cm2_timing_advance_periods`** return no
  status, and they never fail on a state that init, restore or these
  functions produced: every tick count a run holds or computes lies
  within the tick bound (section 5.1). An overflow, which only a bug in
  cm2 can cause, stops through `cm2_fatal()` in the checked helper
  (invariant T1). The advance takes the machine's clock to find
  its implicit limit, the max tick (section 6.5), under the clock
  conditions of `cm2_timing_max_tick()`. Both require `clocked` to be
  nonzero and to name only sections below the state's `sections`; the
  period advance also requires `p` from 1 to `CM2_ARRAY_PERIOD_MAX` and
  the pending-record precondition. A call that breaks one is a bug in
  cm2 and stops through `cm2_fatal()`.
- **`cm2_timing_idle_until`** does nothing when `tick` is not later than
  `next_start`. The scheduler passes the first tick of a stamp, so
  `tick` is at most the max tick (section 6.1).
- **`cm2_timing_reset_pending`** sets the pending record of each
  section in `mask` to the reset word's (code 0, refresh allowed, no
  synchronization, no new page) and changes nothing else: the other
  sections' records stay, and a waiting refresh request keeps waiting.
  A mask that is zero or names a section at or beyond the state's
  `sections` stops through `cm2_fatal()`.
- **`cm2_timing_reset_word_pending`** tells whether the pending record
  of `section` is the reset word's. It, `cm2_timing_reset_pending()` and
  construction share the one definition of that record, the timing
  record's `power_up` reset (section 5.2), so the
  sequencer's check of a reset core (`design-sequencer.md` §5.9) cannot
  disagree with what a reset sets. A section at or beyond the state's
  `sections` stops through `cm2_fatal()`.
- **`cm2_timing_save`** writes the saved form of section 5.2 and cannot
  fail. **`cm2_timing_digest`** folds the saved form, the generated
  `cm2_timing_state_encode()`, into the 64-bit digest of
  `src/core/digest.h`, as every schema digest does.
- **`cm2_timing_restore`** reads the `length` bytes at `bytes` as the
  saved form, parses them into a local state and checks every member as
  section 5.2 lists, the start against the max tick at `clock_hz`, the
  machine's clock, under the clock conditions of
  `cm2_timing_max_tick()`. Its context for the generated restore is the
  profile and the clock; the generated parse compares the saved section
  count with the state's own, the machine's.
  On a refusal it fails, naming the member, with `CM2_ERR_MISMATCH` for
  another section count and `CM2_ERR_INVALID` for any other refusal, and
  leaves the state as it was; on success it assigns the local state, so
  the state equals the one the bytes were saved from.
- **`cm2_time_ns_after`** shares `cm2_time_ns_ceil()`'s quotient and
  remainder and checks its increment; the scheduler uses it for every
  visibility stamp, and the FEBI for every candidate of a waiting
  transfer (section 6.6).
- The functions are reentrant: they touch only their arguments, and a
  profile is a constant.

### 7.3 Interaction with other subsystems

Each entry gives what the subsystem uses from this design, then what it
owes this design:

- **`design-sequencer.md`.** *Uses:* the slot function once per slot,
  with the clocked mask; the period advance for idle skipping, with the
  machine's clock from the sequencer's parameters; halted time; the
  events, for the performance monitors; the pending records, the one
  copy of the timing codes D-bus source 4 reads;
  `cm2_timing_reset_pending()` at a reset, with the mask of the reset
  cores' sections; `cm2_timing_reset_word_pending()` at the end of every
  batch and restore, for each reset core's section;
  `cm2_time_ns_after()` for visibility. *Owes:* timing records whose
  `new_page` is the NEW PAGE signal it computes at each MADDR load; the
  clocked mask of each slot; the pending-record precondition of the
  period advance; marking `page-mode-same-word`; a scheduler that cuts
  slots in ticks and runs events by their exact stamps (section 6.6).
- **`design-partitions.md`.** *Uses:* the reduction of a shared slot
  over the clocked sections (section 6.7). *Owes:* the clocked mask's
  definition and the reason several sections share one slot (its §5.5,
  §6.8).
- **`design-microword.md`.** *Uses:* the four timing members. *Owes:*
  `new_page` as a `view` member (section 5.3).
- **`design-febi.md`.** *Uses:* the conversions, `cm2_time_ns_after()`
  among them; the HBUS limit, the HBUS completion reading and the EEPROM
  write time; the access cut, visibility, the expiry order and the event
  cutoff; clock-select checks. *Owes:* handing clock-select writes as
  prepared changes; converting the sequencer's next change with
  `cm2_time_ns_after()`; using no other time rule.
- **`design-frontend.md`.** *Uses:* the quantum and the reach; the
  conversions for stamps and completions; the version in the recording
  header. *Owes:* refusing a HELLO whose quantum differs from the
  machine's version; admitting only stamps that leave the reach and the
  bus timeout within `CM2_TIME_MAX_NS`; owning the front end's
  instruction time, which this document leaves out (section 6.8).
- **`design-snapshot.md`.** *Uses:* the timing state as canonical state,
  in the saved form `cm2_timing_save()` writes (section 5.2), with its
  generated layout text; the version, which the snapshot's identity
  records and the restored machine is built with; `cm2_timing_check_at()`
  once T is known. *Owes:* restore through `cm2_timing_restore()` from
  those bytes, never a typed state built from snapshot bytes.
- **`design-array.md`.** *Uses:* nothing: the array side reads no time.
  *Owes:* no timing record read on the array side
  (`design-microword.md` §7.4).
- **`design-router.md`.** *Uses:* nothing: a ROUTE costs what its
  microword's clock code costs. *Owes:* no cost of its own, and no time
  rule while no source gives one (design D17).

## 8. Compatibility and migration

Compatibility is the cost-model version's: every result that depends on
time names the version it was made under. Recordings and expectations
made under another version are refused with a message naming both
versions, as design §11.3 requires; the remedy is to re-record them, or
to replay them under the version they name, which every build keeps
once an ordinary version is frozen; a research version's recordings
replay only in the research build their record names (section 6.11).
A snapshot builds its machine under the version it names, so a build
that contains that version restores it, and one that lacks it refuses
it with `CM2_ERR_UNSUPPORTED` naming the version (`design-snapshot.md`
§5.4). A snapshot names the version by number, so a version re-pinned
in place before it is frozen restores the snapshots taken before the
re-pin under the re-pinned parameters, every check of section 5.2
applying to the restored state.

Version 1's profile digest is that of the profile of section 5.4, which
holds no front-end instruction time. The model computes no result from
the instruction time, so leaving it out is the removal of a member that
decides nothing (section 6.11): the behavioural digest stays, and
version 1 means the same model to every file that names it. Neither
recordings nor snapshots hold a profile digest; they name the version
by number. Whether a build reads an older file at all is its format's
rule (`design-frontend.md` §8.1; `design-snapshot.md` §8).

The timing record's members are generated from the field table's
`timing` lines (section 5.3), so every consumer compiles against the
same types (`design-microword.md` §8). The clocked mask that
`cm2_timing_slot()` and `cm2_timing_advance_periods()` take, and the
mask of `cm2_timing_reset_pending()`, are internal interfaces whose
callers are all in libcm2, so a caller that disagrees with one fails to
compile.

## 9. Failure handling, diagnostics and debuggability

Each failure is given with its kind, what detects it, the state it
leaves and what the user sees:

- **An unsupported version or clock.** Invalid configuration, detected
  by `cm2_timing_init()`; no machine. `CM2_ERR_UNSUPPORTED`, for example
  "clock-hz 8000000 is not supported by cost model cm2-cost-1".
- **A stamp above 2^63 − 1 ns.** Invalid input, detected by
  `cm2_time_tick_ceil()`; unchanged. `CM2_ERR_INVALID` naming the stamp.
  The front end's funnel refuses such a stamp, and any whose derived
  times could pass it, before it reaches the conversion
  (`design-frontend.md` §5.2, §6.5; section 6.6). At a clock of 500 MHz
  or more, which no version supports, the same error refuses a first
  tick above 2^64 − 1 (section 6.1).
- **A tick that converts past 2^64 − 1 ns.** Bug in cm2, detected by
  `cm2_time_ns_ceil()` and `cm2_time_ns_after()`; nothing converted.
  `CM2_ERR_INTERNAL` naming the tick and the clock. No tick a run
  reaches converts past 2^63 + 13,000 ns at 7 MHz (section 6.1).
- **Tick or event-count overflow.** Bug in cm2, detected by the checked
  helpers; the process stops. `cm2_fatal()` naming the operation and its
  operands. No input reaches it: every tick count a run holds or
  computes lies within the tick bound (section 5.1), and each event
  count is at most the ticks it covers.
- **A clock-select request for another clock.** Guest action outside
  the model, detected by `cm2_timing_clock_request_ok()`; the run ends
  before the register changes. The modeled stop `clock-change` naming
  the requested code.
- **A recording of a version the build lacks.** Detected when replay
  builds the machine (`cm2_timing_init()`); nothing replayed.
  `CM2_ERR_UNSUPPORTED` naming the version; a header naming version 0
  is invalid (`design-frontend.md` §5.3).
- **A recording of another version than its machine's.** Mismatch,
  detected by `fe_replay()` before the first access, when a caller of
  the contract API built the machine itself; nothing replayed.
  `CM2_ERR_MISMATCH` naming both versions. `cm2-emu replay` builds its
  machine under the recording's version, so it never meets this.
- **A snapshot of a version the build lacks.** Detected when the restore
  builds the machine (`cm2_timing_init()`); nothing built.
  `CM2_ERR_UNSUPPORTED` naming the version; a snapshot naming version 0,
  which names no model, is `CM2_ERR_INVALID` from the identity's check
  (`design-snapshot.md` §5.4).
- **A restored next slot beyond T's bound.** Invalid input, detected by
  `cm2_timing_check_at()`; the machine is destroyed. `CM2_ERR_INVALID`
  naming both ticks.
- **A restored timing state out of range.** Invalid input, detected by
  `cm2_timing_restore()`, a saved form of the wrong length or with a
  flag byte other than 0 or 1 included; unchanged. `CM2_ERR_INVALID`
  naming the member, or `CM2_ERR_MISMATCH` naming both section counts
  for a state of another machine.
- **A bad mask or a broken precondition.** Bug in cm2, detected by
  assertions; the process stops. `cm2_fatal()` with file, line and
  message.

For debugging, the trace records each slot's start, length and clocked
mask when a sink asks for timing (`design-sequencer.md` §9), and
`cm2-dis` prints each word's CLK-CNTL, so a maintainer can follow time
by hand. Each version the build contains, with its parameters and
pinned digests (section 6.11):

| Version | Name | Parameters and digests |
|---|---|---|
| 1 | `cm2-cost-1` | frozen (section 6.11); the model of this document: refresh every 224 ticks, 8 ticks long, a quantum of 1,000,000 ns; profile digest `6b389125e2f1a32d0708570c6308fcb8a1871a359b1e511d302d3c74d8f7cb5b`; behavioural digest `5f609d7f5d5ed6de59ac9a91100d59fb968300ac8e56925aefac8ae76a812a31` |

## 10. Security

The cost model reads no file and no guest-controlled index. Its
untrusted inputs are values:

- **Timing records** come from formation, which masks every member to
  its width (`design-microword.md` invariant I3); the tick table has 16
  entries, so a 4-bit code cannot index past it, and a zero entry, an
  undefined code, never reaches the slot function because an undefined
  word never executes.
- **The clocked mask** comes from the scheduler, which forms it from
  the cores that execute, so no guest value reaches it; a mask that is
  zero or names a section the machine lacks stops through an assertion
  before any index uses it.
- **Stamps and deadlines** from the front end, and the times the FEBI
  derives from them, reach only the checked conversions, which refuse a
  stamp above 2^63 − 1 ns with a diagnostic, so no first tick passes
  the max tick; the funnel admits only stamps whose derived times stay
  at or below that bound (section 6.6).
- **Restored timing state** is parsed from its saved form into a local
  state and checked member by member before it replaces the machine's,
  its start against the max tick at the machine's clock; no `bool` is
  formed from a byte other than 0 or 1 (section 5.2).
- **A version number from a file,** a recording's header or a
  snapshot's identity row, selects a profile only through
  `cm2_timing_profile_lookup()`, which returns NULL for a number the
  build lacks, 0 among them, so no machine is built (section 9); the
  number indexes nothing.
- **Guest-driven loops** cannot make the period advance run long. Its
  work is at most one jump and two stepped periods of p slot calls per
  refresh request in the interval it covers, and the scheduler bounds
  that interval with `limit_tick`, at most the first tick of the stamp
  it advances to: the quantum or the caller's target. A loop in which no
  slot allows refresh, a wait whose every word forbids it, costs at most
  two jumps and two stepped periods whatever the limit. The max tick
  keeps every tick an advance computes within the tick bound, but it
  bounds no cost: a period that allows refresh, advanced with no
  `limit_tick`, would step through about 1.2 · 10^15 requests at 7 MHz,
  so callers bound the interval (section 6.5).

No time arithmetic can wrap silently (invariant T1). The module keeps no
secret and logs nothing. Residual risk: none beyond what the
architecture accepts; the model is deterministic and has no host input.

## 11. Verification and testing

### 11.1 Map of requirements and invariants

Each requirement or invariant is given with the tests that check it:

- **F1, T5:** conversion and visibility unit tests (section 11.2).
- **F2 to F7:** slot and shared-slot unit tests and pinned tests
  (sections 11.2, 11.4).
- **F8, T4:** the period-advance property test (section 11.3).
- **F9:** the access-cut, visibility, wait, deadline and event tests
  (section 11.2); the scheduler tests and the idle-skipping pair
  (`design-sequencer.md` §11).
- **F10:** the front-end parameter test (section 11.2); the HELLO
  quantum refusal test (`design-frontend.md` §11.2).
- **F11:** limit and EEPROM tests (section 11.2).
- **F12:** clock-select tests (section 11.2).
- **F13, T6:** `test_timing_profile_digest` and
  `test_timing_behavior_digest`, which walk the version table and need a
  pinned pair for each entry; the version-mismatch tests; the profile
  test's check, over the same table, that every entry is below 1000
  (section 11.2).
- **T1:** monotonicity and bounds in the property tests; the restore
  test of the bound on the start (section 11.2).
- **T2:** the build's import check.
- **T3:** the function signatures; review.
- **N1:** UBSan over the suite.
- **N3:** the `cm2-bench` workloads of section 12.

### 11.2 Unit tests

In `tests/test_timing.c`, run under every fast-path set by the harness:

- **Conversions.** At 7 MHz: ticks 0, 1, 6, 7, 8 and 7·10^9 to
  nanoseconds, against values computed by hand; nanoseconds 0, 35, 36,
  250 and 251 to first ticks; `cm2_time_ns_after()` at ticks 0, 1, 7 and
  14, giving 1, 36, 251 and 501. Round trips for every t below 10,000
  and for random t: `tick_ceil(ns_ceil(t))` is t when tick t falls on a
  whole nanosecond and t + 1 otherwise, and `tick_ceil(ns_after(t))` is
  always t + 1. The edges of section 6.1: at 7 MHz the stamp 2^63 − 1 ns
  converts to the max tick, 258,254,417,031,933,723, which
  `cm2_timing_max_tick()` gives too, and the stamp 2^63 ns is refused
  with `CM2_ERR_INVALID`, as it is at 1 GHz; `cm2_time_ns_after()`
  converts the max tick plus 825 ticks, the tick bound; the check of
  `cm2_time_ns_ceil()` and `cm2_time_ns_after()` refuses tick
  516,508,834,063,867,446, which no run reaches, with
  `CM2_ERR_INTERNAL`. At 1 GHz, a clock no version supports,
  `cm2_time_tick_ceil()` converts floor((2^64 − 1) / 4) ns and refuses
  the next nanosecond, whose tick passes 2^64 − 1, with
  `CM2_ERR_INVALID`. Every conversion refuses a clock of 0 Hz.
- **Slots.** Each defined CLK-CNTL code alone gives its table length; a
  new page raises 4, 5, 6 and 7 to 8 and leaves 8 to 14 unchanged;
  synchronization rounds a 5-tick slot from tick 0 to 8 and leaves a
  4-tick slot at 4; a waiting request is served after a slot that allows
  refresh and not after one that forbids it; two requests during a
  forbidding stretch merge into one; a request that arrives during the
  refresh waits for the next allowed slot; events count each case.
- **Refresh example.** Section 6.4's loop: 56 slots before the first
  refresh, then 54 slots and one refresh in every 224 ticks.
- **Sections.** `cm2_timing_init()` accepts 1, 2 and 4 sections and
  refuses 0, 3 and 5. A shared slot whose clocked sections ask for 4
  and 14 ticks lasts 14; one whose 4-tick section has NEW PAGE and
  whose other asks for 6 lasts 8; synchronization by one clocked section
  rounds the slot; a refresh waits while one clocked section forbids it;
  page faults count per section; an unclocked section's pending record,
  even one that forbids refresh or sets SYNC-CNTL, changes nothing and
  survives the slot. `cm2_timing_reset_pending()` with a mask resets
  those sections' records and no other.
- **Halted time.** `idle_until` moves `next_start` and leaves no request
  waiting; the pending records survive a halt;
  `cm2_timing_reset_pending()` sets the reset word's records and keeps
  a waiting request. `cm2_timing_reset_word_pending()` is true for every
  section after init and after `cm2_timing_reset_pending()`, and false
  once a slot makes another record pending, CLK-CNTL 8 for one.
- **The implicit limit.** With no `limit_tick` and a count of
  2^64 − 1, an advance over a period whose every slot forbids refresh,
  from a state with a request waiting and from one without, returns
  after at most two jumps and two stepped periods; every period it
  applies has its last slot beginning before the max tick, and the next
  period's would begin at or after it. From a state restored at the max
  tick plus 25, the latest start restore accepts, an advance over a
  period of 16 synchronized slots of the 14-tick code applies nothing
  and returns the state unchanged.
- **Access cut.** A slot that begins one tick before a stamp's first
  tick runs before the access, and one that begins at it after; two
  accesses fall on opposite sides of a slot exactly when its start is
  before the later stamp and at or after the earlier.
- **Visibility and waits.** A slot that begins at tick 7, 250 ns, is
  invisible to an access at 250 ns and visible at 251 ns; one that
  begins at tick 1 is visible at 36 ns. A waiting transfer completes at
  the same stamp, with the same result, as a fresh access at its
  candidate does.
- **Deadlines.** Every order of H and D: H in an earlier tick (HBUS
  expiry at H); D in an earlier tick (TIMEOUT at D); H == D (TIMEOUT at
  D); H < D within one tick (canceled at H, TIMEOUT at D, no HBUS side
  effect, the timeout condition at D); and a candidate in the tick of
  the first expiry, refused.
- **Events.** An event at E later than T but within T's first tick,
  behind a slot that spans T, runs after the access; one at E = T runs
  before it; one at a slot's start runs before the slot; the same with
  no core running.
- **Limits.** H − T for codes 0, 14 and 15 is 12,800, 192,000 and
  204,800 ns in both modes; the EEPROM write time is the profile's; and
  `cm2_cost_model_frontend()` gives version 1's reach as 1,000,000 ns,
  the larger of the two longest.
- **Front-end parameters.** `cm2_cost_model_frontend()` gives version
  1's quantum, 1,000,000 ns, with its reach; versions 0 and 2 fail with
  `CM2_ERR_UNSUPPORTED`.
- **Clock select.** Code 0 accepted at 7 MHz; codes 1, 2 and 3 stop.
- **Profile.** The newest version's `clk_ticks` equals
  `microword_clk_cntl_ticks[]` entry by entry (section 5.4). Walking the
  version table with `cm2_timing_profile_at()`: every entry's version is
  below `CM2_TIMING_RESEARCH_VERSION_MIN`, 1000, the first number
  reserved for research builds (section 6.11); no two entries share a
  number; `cm2_timing_profile_lookup()` finds each entry's version, and
  returns NULL for 0 and for a number no entry has.
- **Pinned digests.** `test_timing_profile_digest` and
  `test_timing_behavior_digest` walk the version table with
  `cm2_timing_profile_at()` and compare each entry with its pinned pair
  (section 9), so an entry with no pinned pair fails, naming its
  version, as does a pinned pair whose version the table lacks; an
  unpinned profile, an experimental one among them, cannot pass.
- **Restore.** The saved form of a state that meets every check of
  section 5.2 restores exactly, at 7 MHz one whose start is the max tick
  plus 25 among them, and `cm2_timing_save()` writes the layout of
  section 5.2 byte for byte. Each check refuses its case and leaves the
  state as it was: a saved form one byte short and one byte long; a flag
  byte of 2 in `refresh_pending` and in each record's three flags; a
  section count other than the machine's, with `CM2_ERR_MISMATCH`, also
  from a 4-section run's state whose sections 2 and 3 hold records other
  than the reset word's, restored into a 2-section machine, and from
  that form with a flag byte of 2 in a record or in `refresh_pending`, a
  code above 15, or its last byte cut off; a
  start one tick later than the max tick plus 25; an undefined and an
  out-of-range CLK-CNTL code; a record that is not the reset word's in a
  section beyond the section count; and a request waiting at a start of
  I − 1 ticks, while the same request at a start of I restores.

### 11.3 Property tests

- **Period advance against stepping** (invariant T4). For random
  machines of 1, 2 and 4 sections, random nonzero masks, random periods
  of 1 to 16 records per clocked section (random codes from the defined
  set, random refresh, synchronization and new-page bits), random
  pending records in the unclocked sections, random starting ticks,
  random refresh states and counts up to 10^5 periods, and random
  limits: `cm2_timing_advance_periods()` and a loop of
  `cm2_timing_slot()` give equal states, period counts and events.
  Always included: every slot forbidding refresh for 2 · 10^5 periods,
  from a state with no request waiting and from one with a request
  waiting, where requests merge for the whole run and the advance jumps
  with a request waiting; a limit inside the first period; a period that
  ends exactly at a request; a period with a synchronized slot started
  from each of the four phases, whose first period may differ in length
  from the later ones; and a period without one whose lengths sum to no
  multiple of 4, whose phase changes from period to period while its
  lengths stay the same.
- **Forbidding periods against stepping** (invariant T4). Random
  periods whose every slot forbids refresh over the clocked sections,
  while unclocked sections may allow it, from states with and without
  a request waiting, with counts up to 2 · 10^5 periods and random
  limits or none: the two give equal states, period counts and events.
- **Monotonicity and bounds.** Over random record sequences, every slot
  lasts 4 to 25 ticks and `next_start` never decreases.

### 11.4 Pinned tests

Each cites its source:

- the CLK-CNTL table of companion §3.8 (rev-4-uwdefs);
- the 8-tick page fault (IMP p. 19);
- the overhead of the refresh model, 8/224, against IMP's 3.5%;
- TMC's 1991 clock test: for N in (4 5 6 7 8 9 10 11 14), 4,000 slots
  of N ticks that allow refresh, counted in real-time mode, give T
  within N × 1000 + 2R − 16 to N × 1000 + 3R + 16, where R is the
  refresh count of the same run in refresh mode (research survey §33,
  findings 10 and 11);
- 4 ticks per CM clock period (manual §9.1);
- the bit-serial add loop of companion §3.13 costs 15 ticks per bit on
  one page and 23 on two (manual §9.1's estimate), with the slot
  function over the loop's synthetic records.

### 11.5 Sanitizers

The module is pure arithmetic over its arguments. `make check-ubsan`
covers its overflow checks and shifts; `make check-asan` covers the
property tests' arrays. It shares no state between threads.

## 12. Performance

*Cost model.* The slot function is a table lookup and two comparisons
per clocked section and a few additions: a handful of nanoseconds for
up to four sections (estimate). It runs once per microcycle, against a
sequencer step of tens of nanoseconds and an array step of about 345 ns
to 2 µs on one thread (`design-array.md` §12.1; host measurements §21),
so it is not on the critical path. The
period advance costs a constant plus at most 2p slot calls per refresh
request, and a constant plus at most 2p slot calls in all when no slot
of the period allows refresh (section 6.5).

*Budgets* (N3): the slot function 5 ns; the period advance 20 ns per
request passed plus 50 ns per call. At 7 MHz an idle modeled second has
125,000 requests, so skipping it costs about 2.5 ms of host time within
budget, 400 times faster than real time (estimate from the budgets).

*Benchmarks.* `cm2-bench timing-slot` times `cm2_timing_slot()` over a
recorded mix of records from a synthetic loop; `cm2-bench timing-period`
times the period advance over one modeled second of the blinking
display's three-word wait (`design-sequencer.md` §6.9). Each reports
nanoseconds per slot or per request with host, compiler, flags and
workload, against the slot loop as the baseline, the median of five
runs, as `design-array.md` §12.4 reports its workloads.

## 13. Portability

The module uses `<stdint.h>` arithmetic only: no floating point, no
`__int128`, no platform call. The conversions split products by
quotient and remainder so that they fit 64 bits on every host. Nothing
here touches `src/platform/`.

## 14. Dependencies

No new dependency. The module uses the generated tick table and the
configuration's clock, both already in the tree.

## 15. Alternatives considered

**Nanoseconds as the machine's unit.** Count machine time in
nanoseconds, as the front end does. A tick is 35.714 ns at 7 MHz, so
every slot length would be rounded, and the rounding would accumulate
or need a fractional carry, which is a tick counter in disguise. Ticks
are what the clock state machine counts; nanoseconds are a view of them.

**A common unit fine enough for both.** Count in units of
1 / (4 · F · 10^9 / gcd(4 · F, 10^9)) s, in which both a tick and a
nanosecond are whole numbers (250 and 7 units at 7 MHz). It removes the
conversions but makes the unit depend on the configured clock, so a
recorded stamp would mean different times under different clocks, and
every interface would carry a unit no one reads directly. Two units with
two exact conversions are simpler to state and test.

**Charging the cost at array execution.** Let the array side charge
each bundle's time as it executes, from the timing record it carries.
Time would then wait for the array: the sequencer needs the start time
of its own slots to decide whether a front-end access comes before a
slot (the access cut) and to read the performance monitor, so it would
have to drain the array at every step, which removes run-ahead. Because
time depends only on the sequencer's records (design D17), the sequencer
can time each slot when it issues the word.

**A timeline per section.** Give each section its own next start and
pending records, and time each partition's words on its own, as real
partitions time them. The array numbers its cycles, the inference
record and the traces by one issue count, and regrouping would merge
and split timelines by a rule no source gives; `design-partitions.md`
§15 weighs it. The shared slot of section 6.7 keeps one timeline, and
its coupling of independent partitions is a stated limitation.

**A refresh per fixed number of cycles.** Insert a refresh every k
microcycles instead of on a time schedule. It would make the period
advance trivial, but refresh requests come from the Nexus on its own
clock (SEQSCH sheets 20, 42), not from the sequencer's cycle count, and a
program of long cycles would get fewer refreshes per second than one of
short cycles, which the DRAMs would not tolerate. The time schedule is
the hardware's structure; its period advance costs a step per request.

**Recording each cost-model reading as a registry inference.** Give
each labelled reading of this document a registry entry, recorded when
exercised. Every run exercises the tick table, the refresh rule and the
synchronization rule from its first slots, so the record would name all
of them at cycle 0 and strict mode would stop every run at its first
slot, which tells the user nothing the version does not. The version
records the dependence once per result, which is what design §11.3
provides.

**Events compared in ticks.** Round each FEBI event's stamp to its first
tick and compare everything in ticks. An event later than an access but
within the access's first tick would then run before the access, which
would see an EEPROM write complete before its time. Keeping each event's
nanosecond stamp costs one comparison per event (section 6.6).

**A page-fault increment instead of a maximum.** Add 4 ticks to a
faulting slot. IMP's sentence gives the faulting read's total, 8 ticks,
and the manual's 23-tick estimate for a two-page add follows from the
maximum; an increment would give 27. Either is a labelled reading; the
maximum is the one the sources' numbers fit.

**The front end's instruction time in the profile.** Keep N in each
version's profile, print it from `cm2-emu config`, and refuse a HELLO
whose nonzero instruction time is another, so that a result's version
names the rate of the front end that made it. The rate already has a
home in the launcher's entry for the front-end machine, which sets
QEMU's `-icount` shift (`design-frontend.md` §5.7), so the fact would be
stored twice and kept equal by a cross-check test and a refusal at
HELLO. The version would still be an unreliable label for it: the
machine computes nothing from N, so a run at another rate gives a
recording under the same version that replays exactly, as research
survey §63's runs at 32 and 64 ns did under version 1. And a frozen
version would pin a property of the front end, so a change of front-end
machine would need a new cost-model version though no slot changed.
Each recording's header holds the rate the front end reported instead
(`design-frontend.md` §5.3).

**A new version for the profile without the instruction time.** Make
the profile of section 5.4 version 2 and keep version 1 beside it, with
its N. The two would differ in no result, so two numbers would name one
model, every comparison between a version 1 result and a version 2 run
would fail for no difference, and the build would carry a profile whose
extra member nothing reads. Removing a member that decides nothing
re-pins version 1's profile digest instead (section 6.11).

## 16. Risks and open questions

### 16.1 Risks

Each risk is given with its likelihood, its impact and its mitigation:

- **The tick table differs from the clock state machine's program.**
  Medium likelihood; medium impact: every modeled time and the timers
  programs read are off by the error. The table is TMC's documentation;
  a calibration against the published costs (`docs/plan.md`) follows
  the version rule of section 6.11. `cmverify`'s clock calibration does
  not check the table: it measures only the real-time count rate
  (research survey §54, finding 1).
- **The refresh interval or cost is wrong.** Medium likelihood; low
  impact: a few percent of time. Labelled; TMC's clock test bounds the
  cost to 8 to 12 ticks (research survey §33, finding 11), and a
  calibration against measured loops follows the version rule of
  section 6.11.
- **The quantum makes gate FR fail.** Medium likelihood; medium impact:
  QEMU's console waits too long. A shorter quantum, under the version
  rule of section 6.11 (section 6.8).
- **The period advance departs from stepping.** Low likelihood; high
  impact: idle skipping changes modeled time. Invariant T4's property
  test, and the idle-skipping pair at every FEBI access (design §12.1).
- **The shared slot stretches an independent partition's time.**
  Certain where partitions run words of different lengths; medium
  impact: a partition's modeled time depends on its neighbour's words.
  Stated as a limitation; `design-partitions.md` §6.8 and §15 weigh it.

### 16.2 Labelled readings of this version

These are not registry entries (section 1, decisions); the version
records them. Each is given with the section that applies it, its
evidence and what would settle it:

- **Tick counts per CLK-CNTL code** (6.3). *Evidence:* the rev-4-uwdefs
  table; TMC's 1991 clock test, which expects the table's ticks for nine
  codes (research survey §33, finding 10); IMP p. 19 disagrees.
  *Settled by:* the clock FPLS program.
- **A write lasts its word's CLK-CNTL** (6.3). *Evidence:* SEQSCH sheet
  20, which supports the reading but does not settle it: no input of
  the clock state machine carries the opcode or a write enable, three
  inputs have no net drawn, and the program is not drawn (research
  survey §27, finding 7; manual §22, question 22). *Settled by:* the
  FPLS program, or the 1991 board's drawing of the undrawn inputs.
- **A page fault raises a slot to 8 ticks, as a maximum** (6.3).
  *Evidence:* IMP p. 19; manual §9.1's estimate. *Settled by:* timed
  loops on two pages.
- **SYNC-CNTL ends the slot on the next LS edge** (6.3). *Evidence:*
  rev-4-uwdefs SYNC CNTL; on SEQSCH sheet 20 the registered bit is ORed
  with the low-speed clock, which also enters the clock state machine
  directly (research survey §27, finding 7). *Settled by:* the FPLS
  program.
- **Trap cycles are not lengthened** (6.3). *Evidence:* COMP TRAP enters
  the FPLS, effect undrawn. *Settled by:* the FPLS program.
- **Refresh every 224 ticks, 8 ticks long, requests merged** (6.4).
  *Evidence:* IMP p. 19's 3.5% and 4-or-8 ticks; TMC's 1991 clock test,
  which admits 8 to 12 ticks per refresh (research survey §33, finding
  11). *Settled by:* the
  Nexus refresh logic; the refresh-count mode of the performance monitor
  on a machine.
- **Refreshes continue while the sequencer stops** (6.6). *Evidence:*
  DRAMs need refresh. *Settled by:* the FPLS program.
- **A slot that several cores share** (6.7) lasts as long as the
  longest of their records, ends on an LS edge when any of them sets
  SYNC-CNTL, and is followed by refresh when all allow it. *Evidence:*
  every sequencer's clock state machine runs on the Nexus's clocks
  (SEQSCH sheets 20, 42), and ganged sequencers are inferred to step
  together (manual §3.2); `design-partitions.md` §6.8. *Settled by:* the
  Nexus drawing and the clock state machine's program.
- **A slot's effects are visible from the first whole nanosecond after
  its start, and sampled at its start** (6.6). *Evidence:* none: the
  model's cut; the board's flag timing within a cycle is undrawn.
  *Settled by:* the FIFO flag PALs (`design-febi.md` U3).
- **Quantum 1 ms** (6.8). *Evidence:* the trade-off between delivery
  delay and overhead. *Settled by:* gate FR.
- **HBUS limit (c + 1) · 12.8 µs** (6.10). *Evidence:* none; bounded by
  the 600MP timer. *Settled by:* a FEBI drawing or timed capture.
- **Acknowledged HBUS transfers add no fixed delay; synchronous and
  asynchronous modes alike** (6.10). *Evidence:* none (manual §22,
  question 6). *Settled by:* a FEBI drawing or timed capture.
- **EEPROM write 1 ms** (6.10). *Evidence:* none; the writer waits for
  not-busy. *Settled by:* the AT28C17 data sheet.

### 16.3 Open questions

1. **The real-time rate of the performance monitor.** The model counts
   one per LS edge, every 4 ticks, 143 ns on a 7 MHz CM-2;
   rev-4-uwdefs's 125 ns is 4 ticks at 8 MHz (manual §9.1). IMP gives
   500 ns. TMC's 1991 clock test expects the documentation's rate
   (research survey §33, finding 10).
   *Recommended:* keep the documentation's rate, labelled in
   `design-sequencer.md`. `cmverify`'s clock calibration divides the
   real-time count by the front end's elapsed time and rounds to
   0.5 MHz (manual §18; research survey §54, finding 1). Its recorded
   7.00 MHz [RN611 p. 31] rules out IMP's 500 ns, which would read
   2.00, and a count on every tick, which would read 28 or more,
   whatever that machine's clock; it fits one count per LS edge if the
   machine ran at 7 MHz, which RN611 does not state (an inference).
   The user's guide's unrounded 7.04633 MHz [UG61 p. 104], from a
   routine not identified, is a second source that agrees if it was
   computed the same way (research survey §54, addendum).
   Settled by the PM clock state machine's program.
2. **Whether a halted sequencer's DRAMs are refreshed.** It is
   observable: if refresh stopped with the sequencer, the requests that
   arrive while it is halted would merge into one waiting request,
   served after the first slot after RUN that allows refresh, which
   would delay the slots after it by the refresh's 8 ticks. The model
   serves them while halted, so no request waits on resuming.
   *Recommended:* keep the reading, since DRAMs that went unrefreshed
   while the host held the sequencer would lose their contents; revisit
   if a source shows refresh suspended while stopped.
3. **Whether a refresh ends on an LS edge.** TMC's 1991 clock test
   admits two to three real-time counts per refresh (research survey
   §33, finding 11). An 8-tick refresh gives exactly two, the band's
   lower edge, which the model gives; an 8-tick refresh followed by
   alignment to the next LS edge also falls in the band, and would add
   up to 3 ticks after a refresh that ends between two edges. Which one
   the hardware does is open. *Recommended:* keep W = 8 without
   alignment, the simpler reading the test admits. Settled by the clock
   state machine's program, or by the clock test's real-time counts on
   a machine whose refreshes end between LS edges.

## 17. References

cm2's own documents:

- [design.md](design.md): §1.2, §1.3, §8.3, §9.4, §10.2, §10.4, §11,
  §12.1, §15 (D9, D17, D28, D30).
- [design-microword.md](design-microword.md): §5.2, §5.3, §5.5, §6.5,
  §7.4, §8.
- [design-sequencer.md](design-sequencer.md): §5.1, §5.6, §6.2, §6.5,
  §6.7, §6.9, §6.12, §6.13, §7.2, §9, §11.
- [design-febi.md](design-febi.md): §1.3, §5.5, §6.1, §7.1, §7.2, §8.3,
  §16.3.
- [design-partitions.md](design-partitions.md): §5.5, §6.2, §6.8,
  §6.10, §15.
- [design-frontend.md](design-frontend.md): §5.1, §5.2, §5.3, §5.7,
  §6.3, §6.5, §6.6, §7.1, §7.4, §8.1, §12.1, §12.2, §17.1.
- [design-snapshot.md](design-snapshot.md): §5.4, §8.
- [design-array.md](design-array.md): §1.3, §12.1, §12.4.
- [cm2-manual.md](cm2-manual.md): §3.2, §3.3, §5.3, §5.4, §9.1, §9.2,
  §9.3, §10.2, §18, §22 (questions 6 and 22).
- [cm2-manual-microcode.md](cm2-manual-microcode.md), the companion:
  §2.5, §3.8, §3.13.
- [evidence-map.md](evidence-map.md): §9.
- [research-survey.md](research-survey.md): §16.3 (finding 26), §27
  (finding 7), §31, §33 (findings 10 and 11), §48, §54 (finding 1 and
  its addendum), §63.
- [research-methods.md](research-methods.md): §1.

Historical sources, as the manual identifies them:

- [SEQSCH] TMC, CM-2 sequencer board schematics, rev 4, 1987, archive.org
  item thinkingmachines00unse_0, SHA-256
  `e6df0ee2f60df9a2fc46ef449ce6529449acf4072e4a3a24afc4b514cc4273e7`:
  sheet 20 (clock circuits: the clock state machine U334 and its inputs,
  the refresh-request flip-flops), as research survey §27 reads it;
  sheets 27, 29, 42.
- [IMP] TMC, *Internal Macroinstruction Procedures (IMPs) Reference
  Manual*, version 5.2, September 1989, p. 19 (cycle lengths, page
  faults, refresh) and pp. 19-20 (the performance monitor).
- [rev-4-uwdefs] ARC611 `cm-optional/uc-assembler/beta/f6101/rev-4-uwdefs-ram`,
  the CLK CNTL, REF CNTL, SYNC CNTL and PERF MON fields, as the manual
  cites it.
- [RN611] TMC, *CMOST Version 6.1.1 Release Notes*, March 1992, p. 12
  (the CM-2's 7 MHz clock).
- ARC611 `patch/paris/f6104/ucode-timing-patch.lisp` and ARC61 tape 2
  `cmis/uc/f6101/mi-ia.lisp`, as the manual and companion cite them.

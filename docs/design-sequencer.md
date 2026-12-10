# Sequencer design

The sequencer is the CM-2's microprogrammed control processor: it reads
macroinstructions from its input FIFO, runs Thinking Machines' microcode
one 128-bit microword per cycle, answers through its output FIFO, and in
every cycle drives one nanoinstruction and one memory address into its
section of the array (companion §1-§4). This document specifies cm2's
model of it: the microword interpreter with every field, the control
store with its predecoded copy and content hash, the input and output
FIFOs and the interface through which the FEBI pushes and pops their
words, MADDR and bounds checking, traps and error conditions, modeled
stops, how each sequencer forms its section's part of the cycle bundle
and drives the array through the one nanoinstruction interface, run-ahead
against lockstep, idle and active skipping, the scheduler that advances
the machine to a front-end time, the native API, and `cm2-emu boot`, the
native loader. The key idea is that each sequencer is a pure next-state
function of committed state, its decoded word and the array samples its
word takes, whose every effect outside itself leaves through one effects
record; the scheduler applies those records in a fixed order, and every
fast path (the predecoded store, run-ahead, idle and active skipping) is
defined as equal to calling that function once per cycle.

Decisions every reader must know:

- **One core per sequencer.** A core is one sequencer's registers,
  control store, scratch RAM and FIFOs. The machine has one core for each
  configured sequencer, 1, 2 or 4, and core x drives section x. Every
  slot runs every running core once from committed state, and the bundle
  carries the mask of the sections whose cores executed, so a section
  whose sequencer runs no slot is not clocked. R0 groups the cores: a
  host operation acts on one whole group, which the sequencer resolves
  from the route the Nexus derives, and the members of a group stay in
  step, with equal FIFO lines and a pending output word on all or none,
  or the machine stops with `gang-skew`
  (`design-partitions.md`). A machine of one sequencer is the group of
  one and has no case of its own (sections 6.10, 7.2).
- **Two phases and one way out.** A core computes a slot into a
  next-state delta and an effects record and touches nothing else; commit
  applies both. Compute reads the machine through `const` views, the slot
  environment and the memories, so it has nothing it could write. The
  bundle, FIFO pops and pushes, the holding register's refill,
  scratch-RAM writes, changes of the lines the FEBI reads, marks and
  stops all leave through the effects record, so the interpreter has no
  other way to change anything (invariants S2, S3).
- **The bundle carries the twenty MADDR lines.** The sequencer applies
  the memory-size code's rearrangement when it loads MADDR, as the
  board's MADDR PALs do (manual §5.3; SEQSCH sheet 29), and each section
  record's `maddr` holds the twenty lines the boards receive. The array
  maps lines to cells by the board wiring, and SPRINT's per-node
  addresses reach memory on the same lines, so no memory size is refused
  and the probe of cold boot answers as the hardware does (section 6.7).
- **FIFOs by query and commit, ordered by time.** Each FIFO holds 512
  words in its chips; the input side adds the holding register the
  microcode reads. The FEBI reaches the sequencer only through one
  header of shared types, `src/seq/seq_port.h`. It reads committed lines
  and capacity, each value with its own provenance, and pushes or pops
  only an operation that succeeds, so a canceled transfer leaves nothing
  behind. A host operation and a microword's operation never coincide:
  the cost model's access cut puts every host operation between two
  slots, and a slot's effects are visible to the host from the first
  whole nanosecond after the slot's start (`design-timing.md` §6.6;
  section 5.6).
- **Traps are decided in one slot and imposed on the next.** The trap
  logic takes its sources in slot c and replaces the sequencing of the
  word executing in slot c+1 with a jump to the vector; that word's
  other fields execute. A composite error outranks the forced trap,
  which outranks a host request; vectors 0 and 3 disable traps and keep
  RUN; errors other than a microword's parity reach the trap logic
  through the Nexus a slot later, as the OR of the composite errors of
  the core's group (section 6.8).
- **Samples go through the array's one accessor, once a slot is sure to
  commit.** A word that samples a sense output observes the array at its
  own slot. A slot computes first without its samples and takes them
  only when no core stops and every group stays in step, so a slot that
  stops samples nothing, and every inference a sample records belongs
  to a slot that commits (sections 6.1, 6.14).
- **The error latch samples only an asserted line.** Every slot a core
  executes latches its section's error lines, those of the section's
  third-last bundle, whatever the masks, because status register 1
  latches every error. The scheduler inspects the lines only when one of
  the section's last three bundles carries the array's `may_raise_error`
  mark, and samples them only when one of those bundles asserted a line,
  a fact of the issued bundles; otherwise the slot latches zero, the
  value the sample would read, and takes no sample. The marks depend on
  how far run-ahead has got, so they decide when the array runs and
  nothing else: the samples, the array trace and idle skipping are the
  same with run-ahead on and off (section 6.14, invariant S5).
- **A core that stops takes a halt sample.** Every change of a core's
  registers or memories belongs to one commit batch: the changes one
  slot, one host operation on its whole group, one skip or one restore
  makes, which open explicitly before the first of them. Every batch
  ends in one stop transition, which compares each core's run state
  before and after it and checks the relations between registers and
  memories; for every core that stopped running, whatever stopped it,
  the transition samples the error lines its section holds pending, and
  the array records `halted-section-unclocked` when one is. Restore ends
  in the same transition, counting every core as running before it, so
  the record covers a restored halt too. That one record covers every
  later result that rests on the pending line, a host's read of status
  register 1, the host's exception, a gang's NEXUS ERROR and the core's
  own latches when it runs again, and none of them records it again
  (section 6.14).
- **A bundle that can stop is drained at once.** The scheduler drains a
  bundle marked `may_stop` at the end of the slot that issued it, before
  anything else runs, and the reference path drains every bundle at
  that point, so a stop the array raises leaves the machine where
  lockstep leaves it (section 6.14).
- **Marks travel with the bundle.** Every inference that the execution
  of a word rests on is a bit of the section record's `seq_marks`, which
  the array records when it executes the bundle, so the record and
  strict-mode stops are those of lockstep and an array trace shows every
  entry. Readings that a host access rests on travel to the FEBI as
  provenance bits of the prepared operation, and the FEBI records them
  through the array when the access uses them, after the bundles issued
  before the access, which the array's recorder drains first (sections
  6.13, 7.2).
- **Idle skipping covers counted waits.** After one observed period of
  at most 32 slots whose bundles are idle and whose only effects are on
  the cores themselves, the scheduler skips as many further periods as
  provably repeat it: everything a slot reads repeats but for at most
  one register that counts by one and the performance monitor's count,
  and the first period that would exit is computed in closed form; the
  count advances through the one function that counts a stepped slot's
  events. A summary lives only while the slots stepped after it follow
  its log with no effect but their bundles, and each application first
  compares the environment with the head's again, since following the
  log does not prove that a period acted as the observed one. Which
  words read the counter, and which records depend on the ALU's output,
  are derived from the field table, never listed. The blinking display's counted wait is such a
  loop, so an idle modeled second after cold boot costs about one jump
  and one stepped period per refresh request, not a step per microcycle
  (section 6.9). One core's backward branch names a head, so sequencers
  of groups of their own are skipped while they wait out of phase.
- **Active skipping covers the display's scans.** A loop whose bundles
  are active but leave the array as they find it, the blinking
  display's address scan over rows that hold zero among them, is
  applied period by period without stepping. One period runs on the
  reference path while the array audits it; when the audit finds it
  quiet and the period changed one register per core, each further
  period is evaluated from the log: the slots that read the varying
  register, or that run while the MADDR lines differ, are computed
  again by `seq_compute()` and compared in full with the observed
  slots, the rest are the observed slots by construction, and a record
  whose lines differ passes only when the array's row match finds that
  its row holds what the observed row held. No list of what a word may
  do decides it. A summary has one use and serves only the advance that
  made it. A strobe fails the array's owner test, so active skipping
  ends before every strobe, which runs on the normal path (section
  6.17; design D32).
- **Unknown control is a modeled stop.** Reading the diagnostics
  register, a memory-size code no source defines, the top of an empty
  stack used as an address, a branch on a RAM shift end that no shift
  set, a host access to the control store while the sequencer runs, a
  write that would drive the sequencer EEPROM (a write of register 3,
  or one that sets register 2's bit 11), a slot or an R0 write that
  would leave a gang's FIFO lines unequal: each stops with a
  diagnostic, never a guess (section 6.15).
- **One stop record for the machine.** A run ends in at most one modeled
  stop, whatever subsystem raised it, and the machine keeps it in one
  record whose code names that subsystem and its reason; recordings
  carry the code, so every subsystem's reasons keep their values for
  good (design D26; section 9).
- **An unknown control store draws a warning.** Whenever a core runs
  after its store was written, the store's digest is looked up among the
  known builds; an unknown digest, or a known layout that contradicts the
  configured FPUs, draws a warning that names the digest, and the run
  goes on, as a real CM-2 runs what it is given. The strict switch
  refuses such a store, the strict form of design §1.3's input policy:
  the run stops with `unknown-control-store` before the store executes
  (section 6.11).
- **The microcode is the only sequencer** (design D4). The native API
  issues a macroinstruction by writing its FIFO words, with the dispatch
  code taken from the user's symbol file at run time; `cm2-emu boot`
  downloads an image through the FEBI's control-store registers as the
  loader does
  (sections 7.3, 7.4).

## 1. Context

### 1.1 The problem

The architecture fixes the sequencer's place and its contracts: it is the
only producer of microcode-driven bundles (design §4.1), it learns about
the array only through sense outputs (design §4.2), it runs the original
microcode and nothing else (design §8.3, D4), it reports a quiescence
horizon for idle skipping (design §3), and it computes its next state
before any component commits (design D15). `design-microword.md`
specifies the field table, the decoded word, its faults and the
formation of each section's record from a decoded word and a datapath
view. `design-array.md` specifies what the array does with records, the
draining accessor and the marks. `design-timing.md` specifies time.
`design-febi.md` specifies the register block through which the front
end reaches the sequencer's FIFOs and registers. This document is the
piece in the middle: what each field does, how a cycle proceeds, what
the FIFOs and host registers are, how traps and errors work, how the
machine is advanced to a front-end time, and how all of it stays equal
to stepping when it runs fast.

Three things make it more than a transcription of the companion:

- **The sources leave gaps in control.** The PAL equations of the trap
  logic, the FIFO flags, the shift ends and the bounds checkers are not
  drawn (companion §2.6, §2.8, §2.10, §4.7). Each gap is a labelled
  reading or a modeled stop (design §1.2).
- **Bit-exactness against four fast paths.** Run-ahead, idle skipping,
  active skipping and the predecoded store must give, at every FEBI
  access, the results of lockstep stepping, modeled time included (plan
  Stage 3 criterion 5; design §12.1).
- **Everything a guest controls is untrusted.** Microcode images,
  control-store words a guest writes, FIFO words and host register
  values reach the interpreter; none may cause host undefined behavior
  (design §2.4; plan Stage 3 criterion 6).

### 1.2 Where it sits

```text
     front end (QEMU, replay, native API)
                 |  fe_access(), fe_yield()      design-frontend.md
                 v
     FEBI units, HBUS, Nexus and its route       design-febi.md,
                 |                                design-partitions.md
                 |  host registers: UCSR0, UCSR1, UCCSA, UCCSD, regs 2, 3
                 |  FIFO: push (input), pop (output); lines; capacity
                 |  each operation names its host; the group follows
                 v
  +-------------------------------------------------------------------+
  | sequencer (this document): one core per sequencer                 |
  |  control store: raw words + decoded copy, one write funnel        |
  |  core: 2910 sequencer, 2901 ALU, buses, MADDR, bounds, scratch,   |
  |        FIFOs, traps, odd, page mode, performance monitor          |
  |  slot: gather inputs -> compute -> effects -> commit              |
  |  formation (design-microword.md) -> section record + timing record|
  +-------------------------------------------------------------------+
        |  cm2_array_issue(), cm2_array_repeat()       |  timing records
        |  cm2_array_observe(), cm2_array_sample()     v  and the mask
        |  cm2_array_audit_*(), cm2_array_quiet_*()
        v                                     cost model (design-timing.md)
     array side (design-array.md)
```

| design.md | Refined here |
|---|---|
| §1.2 gaps; inferences | the readings and stops (sections 6.15, 16.2) |
| §1.3 control-store identity | the content hash and known contents (6.11) |
| §2.4 guest-derived indices | the core's indices and budgets (sections 10, 5) |
| §3 two phases; quiescence | the slot (6.1), idle skipping (6.9), active skipping (6.17) |
| §4.1 the bundle | the core's section record and the mask (6.1) |
| §4.2 sense outputs, errors | samples, the error latch, `may_stop` (6.14) |
| §5.2 address reduction | the MADDR lines (section 6.7) |
| §8 the sequencer | everything in sections 5 and 6 |
| §9.2 Nexus | the core's side of the Nexus signals (6.10) |
| §9.3 native API | section 7.3 |
| §11.2 one timeline | the scheduler (section 6.12) |
| §12.1 engine pairs | run-ahead, idle and active skipping (section 11.4) |
| §15 D32 active skipping | eligibility, evaluation, application and lifetime (6.17) |

The route, the groups, the combined lines and the in-step rule for gangs
that design §9.2 points to are `design-partitions.md`'s; this document
gives the cores they act on.

### 1.3 Terms

- **Core.** One sequencer's state and its model: the state of section
  5.1 with its control store, scratch RAM and FIFOs. Core x models the
  sequencer on Nexus sequencer port x.
- **Section.** The chips one core drives, and that core (manual §3.2);
  section x is core x's.
- **Running.** A core is running when it is neither halted, nor held at
  a breakpoint, nor held in reset (section 6.5).
- **Slot.** One microcycle of modeled time: every running core executes
  one word, and the array executes the bundle of the previous slot
  (`design-timing.md` §1.3). Slot k is the slot of the words issued in
  cycle k, the array's issue numbering (`design-array.md` §1.3). A slot
  exists when some core runs.
- **Clocked mask.** The bundle's `clocked` member: bit x is set when
  core x executes a word in the slot, so section x changes only in
  bundles its own core issues (`design-partitions.md` §5.5).
- **Group, route.** The cores one host's writes reach, as R0's write
  ports group them, and the function of committed R0 that gives every
  group, each host's write group and each host's read source
  (`design-partitions.md` §1.3, §5.2). A core alone in its group is the
  group of one.
- **Committed state.** A core's state as it stands between slots. Every
  value a slot reads comes from committed state or from the slot's
  inputs; every value it writes is committed at the slot's commit, its
  fourth phase (section 6.1), which observers outside the core see from
  the first whole nanosecond after the slot's start (section 6.12).
- **Inputs.** What a core reads from outside itself in a slot: the lines
  the Nexus combines over its group, host-written UCSR0 bits, the timing
  codes of the slot, and the array samples its word and its error latch
  need, which the scheduler takes between the slot's two passes (section
  6.1).
- **Error latch.** Status register 1's bits 1 and 2, which every slot a
  core executes loads with its section's CM error lines, those of the
  third-last bundle that clocked the section (section 6.14).
- **Pending error line.** An error line that one of a section's last
  three bundles asserted: the next three values of the section's error
  latch come from those bundles.
- **Error marks.** The array's `may_raise_error` marks of the last three
  bundles that clocked a section, which the scheduler keeps for each
  section (section 6.14).
- **Error inspection.** A look for a pending error line in a section:
  observing the array and reading the error lines of the section's last
  three bundles through `cm2_array_read()`, which records nothing. A
  slot makes one when its section's error marks call for it (section
  6.14).
- **Error sample.** A sample of a section's error lines through
  `cm2_array_sample()`, which records `error-sense-path`. A slot takes
  one only when its inspection finds a pending error line (section
  6.14).
- **Halt sample.** The sample of the error lines a section holds
  pending, which the stop transition takes through `cm2_array_sample()`
  whenever the section's core stops running; the array records
  `halted-section-unclocked` when a line is pending (section 6.14).
- **Commit batch.** The changes to cores' registers and memories that
  one stop transition covers: one slot's commits, one host operation's
  commits on every member of its group, one skip, or one restore. It
  opens before its first change, recording which cores run and which
  must commit in it; its end checks that each did, once in any batch
  but a restore's, and its stop transition ends it (section 7.1).
- **Host generation.** A count of the host commits and R0 commits the
  machine has made: each advances it by one, and no slot does. A host
  operation's identity is the value its commit advances the count to,
  and a preparation's epoch is the next slot's start tick plus the count
  (section 7.2).
- **Stop transition.** A core's change from running to not running. It
  takes effect where the commit batch that caused it ends: in
  `seq_commit_end()` for a slot, a host operation or a skip, whatever
  caused it, and in `seq_restore_state()` for a restore, which counts
  every core as running before it (section 6.5).
- **Delta.** The next-state values a slot computes, applied at commit.
- **Effects record.** Everything a slot does outside its core: the
  section record and timing record, FIFO operations, scratch-RAM writes,
  a change of the core's lines, marks, a stop, a trap decision (section
  5.5).
- **Host register.** A sequencer register the front end reaches through
  the FEBI and the Nexus: UCSR0, UCSR1, UCSR2 (absent on the CM-2), the
  control-store address and data registers UCCSA and UCCSD, and through
  UCCSA's register mode the configuration register 2 and the EEPROM
  interface register 3 (manual §10.2, §10.3).
- **Lines.** The FIFO and status signals a core exports to the Nexus and
  the FEBI (section 5.6), and, for MADDR, the twenty address lines the
  board drives to the processor boards (section 6.7).
- **Holding register.** The input FIFO's head word, prefetched from the
  chips into registers the D bus reads (companion §2.10).
- **Period.** A run of at most `CM2_ARRAY_PERIOD_MAX` (32) slots after
  which every running core returns to the micro-address it began at
  (section 6.9).
- **Idle summary, active summary.** What the skipper keeps of one
  observed period to apply further periods: in closed form, for a loop
  of idle bundles with one counting register (section 6.9), or by
  evaluation, for a loop whose array work is quiet (section 6.17).
- **Varying register.** In an active summary, the one register of a
  core's register file whose value differs from period to period
  (section 6.17).
- **Quiet.** Of a window of bundles: every cycle passes the array's
  owner test, so no owner but the chips and the memory port acts; no
  commit of it changes an element of the array's canonical state but
  the counters and the sense pipelines; and it leaves every sense
  pipeline with the form it began with, its last three outputs in the
  same order of time and its read-data register (`design-array.md`
  §§5.6, 6.17).
- **Row match.** The array's pure test of whether a copy of a quiet
  window's bundle whose MADDR lines differ executes as the bundle did:
  the rows the two sets of lines reach hold the same (`design-array.md`
  §6.17).
- **Reset word.** What the first slot after a reset executes: a jump to
  address 0 that empties the stack and changes nothing else
  (section 6.5).

### 1.4 What it builds on

- The bundle types and `CM2_ARRAY_MAX_SECTIONS` (`include/cm2/bundle.h:39,
  47-75`), generated from the field table with the members of
  `design-microword.md` §5.2.
- The array's interface: `cm2_array_issue()` (`include/cm2/array.h:429`),
  `cm2_array_repeat()` (`:460`), `cm2_array_observe()` (`:470`),
  `cm2_array_sample()` (`:478`) and the marks of `cm2_array_issued_t`
  (`:112-117`), with the contracts of `design-array.md` §7.1 and §7.3;
  and the audit and the quiet repeat that active skipping needs, which
  `design-array.md` §6.17 and §7.1 specify.
- The inference registry and its one writer, `cm2_inference_exercise()`
  (`include/cm2/inference.h:178`), and lookup by name,
  `cm2_inference_by_name()` (`include/cm2/inference.h:167`).
- The fast-path registry (`include/cm2/fastpath.h:37-45`) and the harness
  that runs every test under every fast-path set (`tests/harness.h`).
- The configuration model (`include/cm2/config.h:86-99`), the resource
  budget (`include/cm2/budget.h:56`), the status interface
  (`include/cm2/error.h:27-38`) and `cm2_fatal()` for bugs in cm2
  (`src/core/internal.h:18`).
- Input identity: `cm2_input_load()`, `cm2_input_unknown_warning()` and
  `cm2_input_check_config()` (`include/cm2/assets.h:119, 134, 144`),
  which report an unknown or contradicting file and leave the warning
  or the refusal to the caller.
- The decoder, formation, the image and symbol-file parsers, layout
  selection and `cm2_microword_sha256()` of `design-microword.md` §7.
- The cost model of `design-timing.md`: the slot function, the period
  advance, the access cut and the conversions.
- The FEBI's requirements of this document (`design-febi.md` §7.2, §7.3).
- `design-partitions.md`: the route and the group a host operation acts
  on (§5.2, §6.3), the FIFO-line list and the in-step rule M6 with its
  stop `gang-skew` (§5.3, §6.7), the combined error and global (§6.5,
  §6.6), the clocked mask (§5.5) and the per-section counts (§6.11).
- The machine itself: the companion, chapters 2 to 6, and manual §3.3,
  §5, §7.6, §8 to §10, §12.1 and §16.4, with their sources.

### 1.5 Scope

In scope: the sequencer cores, one per configured sequencer; the
control store, its write funnel and identity; the FIFOs and the
FEBI-facing interface to them and to the host registers, resolved to a
group; MADDR, bounds, NEW PAGE; traps, errors and the performance
monitor; reset and start; formation's datapath view; the slot and its
clocked mask; sampling, the error latch, run-ahead; idle and active
skipping; the scheduler; the native API; `cm2-emu boot`.

Out of scope, with their owners: the field table, the decoder and
formation's hooks (`design-microword.md`); what the array does with a
record (`design-array.md`); the cost of a slot and the units of time
(`design-timing.md`); the FEBI register block, HBUS cycles, interrupts,
posting credit, aborted cycles and the Nexus registers and routing
(`design-febi.md`); the front-end contract (`design-frontend.md`);
snapshot and trace formats (`design-snapshot.md`); the router, SPRINT and
the FPUs (`design-router.md`, `design-sprint-fpu.md`); the I/O system
and its framebuffer (`design-framebuffer.md`); the route R0 derives, which
cores a host operation reaches, the in-step rule for gangs, the lines
the Nexus combines, the meaning of the clocked mask, section placement
and several FEBI units (`design-partitions.md`).

## 2. Requirements

### 2.1 Functional

- **F1.** Execute every field of every defined microword as the board
  does, each behavior cited to a source or labelled a reading (section
  6.2).
- **F2.** Keep 65,536 raw words per core with their decoded copies,
  written only through one funnel; hash the whole store on demand;
  identify known builds, the loader's address-13 variants included,
  whenever a core runs after its store was written; warn on an unknown
  or contradicting store, and refuse it under the strict switch
  (sections 5.2, 6.11).
- **F3.** Model the input FIFO (512 words in the chips and the holding
  register) and the output FIFO (512 words, the two half registers and
  one pending word), with their flags, as the microcode and the host see
  them (section 6.6).
- **F4.** Give the FEBI a FIFO interface that meets `design-febi.md`
  §7.2: committed lines with provenance, guaranteed capacity, push and
  pop that act only on success, a defined order of host and microcode
  operations, the next possible change, reset (sections 5.6, 7.2).
- **F5.** Give the FEBI the host registers UCSR0, UCSR1, UCCSA and
  UCCSD, and registers 2 and 3 through the register mode, with their
  documented bits (sections 5.4, 7.2).
- **F6.** Load MADDR with the twenty lines the memory-size code places,
  check bounds on the unrearranged address, and signal NEW PAGE (section
  6.7).
- **F7.** Take traps from their documented sources with the documented
  gating, latch status register 1, and save the trap image (section
  6.8).
- **F8.** Form one section record and timing record per executing core
  per slot through `microword_form()`, and issue them as one bundle,
  with the mask of the executing cores' sections, through the array's
  interface only (section 6.1).
- **F9.** Sample sense outputs only through `cm2_array_observe()` and
  `cm2_array_sample()`, at the slot of the sampling word, and check
  marked bundles' errors at their latency, counted in the section's own
  bundles (section 6.14).
- **F10.** Run ahead of the array, with lockstep as the reference,
  giving equal results at every sample, every FEBI access and every stop
  (section 6.14).
- **F11.** Skip idle periods, counted waits included, giving equal
  results to stepping at every FEBI access, modeled time included
  (section 6.9).
- **F12.** Turn every control gap into a modeled stop and every data gap
  into a registered inference, marked where it is used (sections 6.13,
  6.15).
- **F13.** Advance the machine to a front-end time under the access cut,
  and tell a waiting FEBI transfer the next slot that can change what it
  waits for (sections 6.12, 7.2).
- **F14.** Provide the native API: machines from configurations, FEBI
  register access as a front end, macroinstructions by name, run, step,
  inspection (section 7.3).
- **F15.** Provide `cm2-emu boot`: download an image in the configured
  layout through the FEBI's registers, start the sequencers as the
  loader does, and report the identified build (section 7.4).
- **F16.** Hold one core for each configured sequencer, run every
  running core once in every slot, and apply each host operation to the
  whole group that `design-partitions.md` resolves from the route
  (sections 6.1, 6.10, 7.2).
- **F17.** Skip the periods of loops whose bundles are active but
  quiet, the blinking display's address scans over rows that hold zero
  included, giving equal results to stepping at every FEBI access,
  modeled time, the inference record and the lights included (section
  6.17).

### 2.2 Non-functional

- **N1. Bit-exactness.** Run-ahead, idle skipping, active skipping and
  the predecoded store each equal their reference at every FEBI access,
  sample and stop, modeled time and the inference record included
  (design §12.1).
- **N2. Memory safety.** No microword, FIFO word, host register value or
  restored state causes host undefined behavior or an access outside
  memory the model owns (design §2.4).
- **N3. Speed.** The interpreter's step costs at most 25 ns per core per
  slot on the primary host, excluding formation, the cost model and the
  array. With idle and active skipping on, an idle modeled second of the
  blinking display over memory that holds zero costs at most 150 ms of
  host time on one sequencer and 0.5 s on four, a budget the project
  owner set against the estimates of section 12.
- **N4. Determinism.** No host time, address or thread schedule affects
  a result (design §11.1).
- **N5. Memory.** Per core, the raw store (1 MiB), its decoded copy
  (about 6.5 MiB), the scratch RAM and the FIFOs, charged to the
  machine's budget at creation (section 12).
- **N6. Readability.** The reference step reads as a transcription of
  the board, one helper per functional unit, in the order of section 6.1
  ([style.md](style.md#readability-standard)).
- **N7. Portability.** C17; no platform API in `src/seq/` (section 13).
- **N8. Test time.** The sequencer's suites in `make check` finish
  within 60 seconds on the primary host.

### 2.3 Non-goals

- Native reimplementations of microcode routines (design D4).
- A microassembler or a lifter: they are research tools, not part of the
  machine.
- The CM-200's and the CM-2a's sequencers, which the configuration
  refuses (design §9.4).
- Timesharing beyond what the microcode does with the time-sharing
  register and the host's requests: a timesharing daemon is front-end
  software, not a sequencer mechanism.
- Electrical behavior: setup and hold times, the 7201A's flag
  latencies, the global line's rise time (design §1.4).

## 3. Design overview

### 3.1 The core idea

The board is a pipeline of registers around a few standard parts: the
pipeline register holds the word, the 2910 picks the next address, the
2901 slices compute, and registered PALs capture what leaves the board
at the edge that ends the cycle (companion §2.5). Two-phase clocking is
therefore the board's own structure, and the model follows it literally.
Each core's slot is a pure function: from committed state, the decoded
word and the slot's samples, it computes a delta for its
own registers and an effects record for everything else. Nothing is
written until every core has computed, so the order in which cores are
called cannot matter (design §3). Every running core executes in every
slot, so the cores of a gang, which RUN starts in one write, are in
lockstep by construction (`design-partitions.md` §6.7).

Every way the sequencer touches the outside goes through the effects
record: the bundle to the array, FIFO pops and pushes, the holding
register's refill, scratch-RAM writes, a change of the lines the FEBI
reads, marks, stops, the trap decision. That single exit is what makes
the fast paths provable. Run-ahead changes only when bundles are
executed, which the array's purity rule makes invisible (design §4.2);
the array's marks, which depend on how far run-ahead has got, decide
where work runs and never a result (section 6.14). Idle skipping
recognizes a period in which the effects records hold
nothing but idle bundles and in which everything a slot reads repeats,
and applies the remaining repetitions in closed form; because the
effects are the only exit, "nothing but idle bundles" is checked by
looking at them, not by listing what a word might do. Active skipping
recognizes a period whose bundles the array audited and found quiet
and whose slots changed one register per core; it evaluates each
further period by running the reference computation again on the
slots that read what changed and comparing everything they produce
with what the observed slots produced, so a period is applied only
when stepping it would have repeated the observed one.

Time is not the sequencer's: the cost model times each slot from the
timing records formation produces (`design-timing.md` §6.2). Host
operations are not interleaved inside a slot: the scheduler applies a
front-end access between the slots that begin before its stamp and those
that begin at or after it, and a slot's effects become visible to the
host from the first whole nanosecond after the slot's start
(`design-timing.md` §6.6), so FIFO operations of the host and of the
microcode are always in a defined order.

### 3.2 One slot

```text
              the slot environment (every core, the pending records,
              the route, the host generation) and the memories, const
                                   |
   1 inputs   per running core: its word; which samples the slot needs
              (global, RDATA, and the error lines of a section with a
               may_raise_error mark among its last three bundles)
                                   |
   2 compute  per running core, from the environment + memories + word:
              faults -> trap substitution -> D bus -> ALU -> Y bus ->
              condition -> 2910 next address -> destinations -> MADDR,
              bounds, NEW PAGE -> encoded controls -> scratch write ->
              trap decision -> datapath view -> microword_form():
              section record, timing record; marks -> lines after
              = delta (own registers) + effects record
              first without samples: a stop, or a group out of step
              (gang-skew)? -> the slot ends: no sample, no bundle, no
              time, no commit
              else observe once, take the samples, compute each sampling
              core again: same stop and FIFO lines, or CM2_ERR_INTERNAL
                                   |
   3 effects  bundle: cm2_array_issue(), clocked = executing cores
              cost: cm2_timing_slot(); its events counted into each
              executing core's delta by seq_pm_advance()
              budget: the slot's microcycle; no core or memory changes
                                   |
   4 commit   seq_slot_batch(), one batch: per executing core its memory
              effects (refill the holding register, push output words,
              the scratch-RAM write), then its delta: registers, the
              monitor's count, error latches, the trap decision for the
              next slot; then drain the array through this bundle if it
              is marked may_stop (every bundle in lockstep)
                                   |
              SEQ_FX_LINES in a record? -> FEBI sampling boundary at the
              slot's start
```

### 3.3 Data flow

**A slot.** The scheduler asks each running core what its word needs
from the array. Each running core computes from the slot environment,
first without its samples, forming the error and global the Nexus
combines over its group itself. If a core raised a stop, or a group
would fall out of step, the slot takes no sample, issues no bundle,
takes no time and commits nothing, so the machine halts at the stopping
slot's start (section 6.15). Otherwise the scheduler observes the array
once at the slot's cycle if any core needs a sample, and each core that
sampled computes again with its samples. The scheduler hands the
executing cores' records to the array as one bundle with the mask of
their sections, times the slot, counts its events into each executing
core's performance monitor, charges its microcycle, and commits every
executing core in one batch, which applies each core's FIFO and scratch
effects once, with its delta.

**A macroinstruction.** The host writes the first FIFO word at time T.
The scheduler has run every slot that begins before T; the push lands in
the input FIFO's chips of every core of the host's write group, between
slots. At the end of the next slot the holding register takes the word;
the slot after that sees condition 5 (IFOR) true, the dispatch wait loop
falls through, the call word pops the word and calls through the
dispatch register, and the routine's words issue their bundles
(companion §4.4, §4.6; section 6.16).

**An idle skip.** The dispatch cycle of a cold-booted machine calls the
blinking routine, whose countdown repeats three words 120,000 times.
After observing one period, the scheduler finds that the period's
bundles are idle, that its only change is one register decreasing by
one, which only the decrementing word reads, and that the period exits
when that register's next value is 0. It asks the cost model for the
time of k further periods, gives the array k periods of idle bundles
through a periodic repeat, subtracts k from the register, and resumes
stepping, keeping the summary while the stepped slots follow it
(section 6.9).

**An active skip.** Between planes the same routine scans memory, one
address a pass, with three active bundles and a sample of the global
line in each pass. The scheduler logs a pass over a row that holds zero
while the array audits it; the audit finds the pass quiet, and only the
address register changed. The skipper then evaluates the next passes
from the log. In each pass it computes again the eight slots that read
the address register or run while MADDR holds the address, and it asks
the array whether the rows reached by the two records whose MADDR lines
differ match the observed rows. It stops at the time bound or at the
first pass that differs. The cost model advances over the passes that
repeated, the array advances its counters, the address register takes
its value after them, and stepping resumes at the head (section 6.17).

### 3.4 Where the pieces live

```text
include/cm2/
  machine.h       the native API (section 7.3)
  febi.h          the FEBI EEPROM image a machine is created with
                  (section 7.3)
  timing.h        time conversions and the version (design-timing.md)
src/core/
  machine.c       the machine object and the scheduler, which runs the
                  FEBI's queued events (section 6.12)
  digest.h        the digest primitives every owner's state digest
                  uses (section 11.4)
  machine_impl.h  the private entry that builds a machine whose stream
                  another producer begins (section 7.3)
  timing.c        the cost model (design-timing.md)
src/seq/
  seq.h           the sequencer's internal interface (section 7.1)
  seq_port.h      the host-interface types and operations the FEBI
                  includes, the FEBI's adapter contract (section 7.2)
  seq_types.h     cores, the delta and the effects record (section 5)
  state.schema    the sequencer's state schema (section 5.9), from
                  which state-gen writes seq_state_types_gen.h,
                  seq_state_gen.h, seq_state_gen.c and
                  seq_state_gen.inc, the private include only seq.c
                  includes (design-state-schema.md 5.9)
  seq_units.h     the steps only the sequencer's own files take: the
                  entry funnel, the batch operations, the reset
                  image, the host generation's advance and the FIFO
                  rings (section 7.1)
  seq.c           creation, the committed cores and the one record of
                  their memories, the register writer and the memory
                  funnel, the entry funnel and the failed state, the
                  batch rule: the batch operations and the static
                  primitives that open, commit in and end a batch,
                  with the stop transition and the halt samples; each
                  core's observed record at the slot commit; the
                  state schema's hooks and the restore, save, digest
                  and comparison built on them (sections 5.3, 5.9,
                  6.5, 7.1, 11.4)
  seq_step.c      a core's slot computation, seq_compute() (section 6.1,
                  phase 2)
  seq_slot.c      the slot's phases around it, seq_slot(), which commits
                  through seq_slot_batch() (section 6.1)
  seq_alu.c       the 2901 ALU and its tables (section 6.3)
  seq_sequence.c  the 2910 and the branch conditions (section 6.4)
  seq_store.c     the control store, its write funnel and the content
                  hash (sections 5.2, 6.11)
  seq_known.c     the known-contents table and the dispatch rewrite
                  (section 6.11)
  seq_fifo.c      the FIFO rings (section 5.6)
  seq_fifo_alloc.c  a ring's creation and release, apart from
                  seq_fifo.c so that the slot's closure allocates
                  nothing (section 5.6)
  seq_host.c      the host registers' values and the lines, pure
                  (sections 5.4, 5.6)
  seq_hostops.c   the host interface: sample, prepare and commit
                  (section 7.2)
  seq_febi.c      the port's operations over the sequencer (section 7.2)
  seq_inspect.c   cm2_machine_seq_read()'s register lookup by name, and
                  the observers' reads of the observed records
                  (section 7.3)
  seq_maddr.c     MADDR lines, bounds, NEW PAGE (section 6.7)
  seq_skip.c      period detection and loop summaries (section 6.9)
  seq_skip_active.c  active summaries: eligibility, the evaluation of a
                  period and its application (section 6.17)
  microword*.c    the decoder and formation (design-microword.md)
src/core/
  boot.c          cm2_machine_boot(), the native loader (section 7.4)
tools/cm2-emu/    the cm2-emu command: main.c dispatches to one file per
                  command; boot.c is cm2-emu boot (section 7.4)
tests/support/seq_rig.c   the sequencer's rig (section 11.4)
tests/support/machine_drive.c   test machines and the loader's bring-up
tests/support/machine_pairs.c   the machine-level engine pairs
                  (section 11.4)
tests/test_seq_*.c, tests/test_machine.c, tests/seq/*.cm2s,
tests/fuzz/fuzz_seq.c, tests/fuzz/fuzz_machine.c
tests/tools/seq-imports.rb   the import check (section 11.2)
```

`seq_step.c` holds only the pure computation of one core's slot. The
code that writes the machine around it lives in other objects:
`seq_slot.c` issues the bundle, times the slot and commits it, and
`seq_hostops.c` commits host operations. The import check follows the
symbols `seq_step.o` imports through every object of `src/seq/` that
defines one and allows only pure units, so it never reaches those two
files, and a call from the computation into either fails the check
(invariant S3).

## 4. Invariants

**S1. The decoded copy is the decode of the raw word.**
- *Statement.* For every core and address, the stored decoded word
  equals `microword_decode()` of the stored raw word.
- *Why it holds.* `seq_store_write()` is the only writer of either array
  and stores both together (design §8.2; `design-microword.md` invariant
  I4); the host commit and snapshot restore go through it. It is the
  only writer by construction: `seq_store_t` is an incomplete type
  outside `seq_store.c`, the one file that defines its struct, so no
  other file can name an array, copy a store or assign one whole, and
  every access goes through that file's functions (section 5.2).
- *What would violate it.* A function of `seq_store.c` that writes one
  array without the other, or a second definition of the struct.
- *How it is checked.* The compiler: a member access, a copy or an
  assignment of a store outside `seq_store.c` does not compile, so no
  check of names is needed; the store tests of section 11.2 cover the
  file's own functions. The predecoded store is the fast path
  `microword-predecode`; with it off every fetch decodes the raw word,
  and the harness compares the two (section 11.4).

**S2. A slot reads only committed state and its inputs.**
- *Statement.* No value a core computes in a slot depends on another
  core's computation in the same slot, on any core's delta, or on the
  order in which cores are computed.
- *Why it holds.* `seq_compute()` reads the machine only through two
  `const` views: the slot environment, whose members are the committed
  cores, the cost model's pending records, the route and the host
  generation (section 5.7), and the memories (section 5.3). Its only
  writable arguments are its own delta and effects record. A write
  through a view does not compile, and the build's `-Wcast-qual -Werror`
  refuses a cast that drops a view's `const`; a cast laundered through
  an integer type escapes the compiler and is left to review. The slot's
  samples depend only on earlier bundles (design §4.2) and are taken
  before any core's final computation (section 6.1). The lines the Nexus
  returns to a group, `seq_nexus_in_t`, are formed inside compute from
  the environment's committed composite errors and global outputs and
  the slot's samples (`design-partitions.md` M3). The previous word's
  OP, which the D bus reads, is a register of the list (section 5.1),
  and the timing codes it reads beside it are the environment's pending
  record, so a word that reads either reads committed state.
- *What would violate it.* A writable pointer among compute's inputs; a
  value read from outside the views and the samples, such as the cost
  model's state; a change to committed state between the slot's
  computations and its commit, such as an entry point the slot observer
  calls, which `seq_enter()` refuses (section 7.1).
- *How it is checked.* By the signature, in which only the delta and
  the effects record are writable, and the build's flags; a snapshot
  taken between the two words of the static-field test of companion
  §3.12 and restored gives the second word the D bus of an unbroken run
  (section 11.2); the property test of `design-partitions.md` M3
  computes the cores in every order; the observer test calls an entry
  point from inside a slot (section 11.2).

**S3. The effects record is the only way out.**
- *Statement.* A slot changes nothing but its core's registers, through
  the delta, and what its effects record names; each kind of effect sets
  its bit in the record's `kinds` mask in the one function that produces
  it; and the commit applies the delta and the record and nothing else.
- *Why it holds.* The interpreter reaches the array, the FIFOs, the
  scratch RAM, the registry and the stop record only through
  `seq_effects_*()` helpers that fill the record; `seq_compute()` has no
  pointer to any of them, and its views are `const` (S2). Everything the
  commit applies is computed before it, and the commit applies every
  memory effect once, inside the slot's batch: phase 3 changes no core
  and no memory (section 6.1). `seq_compute()` computes all of it but
  one register: the performance monitor's count, which depends on the
  slot's length and so on the cost model, is written into the delta in
  the effects phase by `seq_pm_advance()` from the events
  `cm2_timing_slot()` returns (section 6.1, phase 3). The holding
  register's refill, which moves the input chips' oldest word into the
  core and may latch its parity error, reads the chips through the
  memories view and is the effect `SEQ_FX_IFIFO_REFILL` with its values
  in the delta. The lines the FEBI reads are a function of committed
  state, and a slot's change of them is an effect too: the last step of
  `seq_compute()` forms the lines after the slot, through the function
  that forms the committed lines, and sets `SEQ_FX_LINES` when they
  differ (section 6.1). So the scheduler learns of a change from the
  effects records, not by comparing states.
- *What would violate it.* A helper that receives the array or the
  inference record; a new effect added without its `kinds` bit; a commit
  that decides something, as a refill decided at commit would; a change
  of the monitor's count from the events anywhere but through
  `seq_pm_advance()`.
- *How it is checked.* By construction of `seq_compute()`'s arguments,
  and by the import check, part of `make check`. It limits the symbols
  `seq_step.o` imports to an allowlist: the decoder, formation, the
  sequencer's pure units, the C library functions it formats and copies
  with, `cm2_fatal()`, and the toolchain's and the sanitizers' runtime
  (`tests/tools/seq-imports.rb`, section 11.2). It holds every object of
  `src/seq/` that defines an allowed symbol to the same list, and so on
  until no object is added, so an allowed unit that called a writer in
  another object fails too; a writer that an allowed function calls
  inside its own file is left to review. A unit test plants each effect
  and checks its bit, and another checks that a commit's result equals
  applying the delta and the record by hand, the lines included: after
  every commit, each executing core's `cm2_seq_lines()` equals the
  record's lines, and its monitor's count equals `seq_pm_advance()` of
  the core before the slot and the slot's events, unless the word loaded
  or cleared the count (section 11.2). Idle skipping relies on this
  invariant (section 6.9).

**S4. Every guest-derived index is reduced where it is formed.**
- *Statement.* No microword field, register value, FIFO word or host
  value indexes host memory without reduction.
- *Why it holds.* By design §2.4's three means: the control store holds
  the 65,536 words a 16-bit address names; register addresses are 6-bit
  fields and the register file has 64 entries; the stack pointer is kept
  in 0 to 33 by the push and pop functions; the scratch counter is
  masked to the configured size, and restore's scratch write refuses an
  address beyond it; FIFO indices never leave `seq_fifo.c`, whose
  functions implement full and empty, since the ring's struct is defined
  only there (section 5.6); the CLK-CNTL table has 16 entries.
- *What would violate it.* An index computed from a register value
  without its mask.
- *How it is checked.* The compiler refuses any use of a ring's members
  outside `seq_fifo.c`, as it refuses the store's (invariant S1); UBSan
  and ASan run over the fuzz target of random microcode and random host
  traffic (section 11.6).

**S5. Run-ahead equals lockstep.**
- *Statement.* With `seq-run-ahead` on and off, the inputs each slot's
  computation receives, its samples among them, every effects record,
  the canonical state at every return of the advance, every FEBI reply,
  every stop, modeled time, the inference record, idle skipping's
  decisions and an attached array trace are equal. Only which slots make
  an error inspection may differ, and an inspection that finds no
  pending error line has no effect.
- *Why it holds.* Samples depend only on the bundle prefix (design
  §4.2). The scheduler drains a bundle marked `may_stop` at the end of
  the slot that issued it, after the commit and before anything else can
  happen (the next slot, a return from the advance, a host operation),
  and lockstep drains every bundle at that same point (section 6.14), so
  a stop the array raises leaves every core, the timing state and the
  host's view where lockstep leaves them. A bundle that is not so marked
  cannot stop, so executing it later changes nothing observable. The
  array computes `may_raise_error` against what is queued
  (`design-array.md` §7.3), so the two paths can mark a bundle
  differently, and the error marks decide only whether the scheduler
  makes an error inspection. A slot takes an error sample exactly when
  one of its section's last three bundles asserted a line, a fact of the
  issued bundles; every such bundle is marked on both paths
  (`design-array.md` invariant I13), so both paths sample in the same
  slots, though one may inspect where the other does not. A slot whose error marks are all clear, and one whose
  inspection finds no pending line, both latch zero without a sample and
  set no effect bit. Every slot therefore takes the same samples and
  leaves the same effects record on both paths, and every stop
  transition takes its halt samples at the same point on both, right
  after the commit that stops the core (section 6.5). Idle skipping
  decides from effects records, environments and bundles alone, so it
  logs, summarizes, backs off and skips alike, and its skips are the
  same `repeat` records in a trace; a trace sink receives each sample,
  so it receives the same ones, and a sink changes only where the
  array's queue is empty (`design-array.md` invariant I17), so the
  bundles still queued at a detach reach the trace as in lockstep.
  Inferences are recorded by the array at
  execution (invariant S7); time depends only on timing records (design
  D17).
- *What would violate it.* Anything that runs between issuing a
  `may_stop` bundle and draining it; a sample taken without observing; an
  error sample taken because a mark is set rather than because a line is
  pending; a mark, or anything derived from one, kept in canonical
  state, in a snapshot or in the slot environment, or deciding a value,
  an effect bit, a record or a trace line.
- *How it is checked.* The run-ahead pair over microcode workloads and
  fuzzed microcode, which compares every slot's inputs and effects
  records, the canonical state at every return and the two runs' array
  traces (section 11.4); the regression test of section 11.2 in which
  run-ahead marks a READ that lockstep leaves unmarked before a self-loop
  that both paths skip at the same slot.

**S6. Idle skipping equals stepping.**
- *Statement.* With `seq-idle-skip` on and off, every FEBI reply, its
  completion time, the canonical state at every FEBI access, every stop
  and the inference record are equal.
- *Why it holds.* Section 6.9's induction: a skipped period executes the
  same words from a slot environment (everything a slot reads but its
  word, the memories and its samples) that differs only in
  counters the summary advances in closed form; the read sets derived
  from the field table show that the counters reach nothing but their
  own updates and the one test whose first change is computed; and the
  period's effects are idle bundles, applied through the array's
  periodic repeat, and slot times, applied through the cost model's
  period advance, both defined as equal to their stepped forms. The
  performance monitors' counts advance by `seq_pm_advance()` over the
  skipped slots' events, the function that counts a stepped slot's
  (section 6.1). No line is pending in any slot of such a period
  (section 6.9), so every slot, skipped or stepped, latches its error
  lines as zero without a sample, and an inspection a stepped slot makes
  finds nothing and has no effect. A summary lives only while every
  stepped slot follows its log with no effect but its bundle (section
  5.7), so the memories, which no effect and no host operation has
  touched, are those the observed period read. Following the log does
  not prove that the next period acts as the observed one, since a test
  whose outcomes reach the same address can change outcome; so each
  application begins with the head re-check (section 6.9): the
  environment equals the head's but for the counts, and the observed
  period's tested count read a result other than 0, as every period
  the count allows does. Every such period then executes as the
  observed one did, and the closed form starts from the value the last
  period's test read.
- *What would violate it.* A summary that accepts a period with an
  effect, a counter that another word reads, a record that depends on
  the counting word's result, a summary that outlives a stepped slot off
  its log, a summary applied without the head re-check, or a monitor
  count that the skip advances by another rule than a stepped slot's.
- *How it is checked.* The idle-skipping pair at every FEBI access, which
  compares the canonical state there, over recorded streams of cold
  boot, idle display and the dispatch loop (section 11.4); a property
  test over random loops, which outer code leaves and re-enters with
  other values, the monitor counting in each mode (section 11.3); a
  unit test of a loop entered with the monitor in each sticky mode,
  skipped and stepped (section 11.2).

**S7. The sequencer records no inference.**
- *Statement.* No sequencer code records an inference. Readings a word's
  execution rests on are bits of its section record's `seq_marks`, which
  the array records when it executes the bundle; readings a host access
  rests on are provenance bits of the prepared operation, which the FEBI
  records when the access uses them (section 7.2); and the reading a
  core's stop rests on is its halt sample, which the array records
  (section 6.14).
- *Why it holds.* No sequencer function receives the inference record,
  and none calls the array's recorder: the host interface returns
  provenance as data, and a sample the sequencer takes, a halt sample
  included, records only inside `cm2_array_sample()`, by the array's
  rules (`design-array.md` §6.10).
- *What would violate it.* A direct call, which would record work a
  later stop discards and would bypass an array trace.
- *How it is checked.* The import check refuses `cm2_inference_exercise`
  and `cm2_array_record_inference` in `src/seq/`.

**S8. A record holds what the output registers capture.**
- *Statement.* Each core's datapath view carries MADDR's lines, the
  chip select and the I/O select after the word's own loads, the odd
  flip-flop as it stands during the word, the word's Y bus, its load
  bits, its NEW PAGE signal, `bound_error` and its marks
  (`design-microword.md` §5.6, §6.5, invariant I13).
- *Why it holds.* The core fills the view from the same values its delta
  commits, in the one place each load is decided.
- *What would violate it.* A view filled from committed state where the
  delta changes it.
- *How it is checked.* The load-bit tests of `design-microword.md` §7.8
  and the formation tests over random words (section 11.2).

**S9. Each FIFO word is delivered once.**
- *Statement.* In each core a push reaches, every word it accepts is
  popped exactly once, or discarded by a reset; no word is duplicated or
  replaced; a host push to full input chips changes nothing; a word whose
  parity is bad is popped like any other, so no bad word sticks at the
  head.
- *Why it holds.* The FIFO functions are the only writers of the rings,
  and only `seq.c`, which holds the memories, calls them. A host push
  goes through `seq_ififo_host_push()` alone and is applied only when
  its outcome is ACCEPTED. A microword's push to full output chips
  becomes the one pending word, which the next host pop's commit moves
  into the ring. A word that would load the output registers while a
  word is pending stops the machine with `ofifo-overrun` before its slot
  commits (sections 6.6, 6.15).
- *What would violate it.* A push that stored a word without counting
  it.
- *How it is checked.* A property test with random interleavings of
  host and microword operations against a reference queue
  (section 11.3).

**S10. Active skipping equals stepping.**
- *Statement.* With `seq-active-skip` on and off, and with
  `array-quiet-repeat` on and off, every FEBI reply, its completion
  time, the canonical state at every FEBI access, every stop, the
  inference record and the lights' readings at every delivery point,
  each light's lit-cycle total included, are equal.
- *Why it holds.* Section 6.17's induction. An active summary is made
  only from a period the reference path has just executed, whose slots
  had no effect but their bundles and samples and whose bundles the
  array's audit found quiet, and it is applied only in the advance that
  made it, while no slot has run and no host operation has committed
  since, and while the array's token for the audited window is valid.
  Each further period is evaluated slot by slot: a slot whose word reads
  a varying register, or that runs while some core's MADDR lines differ
  from the observed ones, is computed again by `seq_compute()` from the
  environment stepping would present and compared in full with the
  observed slot; every other slot receives exactly the observed slot's
  inputs, since a slot reads only the environment, the memories and its
  samples (S2), its word names no varying register (the generated read
  sets) and the lines are the observed ones. A record whose lines differ
  passes only when the array's row match finds that its row holds what
  the observed row held, which makes the array's execution of the copy
  equal to the observed bundle's (`design-array.md` I18), samples
  included. Time, the array's counters and the monitors' counts advance
  through the period advance, the quiet repeat and `seq_pm_advance()`,
  each defined as equal to its stepped form. No skipped period holds a
  strobe, since a strobe fails the owner test the audit applies, and
  between strobes the lights' totals are a closed form of the cycle
  count, which the skip advances as stepping does.
- *What would violate it.* A slot taken from the log that reads a
  member the evaluation lets differ: a word reading a register through
  a path other than DP-A and DP-B, or a core reading another core's
  register-file registers or MADDR lines; a register-file write other
  than to the register DP-B names; a comparison that leaves out a member
  of the core or the effects record; an application after a slot, a
  host commit, the end of its advance or a restore of the array; a
  quiet repeat that changes state a stepped copy would not; a count
  advanced by another rule than a stepped slot's.
- *How it is checked.* The active-skipping pair at every FEBI access and
  delivery point, over the blinking display on memory that holds
  nothing, on memory with planes and in the cold-boot replay, on one,
  two and four cores, each with the quiet repeat on and off (section
  11.4); a property test of random loops with active bundles, random
  rows and random varying registers, comparing states, times, inference
  records, lights and lit-cycle totals at random cycles (section 11.3);
  unit tests of each eligibility clause and each comparison that ends
  an application (section 11.2).

## 5. Data model

### 5.1 A core's registers

```c
#define SEQ_REGISTERS		64	/* the 2901 registers [IDT402 p. 5] */
#define SEQ_STACK_DEPTH		33	/* the 2910 stack [IDT410 p. 1] */
#define SEQ_FIFO_DEPTH		512	/* four 7201As [SEQSCH sheets 1, 3] */

/*
 * The ALU status the branch conditions read, latched from the previous
 * word's ALU on every microcode clock (companion 2.3). The shift-end
 * bits are defined only after a word that shifts the register file.
 * carry_from_logic is no signal of the board: it records that the
 * latched carry came from a logic function, whose carry rests on a
 * reading, so that a word testing the carry marks that reading (6.13).
 */
typedef struct seq_alu_status {
	bool	zero;			/* F == 0 */
	bool	carry;			/* the ALU's carry out */
	bool	negative;		/* F bit 31 */
	bool	ram0;			/* RAM0: bit out down, or fill */
	bool	ram31;			/* RAM31: bit out up, or fill */
	bool	ram_ends_valid;		/* the last word shifted the file */
	bool	carry_from_logic;	/* the carry is a logic function's */
} seq_alu_status_t;

/* The performance monitor: a 40-bit counter and its sticky mode. */
typedef enum seq_pm_mode {
	SEQ_PM_NONE,		/* no sticky count */
	SEQ_PM_REAL_TIME,	/* LS edges */
	SEQ_PM_CYCLES,		/* microcycles */
	SEQ_PM_PAGE_FAULTS,	/* slots whose word signalled NEW PAGE */
	SEQ_PM_REFRESHES	/* refresh cycles */
} seq_pm_mode_t;

/*
 * The monitor's one-slot count, which the previous word's PERF-MON code
 * set for this slot: at most one, never both.
 */
typedef enum seq_pm_next {
	SEQ_PM_NEXT_NONE,
	SEQ_PM_NEXT_SLOT,	/* PERF-MON 2: count this slot */
	SEQ_PM_NEXT_FAULT	/* PERF-MON 4: count its page fault */
} seq_pm_next_t;

/*
 * Which output half register waits for its partner (6.6): loading the
 * other half pushes the word, so both never wait at once.
 */
typedef enum seq_ofifo_held {
	SEQ_OFIFO_HELD_NONE,
	SEQ_OFIFO_HELD_LOW,	/* ofifo_lo waits for the high half */
	SEQ_OFIFO_HELD_HIGH	/* ofifo_hi waits for the low half */
} seq_ofifo_held_t;

/*
 * One sequencer's registers: everything a slot reads or writes except
 * the control store, the scratch RAM and the FIFO rings (5.2, 5.3, 5.6).
 * Small and copyable; every member is canonical (below its width).
 */
typedef struct seq_core {
	/* 2901 ALU */
	uint32_t		reg[SEQ_REGISTERS];
	uint32_t		q;
	seq_alu_status_t	status;
	/* 2910 sequencer and the bank bits */
	uint16_t		next_address;	/* UA<15:0>: the next word */
	uint16_t		stack[SEQ_STACK_DEPTH];
	uint8_t			stack_depth;	/* 0..33 */
	uint16_t		counter;	/* register/counter R */
	uint8_t			bank;		/* UA<17:16>, for the host */
	/* datapath registers */
	uint32_t		sr;		/* shift register */
	uint32_t		maddr_lines;	/* the 20 lines driven (6.7) */
	/* address bits 19:4: user low and high, scratch low and high */
	uint16_t		bound[4];
	uint16_t		dispatch;	/* dispatch register */
	uint16_t		chip_select;	/* 13 bits */
	uint16_t		io_select;	/* 16 bits */
	uint16_t		scratch_counter;	/* masked to the RAM */
	uint32_t		static_fp;	/* FP static field, 20 bits */
	/* pipeline: the previous word's OP, which acts in this slot */
	uint8_t			pipe_op;	/* OP, for D-bus source 12 */
	uint8_t			time_share;	/* 3 bits (companion 2.10) */
	uint8_t			page_mode;	/* a cm2_page_mode_t */
	bool			odd;
	bool			saved_global;
	bool			global_from_sr;	/* GLOBAL-OUT source latch */
	/* performance monitor */
	uint64_t		pm_count;	/* 40 bits */
	seq_pm_mode_t		pm_mode;
	seq_pm_next_t		pm_next;	/* this slot's one count */
	/* traps and errors */
	bool			trap_enable;
	uint8_t			trap_vector;	/* decided for the next slot */
	bool			trap_pending;
	uint32_t		trap_address;	/* the deciding word's (6.8) */
	uint32_t		ucsr1_latched;	/* status register 1 latches */
	uint32_t		saved_address;	/* 18-bit trap image (6.8) */
	cm2_microword_t		saved_word;
	/* output FIFO half registers (6.6) */
	uint16_t		ofifo_lo;
	uint16_t		ofifo_hi;
	seq_ofifo_held_t	ofifo_held;
	/* a push to full output chips (6.6); all 0 while not valid */
	uint32_t		ofifo_pending;
	bool			ofifo_pending_valid;
	bool			ofifo_pending_parity_ok;
	uint8_t			ofifo_pending_quarter;	/* its quarter tag */
	/* input FIFO holding register (6.6) */
	uint32_t		ififo_head;
	bool			ififo_head_full;	/* IFOR */
	bool			ififo_head_parity_ok;
	/* host-written controls (5.4) */
	uint32_t		ucsr0_written;	/* the readable written bits */
	uint8_t			host_trap;	/* UCSR0 12:10, 0 when none */
	uint32_t		reg2;		/* configuration (5.3) */
	uint32_t		uccsa;		/* host address, 18 bits */
	uint8_t			uccsd_cursor;	/* 0..3: the next UCCSD word */
	cm2_microword_t		uccsd_word;	/* the word being assembled */
	bool			breakpoint_held;	/* held at BREAKPOINT */
	bool			reset_word_next;	/* run the reset word */
	bool			breakpoint_released;	/* run the held word */
	uint8_t			slots_running;	/* since not running, 0..3 */
} seq_core_t;
```

The run state of section 6.5 is not stored: it follows from UCSR0's RUN
and RESET bits and `breakpoint_held`, so no stored value can contradict
UCSR0. Two enumerations keep impossible pairs out of the struct:
`pm_next` holds PERF-MON's one-slot count, a slot or a page fault and
never both, and `ofifo_held` names the one half register that waits,
since loading its partner pushes the word (sections 6.2, 6.6). A pair of
flags would let a core hold both, which no word can leave. `pipe_op` is
the board's OP pipeline register: the D bus's op
source reads the OP field of the bundle the array executes in the slot,
a field of the word issued in the slot before. Every slot sets it from
its own word, and a reset clears it, as it clears the pipeline register
it is latched from (section 6.5). The CLK-CNTL, REF-CNTL and SYNC-CNTL
that the chip-select source reads beside it, the codes that time the
slot, are not registers of the core: they are the cost model's pending
record for the core's section (`design-timing.md` §5.2), which the slot
reads as an input (section 6.1). The model keeps those codes once, so no
snapshot can hold two copies that disagree. `slots_running` counts the
slots the core has executed since it was last not running, up to 3; it
schedules the marks of `halted-section-unclocked` (section 6.13), and it
is 0 whenever the core is not running (section 6.5). While a vector 0 or
3 is pending, `trap_address` holds the 18-bit micro-address of the word
whose slot decided it, for the image the trap saves when it is taken; it
is 0 otherwise (section 6.8). The struct is about 640 bytes. A core's
registers are all canonical by construction: every assignment masks to
the register's width, and restore refuses a value with bits beyond it.
The members are declared once, as the fields of the state schema's owner
`seq_core` (section 7.1, "The register list"), from which the struct and
every walk over it are generated.

### 5.2 The control store

```c
/*
 * One core's control store: the raw words the host wrote and their
 * decoded copies, defined only in seq_store.c and written together by
 * seq_store_write() only. Readers take const pointers from
 * seq_store_raw() and seq_store_decoded().
 */
typedef struct seq_store seq_store_t;

/*
 * A store of CM2_CONTROL_STORE_WORDS zero words and their decodes,
 * marked dirty; NULL, with nothing allocated, when memory runs out.
 */
seq_store_t	*seq_store_create(void);
/* Release a store; NULL is accepted. */
void		seq_store_destroy(seq_store_t *store);
/* The host memory one store takes, its arrays included. */
size_t		seq_store_bytes(void);
```

The store holds the 65,536 words UA<15:0> can name, so the fetch index
cannot leave it (design §2.4, means 1). A freshly created machine's
store holds zero words, as the loader leaves unused addresses (manual
§10.3); they have even parity (`design-microword.md` §6.3). The decoded
copy costs about 6.5 MiB per core, the raw words 1 MiB, both charged to
the budget at creation (`design-microword.md` §6.4).

`seq_store_write(store, address, raw)` stores the raw word and decodes
it into the decoded copy, and sets the dirty flag, which the identity
check of section 6.11 clears. It is the one writer, and `seq.c`, which
holds the stores, is its one caller: the host commit stores the word of
a fourth UCCSD write through it (section 7.2), `cm2-emu boot` loads through
that path, and snapshot restore writes through it from
`seq_restore_state()` (section 5.9), so no write can escape the
check (design §8.2). Every other file sees a core's store only as
`const`, through `seq_core_store()` (section 7.1). A host write is a
host operation, so it also discards every loop summary (section 6.9).

The store is reachable only through `seq_store.c`. `seq_store_t` is an
incomplete type everywhere else: its struct is defined in that file
alone, and a core's memories hold a pointer to it (section 5.3). No other
file can name a member, copy a store or assign one whole, because none
of that compiles against an incomplete type, so every other file goes
through the functions `seq_store.c` defines: `seq_store_create()`,
`seq_store_destroy()` and `seq_store_bytes()`, which `seq_create()`
charges to the budget before it creates the store, `seq_store_write()`,
`seq_store_raw()` and `seq_store_decoded()`, which hand readers `const`
pointers, and the functions with which the identity check reads and
clears the dirty flag (invariant S1). No list of the store's users has
to be kept, and no check of names, for the one-writer rule to hold.

### 5.3 Scratch RAM, registers 2 and 3, and the sequencer EEPROM

```c
/* One scratch-RAM word: 32 data bits and whether its parity is good. */
typedef struct seq_scratch_word {
	uint32_t	data;
	bool		parity_ok;
} seq_scratch_word_t;

/*
 * What a slot's computation may read of a core's memories: const
 * pointers into them, which seq_memories_view() fills on demand, and the
 * parameters that shape them: the scratch RAM's size and the log2 of the
 * chips per section, by which an output push forms its word's quarter
 * tag (design-partitions.md section 5.4).
 */
typedef struct seq_memories_view {
	const cm2_microword_t		*raw;		/* the store */
	const microword_t		*decoded;
	const seq_scratch_word_t	*scratch;
	uint32_t			 scratch_words;
	const seq_ififo_t		*ififo;
	const seq_ofifo_t		*ofifo;
	uint8_t				 section_shift;	/* log2 chips a section */
} seq_memories_view_t;
```

In `seq.c`, and nowhere else:

```c
/* A core's memories: the state too large to copy into a delta. */
typedef struct seq_memories {
	seq_store_t		*store;		/* section 5.2 */
	seq_scratch_word_t	*scratch;	/* scratch_words entries */
	uint32_t		 scratch_words;	/* 16,384 on a rev-4 board */
	seq_ififo_t		*ififo;		/* section 5.6 */
	seq_ofifo_t		*ofifo;
} seq_memories_t;
```

`seq_compute()` receives a core's memories only as its view. The view
reaches the control store, from which the trap logic saves the trap
image and the breakpoint test reads the next word (sections 6.5, 6.8),
the scratch RAM, which the D bus reads, and the FIFO chips, which the
refill and a push read (section 6.6). Every pointee is `const`, and the
build's `-Wcast-qual -Werror` refuses a cast that drops it, so compute
cannot write a memory: the writes leave through the effects record
(invariant S3). `seq_memories_t` is the one record of a core's memories,
and only `seq.c` defines it. Other files reach the memories through
`seq_memories_view()`, which fills a view from that record each time it
is called, `seq_core_store()`, which hands out the store `const`, and
the host and restore functions of section 7.1, so no copy of the
record's pointers exists to disagree with it. Within `seq.c`, the
memory funnel of section 7.1 is the only code that hands out a ring, a
scratch word or a store for writing, and only for a core that entered
the open commit batch.

- **Scratch RAM.** 16K words on the rev 4 microcontroller the
  configuration names (IMP p. 21; manual §8.2), with parity generated and
  checked with the Y bus (SEQSCH sheet 14). Cold boot sizes it by loading
  the counter with all ones and reading it back, and takes 0x3FFF to mean
  16K words (manual §16.4, step 8), so the counter is 14 bits wide; a
  64K-word "REV 5" board would be a different `microcontroller` value.
- **Register 2**, the configuration register, holds the sequencer ID
  (bits 1:0), the machine-size code (4:2), the processors per sequencer
  (6:5), the memory-size code (9:8), NVM enable (10) and NVM write (11)
  (manual §10.3). The model treats its bits in four groups:
  - *The fields.* Bits 9:8 drive the MADDR rearrangement (section 6.7).
    On the board the register's latch drives bits 1:0 as UC ID, bits
    4:2 as DIM ENA and bits 6:5 as BOARD CONFIG, which the CHIPSEL, QTR
    and DIM PALs take, and the PALs' equations are not drawn (SEQSCH
    sheets 6, 33, 34; manual §5.8, §10.3). The model stores the
    sequencer ID, machine-size and processors-per-sequencer fields and
    reads them back; they change nothing in the route, the placement of
    sections or the quarter tags, which are those that register 2
    holding the loader's values gives (`design-partitions.md` §6.9).
  - *The EEPROM's lines.* Bit 10 is written and reads back the EEPROM's
    enable after an RC delay, and bit 11 reads back its ready line,
    inverted (manual §10.3; SEQSCH sheet 6). The model keeps bits 10:0
    as written and reads them back at once, and reads bit 11 as 0.
  - *The undriven bits.* Bits 31:12 read 1. No drawing shows what drives
    them, and the bus pull-ups that make UCSR1's undriven bits read 1
    (manual §8.5) give 1 if nothing does.
  - *Writing bit 11.* A write that sets bit 11 is the modeled stop
    `nvm-access`, since no source says what writing the bit does
    (section 6.15).

  The first three are the reading `seq-registers-2-3` (*inference*).
  The delay's length is unknown, and the one program that waits for the
  enable polls until it reads back (manual §10.3), so a delay could only
  lengthen that poll. An EEPROM that never writes keeps its ready line
  ready, and the bit's name gives the inverted line the sense "a write
  runs". Bits 31:12 take UCSR1's pull-up reading.
- **Register 3** is the EEPROM interface: data in bits 7:0, address in
  bits 29:16 of which bits 26:16 reach the 2K x 8 part, chip enable in
  bit 30 and output enable in bit 31, both active low (manual §10.3;
  SEQSCH sheet 6). On sheet 6 three ALS652 registers hold what the host
  writes and drive the part's address, enables and data. Read with the
  ALS652's function table (*inference*), a read returns bits 31:16 as
  last written, bits 7:0 from the part when both enables are low and
  from the data register's own latch when bit 31 is high, and leaves
  bits 15:8 undriven (manual §10.3). No recovered program writes
  register 3, and no source gives the registers' power-up state, the
  write cycle or what the part holds (`design-febi.md` §16.3, U5). But
  TMC's hard-error report reads register 3 on every hard error and only
  prints the value, and the CM User's Guide prints the message that
  report ends in, from a time-sharing session (research survey §68), so
  by inference a real machine's read returned without harm. The model
  therefore treats the two directions apart:
  - *A read* returns 0xFFFFFFFF with `REGISTERS_2_3` and changes
    nothing. With bit 31 set the part's outputs are off and the data
    byte comes from the latch, so the value assumes nothing about what
    the part holds; bits 15:8 take the pull-up reading of register 2's
    undriven bits. All ones stands for the registers' power-up state,
    and since no write reaches them it is their only state.
  - *A write* is the modeled stop `nvm-access` (section 6.15), since no
    source gives the write cycle.

  The read is part of the reading `seq-registers-2-3` (*inference*). The
  model keeps neither the register nor the EEPROM's 2,048 bytes, so no
  state rests on a guess.

### 5.4 Host-visible registers

**UCSR0** (manual §10.2) is split between bits the host writes and reads
back and bits the core drives:

| Bits | Meaning | Source in the model |
|---|---|---|
| 0, 1, 2, 3 | RUN, RESET, RESET ERROR, DIAGNOSTIC MODE | written; read back |
| 4 | breakpoint reached | the run state (section 6.5) |
| 5 | CONTINUE | write only; reads 0 |
| 8:6 | sequencer, CM and I/O error masks | written; read back |
| 9 | trap-image control | written; read back |
| 12:10 | front-end trap request | write only; reads 0 |
| 14:13 | register mode | written; read back |
| 15 | I/O ready: by inference the sequencer's LOCAL IO READY | 1 on every machine (decision D34) |
| 16, 17, 18 | input FIFO full, half full, empty | the core's lines (6.6) |
| 19, 20, 21 | output FIFO full, half full, empty | the core's lines |
| 22, 23, 24 | Nexus input empty, output empty, half full | the core's lines |
| 25, 26 | saved global, received global | the core; the group (6.10) |
| 28:27 | time-sharing state | time-sharing register 1:0 |
| 30:29 | host time-sharing request | written; read back |
| 31 | Nexus input FIFO half full | the core's line |

Bit 9 makes UCCSA and UCCSD show the saved trap image. The register
mode in bits 14:13 lets UCCSA reach the address register (0), register
2 (1) or register 3 (2). Bits 30:29 request suspension and the FIFO
loop. Bits 22 to 24 and 31 are the lines the Nexus returns; in a group
in step they equal the core's own (`design-partitions.md` §6.4,
invariant M6), so the model composes them from the core's lines. Bit 26
is the global the Nexus returns to the core's group, sampled at the
read (section 6.10).

Bits 14:13, 9:6 and 3:0 read back what was written and bits 12:10 and 5
are write only (manual §10.2, after a TMC diagnostic). Bits 30:29 are the
host's request, which condition 14 tests (companion §2.10), and read back
as written (*reading,* `seq-host-registers`). Bits 16 to 21 read 1 when
their condition holds, the senses of the rev 4 drawing, whose
non-inverting buffers carry the board's own status nets; the March 1987
definition named four of them in the opposite, ready sense, and which
polarity the boards that ran the 1991 software had is unknown (manual
§10.2). The model takes the drawing's (*reading,* `seq-host-registers`),
so every UCSR0 read carries that entry's provenance (section 7.2).
Bit 15 is an I/O ready signal: by inference the sequencer's LOCAL IO
READY, the AND of its two ready inputs, which sheet 4 of the drawing
appears to route to the host-readable bus as GBD<15>, where conditions 4
and 11 test the Nexus's ready (section 6.4; research survey §67,
finding 8, a lead it records and does not decode). It reads 1 on every
machine, with or without a framebuffer (`design-framebuffer.md` §6.11),
and every UCSR0 read carries the host provenance bit `IO_READY`, which
the FEBI records as `io-ready-always` (sections 6.13, 7.2).

**UCSR1**, status register 1, is read only (manual §8.5). The core keeps
its error latches in `ucsr1_latched`; a read composes them with live
values:

| Bits | Meaning | In the model |
|---|---|---|
| 0 | sequencer error, summary | the core's composite error (6.8) |
| 2:1 | CM error upper, lower | latched from halves 1 and 0 |
| 4:3 | I/O error upper, lower | never set |
| 5 | microword parity error | latched |
| 6 | input-FIFO parity error | latched |
| 9:7 | MADDR below, between, above the windows | latched by the bounds check |
| 11:10 | read-data parity error | never set (`seq-rdata-parity`) |
| 12, 13 | scratch-counter overflow, underflow | latched |
| 14 | stack full | latched |
| 15 | scratch-RAM parity error | latched |
| 17:16 | thermal warnings | 0 in the configured machine |
| 18 | microcode-generated (forced) trap | latched |
| 19 | input-FIFO output register ready | `ififo_head_full` |
| 20 | sync error | never set |
| 30:21 | reserved, undriven | read 1 |
| 31 | Nexus composite error | the group's OR (6.8) |

Bits 2:1 latch from the array's error lines of section half 1 and half
0 (section 6.8). The model makes no clock glitch, so bit 20 is never
set. The reserved bits read 1 through the bus pull-ups (manual §8.5).
Bit 31 is the OR of the committed composite errors of the core's group,
as the Nexus returns it, while bit 0 stays the core's own
(`design-partitions.md` §6.5); in a group of one the two are equal.

**The trap image.** With UCSR0 bit 9 set, UCCSA reads the saved 18-bit
micro-address and UCCSD's four reads return the saved microword
(companion §4.7, after `uc-traps.sbin4`). Section 6.8 says when the image
is saved.

### 5.5 The delta and the effects record

```c
/* What one slot writes into its own core: applied at commit. */
typedef struct seq_delta {
	seq_core_t	next;		/* the core after the slot */
	bool		pm_replaced;	/* the word set next.pm_count */
} seq_delta_t;

/* The kinds of effect a slot can have outside its core (S3). */
#define SEQ_FX_BUNDLE		0x0001u	/* always: every slot issues one */
#define SEQ_FX_IFIFO_POP	0x0002u	/* the holding register empties */
#define SEQ_FX_IFIFO_REFILL	0x0004u	/* the chips' oldest word moves in */
#define SEQ_FX_OFIFO_PUSH	0x0008u
#define SEQ_FX_SCRATCH_WRITE	0x0010u
#define SEQ_FX_SAMPLE		0x0020u	/* the slot took an array sample */
#define SEQ_FX_TRAP		0x0040u	/* a trap decided or imposed */
#define SEQ_FX_ERROR_LATCH	0x0080u	/* a status-register-1 bit set */
#define SEQ_FX_HOLD		0x0100u	/* the core stops: breakpoint */
#define SEQ_FX_STOP		0x0200u	/* a modeled stop */
#define SEQ_FX_LINES		0x0400u	/* the core's exported lines change */
#define SEQ_FX_MACRO		0x0800u	/* the slot starts a macroinstruction */

/* The kinds each skipper may pass over; every other kind refuses. */
#define SEQ_FX_IDLE_SKIPPABLE	SEQ_FX_BUNDLE
#define SEQ_FX_ACTIVE_SKIPPABLE	(SEQ_FX_BUNDLE | SEQ_FX_SAMPLE)
/* The kinds the commit counts in the core's observed record. */
#define SEQ_FX_COUNTED	(SEQ_FX_IFIFO_POP | SEQ_FX_OFIFO_PUSH | SEQ_FX_MACRO)
_Static_assert((SEQ_FX_COUNTED &
    (SEQ_FX_IDLE_SKIPPABLE | SEQ_FX_ACTIVE_SKIPPABLE)) == 0,
    "no skip passes a slot whose work the observed record counts");

typedef struct seq_effects {
	uint32_t		kinds;		/* SEQ_FX_ bits */
	cm2_section_record_t	record;		/* formation's output */
	cm2_timing_record_t	timing;
	cm2_seq_lines_t		lines;		/* the lines after the slot */
	/* with SEQ_FX_OFIFO_PUSH */
	uint32_t		ofifo_word;
	bool			ofifo_parity_ok;
	uint8_t			ofifo_quarter;	/* its quarter tag */
	/* with SEQ_FX_SCRATCH_WRITE */
	uint32_t		scratch_address;
	seq_scratch_word_t	scratch_word;
	uint16_t		macro_code;	/* with SEQ_FX_MACRO */
	cm2_seq_stop_t		stop;		/* with SEQ_FX_STOP (9) */
} seq_effects_t;
```

The delta is a whole copy of the core: the reference step copies the
core, edits the copy and commits it by assignment, which is the simplest
correct form of two phases. A slot writes few registers, and the
interpreter's fast form may write a delta of only the touched members,
provided it commits the same values (section 12); the monitor's count
is touched in every slot a core executes. `pm_replaced` says that the
word loaded the monitor's count from the Y bus or cleared it, and so
put the new count in `next`; otherwise the effects phase sets
`next.pm_count` to `seq_pm_advance()` of the committed core and the
slot's events (section 6.1, phase 3). The effects record's
`kinds` bits are set only by the helpers that produce the effects
(invariant S3); idle skipping reads them. A word that pushes to full
output chips writes the word, its parity flag, its quarter tag and the
valid flag into the delta's pending registers and sets no `kinds` bit:
the pending word is a register of the core (section 5.1), the chips do
not change until the next host pop moves the word in (section 6.6), and
so the push changes nothing outside the core. `SEQ_FX_OFIFO_PUSH`
means a word that joins the chips, nothing else. `SEQ_FX_MACRO` says
that the slot starts a macroinstruction, with its code in `macro_code`
(section 6.4); it changes nothing in the machine, and only the commit's
count reads it (section 6.1, phase 4). The skippers' allowlists are
named, `SEQ_FX_IDLE_SKIPPABLE` and `SEQ_FX_ACTIVE_SKIPPABLE` (sections
6.9, 6.17), and so are the kinds the commit counts, `SEQ_FX_COUNTED`;
the assertion that the two do not overlap makes it hold by construction
that no skip passes a slot whose work an observer counts, which matters
most for `SEQ_FX_MACRO`, since a slot that carries it may change
nothing else a skipper would see. `lines` holds the
core's exported lines as they stand after the slot, which the in-step
check of a group reads (section 6.1); `SEQ_FX_LINES` says they differ
from the committed lines, provenance included.

### 5.6 The FIFOs and their interface

```c
/* One FIFO word as it crosses the GBUS: 32 data bits and parity. */
typedef struct cm2_seq_word {
	uint32_t	data;
	bool		parity_ok;	/* the transfer's parity check passes */
} cm2_seq_word_t;

/*
 * A FIFO's chips: a ring of 512 words, defined only in seq_fifo.c. Every
 * other file holds a pointer and goes through the seq_fifo_ functions,
 * which check the count first.
 */
typedef struct seq_fifo seq_fifo_t;

/* The input FIFO's chips; the holding register lives in the core. */
typedef seq_fifo_t	seq_ififo_t;

/*
 * A core's FIFO lines, as X(type, name): the input FIFO's capacity and
 * its empty, ready, half-full and full lines, then the output FIFO's
 * word count and its four lines (section 6.6).
 */
#define CM2_SEQ_FIFO_LINES(X)			\
	X(uint16_t,	ififo_capacity)		\
	X(bool,		ififo_empty)		\
	X(bool,		ififo_ready)		\
	X(bool,		ififo_half)		\
	X(bool,		ififo_full)		\
	X(uint16_t,	ofifo_words)		\
	X(bool,		ofifo_empty)		\
	X(bool,		ofifo_ready)		\
	X(bool,		ofifo_half)		\
	X(bool,		ofifo_full)

/*
 * The lines and counts a core exports, from committed state (section
 * 6.6). Each line's sense is "true when the condition holds". Beside
 * each value, prov holds the readings that value rests on, as
 * CM2_SEQ_PROV_ bits, each of which names one registry entry (section
 * 7.2): prov.ififo_empty for ififo_empty, and so on.
 */
typedef struct cm2_seq_lines {
#define X(type, name)	type name;
	CM2_SEQ_FIFO_LINES(X)
#undef X
	bool		exception;	/* the composite error (6.8) */
	struct {
#define X(type, name)	uint32_t name;
		CM2_SEQ_FIFO_LINES(X)
#undef X
		uint32_t	exception;
	} prov;
} cm2_seq_lines_t;

/* Where a group's states first differ (design-partitions.md 6.7). */
typedef struct cm2_seq_skew {
	uint8_t		cores;		/* bit x: core x; the group */
	uint8_t		first;		/* the group's lowest member */
	uint8_t		other;		/* the member that differs */
	const char	*line;		/* the differing member's name */
	uint32_t	first_value;
	uint32_t	other_value;
} cm2_seq_skew_t;

/*
 * Compare a's and b's FIFO lines in list order. Returns true when all
 * agree; otherwise sets skew->line and the two values from the first
 * line that differs and returns false. Generated from the list.
 */
bool	cm2_seq_fifo_lines_equal(const cm2_seq_lines_t *a,
	    const cm2_seq_lines_t *b, cm2_seq_skew_t *skew);
```

The output FIFO's chips are a ring type of their own. Each slot holds a
word and the quarter tag latched beside it, and nothing else in the
sequencer or the FEBI holds a tag (`design-partitions.md` §5.4). The
ring's functions and `seq_quarter_tag()` are units of `seq_units.h`,
beside the input ring's functions (section 7.1), and the word type is
generated from the schema's owner `seq_ofifo_word` (section 5.9):

```c
/* An output word as the output chips hold it: the word and its tag. */
typedef struct seq_ofifo_word {
	uint32_t	data;
	bool		parity_ok;	/* the transfer's parity check passes */
	uint8_t		quarter;	/* its quarter tag, 0..3 */
} seq_ofifo_word_t;

/*
 * The output FIFO's chips: the input ring's words with a tag in each
 * word's slot, defined only in seq_fifo.c. The half registers and the
 * pending word live in the core.
 */
typedef struct seq_ofifo seq_ofifo_t;
```

The FIFO lines are one list, which the struct, its provenance beside
each value, the in-step comparison of a group (`design-partitions.md`
§5.3, §6.7) and the comparison behind `SEQ_FX_LINES` all expand, so a
line cannot be added to one and missed by another. The in-step
comparison compares values only; the comparison behind `SEQ_FX_LINES`
compares values and provenance, because the FEBI's latches keep the
provenance of what they sampled. Each value carries its own bits, so a
reader that uses one value, HSTAT's input-empty bit or the posting
credit's capacity, records the readings of that value and of no other.
The line meanings are section 6.6's. One function forms the lines from
a core's registers and its chips' counts: `cm2_seq_lines()` applies it
to committed state, and the last step of a slot applies it to the delta
and the counts the slot's FIFO effects leave (section 6.1), so the
lines a slot predicts are the lines its commit leaves. The word, the
list, the lines and the skew are declared in `seq_port.h`, the header
the FEBI includes (section 7.2); the comparison is the sequencer's, in
`seq.h`.

**The quarter tag.** An output word's tag names the section that holds
the chip or board the pushing core's chip-select register addressed
(`design-partitions.md` §5.4, invariant M8). Every tag comes from one
computation: the slot's output push forms it with `seq_quarter_tag()`
from the chip-select register as committed before the slot and the
log2 of the creation parameter `section_chips` (section 7.1), which the
memories view carries as `section_shift`, and stores it beside
the word: in the chips, or in the pending registers when the chips are
full (section 6.6). The pop that moves the pending word into the chips
moves its tag with it, and restore puts back the saved tags. The
slot's push, the move and restore all reach the chips through
`seq_ofifo_push()`, the only way into the output chips, which takes a
word and its tag together and stops through `cm2_fatal()` on a tag
above 3. The one reader that decides anything by a
tag is `seq_tag_source()`, which chooses the member that answers a POP
without the direct bit (section 7.2; `design-partitions.md` §6.3), so a
tag decides something only in a group of two or more; inspection and
the schema read tags to show and save them. A POP's reply is a
`cm2_seq_word_t`, so no tag reaches the FEBI.

The global output is not among the lines: it crosses the Nexus inside
the slot that samples it (section 6.10). No register reads the
time-sharing state through the lines either: UCSR0 bits 28:27 read the
core's own register (section 5.4), and the Nexus's time-sharing
crossings carry nothing in the model (`design-partitions.md` §6.4).

The two rings share one implementation in `seq_fifo.c`. The output ring
holds a word ring of the input FIFO's type and a tag per slot; each
output function forms the slot index once and uses it for the word and
the tag, so a word and its tag always share a slot. `seq_fifo_t` and
`seq_ofifo_t` are incomplete types outside `seq_fifo.c`, as the store's
is outside its file, and the memories, which only `seq.c` defines
(section 5.3), hold pointers to the rings. `seq_fifo_create()` and
`seq_ofifo_create()` make a ring, allocating `seq_fifo_bytes()` or
`seq_ofifo_bytes()` and emptying it, and `seq_fifo_destroy()` and
`seq_ofifo_destroy()` release one; they live in `seq_fifo_alloc.c`,
apart from `seq_fifo.c`, because the slot's computation reads rings
through `seq_fifo.c` and the import check keeps allocation out of the
computation's closure (invariant S3). So the rings' slots, tags and
indices are reached only through `seq_fifo.c`'s functions (invariant
S4): `seq_fifo_count()`, `seq_fifo_peek()`, `seq_fifo_push()`,
`seq_fifo_pop()` and `seq_fifo_clear()` for the input ring, and their
`seq_ofifo_` counterparts for the output ring. Each checks the count
before it reads or writes a slot, so full and empty are the functions'
behavior, never an out-of-range index (design §2.4, means 3). Section
7.2 gives the operations, and how they meet `design-febi.md` §7.2's
requirements. Two facts shape them:

- **Order.** The scheduler applies a host FIFO operation stamped T after
  every slot that begins before the first tick of T and before every
  slot that begins at or after it (`design-timing.md` §6.6). A pop by a
  microword whose slot began before T has happened when the host's push
  is decided; one whose slot begins at or after T has not. There is no
  "same edge" on which the two could race, and no reservation is needed.
  A slot's effects are therefore visible from the first whole nanosecond
  after its start, `cm2_time_ns_after()` of the start tick, and the FEBI
  samples the lines a slot changed right after the slot's commit, with
  no stamp of its own, so what it latches belongs to the slot's start
  (section 6.12; `design-timing.md` §6.1, §6.6).
- **Capacity.** Only the host pushes the input FIFO and only the
  microcode pops it, so between two host operations the input chips'
  free room can only grow. The guaranteed capacity a push can rely on is
  that free room, 512 minus the chips' count; the holding register is
  outside the chips and never counts. The members of a group have equal
  FIFO lines at every boundary (`design-partitions.md` invariant M6), so
  a push to a group finds the same capacity in every member, and a pop
  the same word count.

### 5.7 The loop summary

```c
/*
 * Everything a slot's computation reads besides its decoded word, the
 * memories and its samples (sections 6.1, 6.9): every core, the cost
 * model's pending record of every section, the route of committed R0
 * and the host generation. Scalars as E(type, member), arrays as
 * A(type, member, n).
 */
#define SEQ_SLOT_ENVIRONMENT(E, A)					\
	A(seq_core_t,		core,	 CM2_ARRAY_MAX_SECTIONS)	\
	A(cm2_timing_record_t,	pending, CM2_ARRAY_MAX_SECTIONS)	\
	E(cm2_nexus_route_t,	route)					\
	E(uint64_t,		host_generation)

/* The environment by value: captured at a head, compared after (6.9). */
typedef struct seq_environment {
#define E(type, member)		type member;
#define A(type, member, n)	type member[n];
	SEQ_SLOT_ENVIRONMENT(E, A)
#undef A
#undef E
} seq_environment_t;

/* The environment where the machine keeps it, as a slot reads it. */
typedef struct seq_environment_view {
#define E(type, member)		const type *member;
#define A(type, member, n)	const type *member;	/* n entries */
	SEQ_SLOT_ENVIRONMENT(E, A)
#undef A
#undef E
} seq_environment_view_t;

/* How a core's one counting register changes per period. */
typedef enum seq_count {
	SEQ_COUNT_NONE,		/* no register changes */
	SEQ_COUNT_UP,		/* it gains 1 per period, modulo 2^32 */
	SEQ_COUNT_DOWN		/* it loses 1 per period, modulo 2^32 */
} seq_count_t;

typedef struct seq_counter {
	seq_count_t	count;
	uint8_t		reg;	/* 0..63, unless count is SEQ_COUNT_NONE */
	bool		tested;	/* the next word tests the counting result */
	bool		read_zero; /* the observed period's result was 0 */
} seq_counter_t;

/*
 * What idle skipping learned from one observed period, and where the
 * running cores stand in it (section 6.9). address[j][x] is the
 * 18-bit micro-address core x executes in the period's slot j, as the
 * slot result reports it (section 7.1): the store's 16-bit address and
 * the bank bits UA<17:16> (section 6.4, "Bank bits";
 * companion §2.4).
 */
typedef struct seq_summary {
	cm2_bundle_t		bundles[CM2_ARRAY_PERIOD_MAX];
	cm2_timing_record_t	timing[CM2_ARRAY_PERIOD_MAX]
				      [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		address[CM2_ARRAY_PERIOD_MAX]
				       [CM2_ARRAY_MAX_SECTIONS];
	seq_counter_t		counter[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			period;		/* 1..CM2_ARRAY_PERIOD_MAX */
	uint8_t			position;	/* slots past the head */
} seq_summary_t;
```

`seq_environment_t` and `seq_environment_view_t` are expansions of
`SEQ_SLOT_ENVIRONMENT`, as `seq_core_t` is generated from the register
list (section 7.1). The view holds a `const` pointer to each member
where the machine keeps it, and `seq_compute()` reads the machine
through it and through the memories view alone (section 7.1), so a
value a slot reads is in the list by construction: compute has no other
way to reach one. The two functions of idle skipping expand the same
list: `seq_environment_capture()` copies the environment through the
view at a candidate head, and `seq_environment_matches()` compares that
copy with the view after the observed period, each core through the
generated `seq_core_differs()` on a copy given the head's counting
register and performance monitor count, so those two alone may differ
(`design-state-schema.md` §6.4). A value a slot reads therefore cannot
be left out of the eligibility test; a new one is a new line of the
list, which compute, capture and comparison all see. The memories, which
are the scratch RAM, the FIFO chips and the control store, are not in
the list: the summary's lifetime keeps them fixed, as below. Nor are the
error marks of section 6.14: they decide only whether a slot makes an
error inspection, which changes nothing a slot computes. A slot samples
its error lines only when a line is pending, a fact of the issued
bundles, and a sample makes its period ineligible (section 6.9).

**Lifetime.** A summary is made at the end of an eligible observed
period, with `position` 0, and lives until the first of:

- a stepped slot after which some running core's next address is not
  the one the log holds for the next position;
- a stepped slot whose effects record, in any core, has a `kinds` bit
  other than `SEQ_FX_BUNDLE`;
- a change of the host generation, which every host commit and every R0
  commit makes (sections 6.10, 7.2).

While it lives, each stepped slot advances `position` modulo the period,
and a skip leaves it 0. The running cores are at the head exactly when
`position` is 0, and the summary is applied only there. The lifetime
keeps the memories fixed: every slot since the observation had no
effect but its bundle and no host operation took place, so every
skipped period reads the memories the observed period read. A summary
that outlived a slot off its log could meet memories that outer code
had changed, which the environment does not hold; the lifetime rules
that out without a list of what such code may do.

The lifetime does not keep the registers. A period stepped along the log
reaches the same addresses as the observed one, but it can act
differently, because a test whose two outcomes reach the same next
address can change outcome: a CJS on condition 8 whose target is the
word after it pushes on one outcome and not on the other, with no
effect but its bundle either way. So each application begins with the
head re-check of section 6.9, which compares the environment with the
head's again and refuses a summary whose tested count read 0.

A summary is derived state: snapshots omit it, and it is rebuilt by
observing a period again. It holds no count of remaining periods: the
skipper computes that from the counters' current values each time it
applies the summary (section 6.9).

**The active summary.** Active skipping keeps more of the observed
period, since it evaluates further periods from it (section 6.17):

```c
/*
 * What active skipping keeps of one logged slot, beside the summary's
 * bundle, timing records and addresses: the environment the slot's
 * commit left, which the next slot read; each executing core's
 * effects record and samples; and the may_raise_error mark the array
 * gave the slot's bundle, which the skip enters into the error marks
 * of the sections the bundle clocks (section 6.14).
 */
typedef struct seq_active_slot {
	seq_environment_t	after;
	seq_effects_t		effects[CM2_ARRAY_MAX_SECTIONS];
	seq_samples_t		samples[CM2_ARRAY_MAX_SECTIONS];
	bool			may_raise_error;
} seq_active_slot_t;

/* The periods one application of an active summary evaluates at most. */
#define SEQ_ACTIVE_CHUNK	256

/*
 * The log and the evaluation state of active skipping (section 6.17).
 * The environment before slot 0 is the skipper's head environment, and
 * the environment before slot j > 0 is slot[j - 1].after; the
 * evaluation writes the current varying registers and MADDR lines into
 * them as it goes. maddr[j][x] keeps core x's observed lines before
 * slot j, for j from 0 to the period, and reads[j] has bit x when core
 * x's word in slot j reads reg[x]. advance is the serial of the advance
 * whose slots ended the log (seq_env_t), and token the array's name for
 * the audited window. value[i][x] is core x's varying register after
 * the i-th evaluated period, and lines[i][j][x] the MADDR lines of core
 * x's record in slot j of that period, which the quiet repeat takes.
 */
typedef struct seq_active {
	seq_active_slot_t	slot[CM2_ARRAY_PERIOD_MAX];
	uint32_t		maddr[CM2_ARRAY_PERIOD_MAX + 1]
				     [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		reads[CM2_ARRAY_PERIOD_MAX];
	int8_t			reg[CM2_ARRAY_MAX_SECTIONS];	/* -1: none */
	uint64_t		period_ticks;	/* the observed period's */
	uint64_t		host_generation; /* the log's */
	uint64_t		advance;	/* the summary's advance */
	cm2_array_quiet_token_t	token;		/* the audited window */
	uint32_t		value[SEQ_ACTIVE_CHUNK]
				     [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		lines[SEQ_ACTIVE_CHUNK]
				     [CM2_ARRAY_PERIOD_MAX]
				     [CM2_ARRAY_MAX_SECTIONS];
} seq_active_t;
```

The skipper holds one `seq_active_t` beside its summary, allocated with
the sequencer and charged to the machine's budget at creation, about
220 KiB: 32 slots of about 2.8 KiB, and 128 KiB of lines (estimated
from the members' sizes, measured with the host's compiler: a
`seq_environment_t` is 2,024 bytes, a `seq_effects_t` 184 and a
`seq_samples_t` 12). Beside watching, logging and summarized, the
skipper's phase takes the value `SEQ_SKIP_ACTIVE`, in which an active
summary lives. Its lifetime is section 6.17's: it ends
at the first stepped slot and at its application, and an application
applies nothing for a summary whose advance, host generation or token
is no longer current. Like the idle summary it is derived state,
omitted from snapshots and ended by a restore.

### 5.8 The sequencer's marks

Each section record carries a `recorder` member, `seq_marks`, 32 bits,
one per registry entry the execution of a word can rest on. The field
table declares it with a `bits=` list naming the entries, as it declares
`inferred` (`design-microword.md` §5.2); the generator emits the
constants `CM2_SEQ_MARKS_` and the array records each set bit by the
entry of its name when it executes the bundle (`design-array.md` §5.2).
The member is a `view` member: the core sets its bits in the datapath
view, each in the one place the reading is applied, and formation copies
them. Section 6.13 lists the bits; `NEXT-ADDRESS-EVERY-FORMAT` and
`COUNT-EVERY-FORMAT`, which `design-microword.md` places in `inferred`,
move here with the other bits the sequencer sets, so `inferred` holds
formation's own three.

### 5.9 Snapshot state

A core's canonical state is its registers (section 5.1), its control
store's raw words, its scratch RAM and both FIFOs. With the host
generation they are the saved fields of the state schema's root owner
`seq`, whose generated code saves, parses, checks and compares them
(`design-state-schema.md`). Beside the cores stand the machine's timing
state (`design-timing.md` §5.2), whose pending records are the one copy
of the timing codes D-bus source 4 reads (section 5.1), and the
scheduler's event queue (section 6.12), which holds no state of its own:
its one kind of event, a unit's accepted EEPROM write, has its commit
time in the FEBI's state, from which the scheduler reads it
(`febi_next_event_ns()`), so a snapshot carries it in the FEBI's form
(`design-snapshot.md` §5.1).

**The schema.** `src/seq/state.schema` has the context `seq_params_t`
and declares, in order: `cm2_microword` (declared); the enumerations
`seq_pm_mode`, `seq_pm_next`, `seq_ofifo_held` and `seq_page_mode`;
`seq_alu_status`, `seq_core`, `cm2_seq_word`, `seq_ofifo_word` and
`seq_scratch_word` (generated); and `seq_memories` and `seq` (private,
owned by `seq.c`).

- **`seq_core`** keeps the register list's members, types and order
  (section 7.1), with `page_mode` held as `uint8_t`. Its `power_up`
  rules zero every field but `reset_word_next`, 1; its `host` rules are
  the reset image's (section 6.5), most of them `keep`. Its relation hook
  holds the relations below that no bound or `unless` states; its check
  hooks hold the bounds the parameters give, such as the scratch counter
  below the scratch RAM's size; `slots_running`'s width bounds it by 3,
  and so does `ofifo_pending_quarter`'s, which is zero unless
  `ofifo_pending_valid` (`design-partitions.md` §5.6).
- **`cm2_seq_word`** holds `data` and `parity_ok`, an input word; and
  **`seq_ofifo_word`** holds `data`, `parity_ok` and `quarter`, an
  output word with its tag, a two-bit field, so restore refuses a tag
  above 3.
- **`seq`**, the root, is `struct seq`: the fields `core` and
  `memories`, one per core the parameters give (its live hook), and
  `host_generation`, canonical, so a restored machine continues the
  uninterrupted run's generations. Its members are those fields' storage
  and the batch, entry and failure state, the stop record and its
  message, the error marks, the skipper, each core's observed record,
  the budget charge and the parameters, each saying why it is not state:
  the error marks decide only whether a slot inspects a section's error
  lines, never a value, so run-ahead and lockstep may differ in them
  (section 6.14); the loop summary is a cache observation rebuilds
  (section 5.7); the observed record (`seq_observed_t`,
  `design-panel-page.md` §5.5) holds what observers read beside the
  state, the core's counts of committed work, its newest
  macroinstructions and its store's last identification, written where
  the work commits and read by no slot (section 7.3); the stop record is
  the run's output, and `seq_save()` refuses a stopped sequencer, so no
  saved form drops a stop (section 7.1).
- **`seq_memories`**: the control store's raw words, set through
  `seq_store_write()`; `store_dirty`, transient with `restore=1`; the
  scratch words, as many as the parameters give; and each FIFO's word
  count and words, oldest first, the rings being storage private to
  `seq_fifo.c`. The output words are of the owner `seq_ofifo_word`, so
  each carries its tag (section 5.6):

  ```text
  owner seq_memories struct=private hooks=live
  	means A core's memories: its control store, scratch RAM and FIFO chips.
  member ififo_ring type=seq_fifo_t*
  	means storage of the fields ififo_count and ififo, in seq_fifo.c
  member ofifo_ring type=seq_ofifo_t*
  	means storage of the fields ofifo_count and ofifo, in seq_fifo.c
  field ififo_count u10 max=SEQ_FIFO_DEPTH role=canonical
  	means the words in the input chips
  field ififo owner:cm2_seq_word count=SEQ_FIFO_DEPTH length=ififo_count role=canonical
  	means the input chips' words, oldest first
  field ofifo_count u10 max=SEQ_FIFO_DEPTH role=canonical
  	means the words in the output chips
  field ofifo owner:seq_ofifo_word count=SEQ_FIFO_DEPTH length=ofifo_count role=canonical
  	means the output chips' words and their tags, oldest first
  ```

Restore builds a fresh machine and calls `seq_restore_state()` once with
the sequencer's saved form (section 7.1). It refuses a sequencer any
entry point has entered since its creation, so no slot or host operation
run before the restore can leave state the snapshot does not replace,
and opens the restore's batch, keyed 0 and expecting every core. The
generated parse checks each element alone and writes it through the
schema's hooks, which reach the one writer of each part (section 7.1):
each core, parsed whole into a copy and checked, through `write_core()`;
then each core's memories through `memories_to_write()`: control-store
words through `seq_store_write()`, so the decoded copy is rebuilt, never
stored, and the store is checked again when its core next runs (section
6.11); input words through `seq_fifo_push()` and output words, each
with its tag, through `seq_ofifo_push()`, after a count of at most 512;
scratch words in place, as many as the RAM holds. The core's check,
`seq_core_check()`, refuses a value beyond its member's width or, for an
enumeration (`pm_mode`, `pm_next`, `ofifo_held`, `page_mode`), beyond
its codes, and every relation between members that no run leaves:

- UCSR0 or UCSR1 bits the core does not keep, and a latched error while
  RESET ERROR holds the latches clear (section 6.5);
- a host trap request other than none or a vector 4 to 7; a trap vector
  other than 0, 3 or 4 to 7 while a trap is pending, or other than 0
  while none is; a pending trap or a set trap enable while the reset
  word is pending, since reset clears both and no slot runs before the
  reset word; a `trap_address` other than 0 while no vector 0 or 3 is
  pending (section 6.8);
- shift ends other than 0 while `ram_ends_valid` is clear, and the
  status's zero and negative both set, which no 32-bit result gives
  (section 6.3);
- a stack depth above 33 and a scratch counter beyond the RAM's size;
- a `slots_running` above 3, or above 0 while the core is not running;
- a pending output word while a half register waits (`ofifo_held` other
  than none) or RESET is set, and an `ofifo_pending`,
  `ofifo_pending_parity_ok` or `ofifo_pending_quarter` other than 0
  while `ofifo_pending_valid` is clear, so canonical compares and
  snapshots never see a stale word (section 6.6).

Three relations tie a core's registers to state beyond them, its
memories and its section's timing, so no check of the registers alone
can see them. `seq_restore_transition()` checks them for every core
once all are restored, and refuses a break with `CM2_ERR_INVALID`
naming the relation and the field it rests on by the field's path in
the saved form, `core[x].field` or `memories[x].field`, as an element's
refusal names its field (section 7.1):

- a pending output word requires 512 words in the output chips: a word
  becomes pending only at full chips, and the pop that frees a place
  moves it in;
- a core with RESET set equals its reset image, `seq_reset_image()` of
  its registers, with both FIFO chips empty (section 6.5): both output
  half registers are 0 and neither waits, the holding register is
  empty, no output word or trap is pending, the trap enable is clear,
  the host's trap request and `pipe_op` are 0, `breakpoint_held` is
  clear, `reset_word_next` is set, and neither FIFO's chips hold a word;
- a core with RESET set has the reset word's record pending in its
  section, which `cm2_timing_reset_pending()` put there at the reset and
  which no slot replaces while the core is held (section 6.5;
  `design-timing.md` §6.6). The check asks
  `cm2_timing_reset_word_pending()`, the timing state's one definition
  of the reset word's record (`design-timing.md` §7.2), so it cannot
  disagree with what a reset sets. Another record, CLK-CNTL 8 for one,
  would give the first slot after the reset, the reset word's, another
  length. Restore restores the timing state (`design-timing.md` §5.2)
  before it ends the sequencer's restore, so the check reads the
  restored records.

The same check ends every slot's, host operation's and skip's batch,
for the cores the batch changed, where a break is a bug in cm2 that
stops through `cm2_fatal()` (section 7.1).

Each check states a property every run's state has, so a snapshot a run
took always restores. The parse assigns each member a value it has
decoded and checked, never copying bytes into a `seq_core_t`: the core's
`bool` members make any byte but 0 and 1 undefined behavior, which no
check after a copy could catch. The numbers of cores and scratch words
come from the machine's parameters, never from the form, so no saved
form names a core or an address the machine lacks. After the Nexus has
derived the route from the restored R0, restore calls
`cm2_seq_route_in_step()` and refuses a snapshot in which a group is out
of step, naming the group and what differs (`design-partitions.md`
§5.6, invariant M6). A refusal at any step fails the sequencer and
discards the batch, so a restore that met bad input cannot go on
(section 7.1), and installs the power-up state again, as
`seq_create()` does, so the parse's writes before the refusal leave
nothing behind: a refused restore changes no state of its destination. `seq_restore_state()` ends the batch through
`seq_restore_transition()`, which checks the three relations above and
is the stop transition of section 6.5 with every core counted as running
before it, then takes the halt sample of each core restored not running,
at the next cycle to issue (section 6.14). Whether the record holds the
entry a restored halt rests on therefore depends on the restored machine
alone. The record keeps the earliest cycle it is given
(`design-array.md` §7.4), so an entry a restored record holds keeps its
cycle, and the entry is recorded whether or not the snapshot carried the
record. In strict mode a halt sample that finds a line pending stops the
restored machine, as it stopped or would have stopped the saved run at
the halt. The loop summary, the back-off counters of section 6.9, the
error marks of section 6.14, the store's dirty flag and the run-ahead
queue are not canonical: a snapshot is taken with no bundle queued
(design §2.4), and the others are rebuilt. Restore sets every section's
error marks, so the first slot that reads a section's error lines after
it makes an error inspection, which costs a drain and changes no value
(section 6.14). `design-snapshot.md` owns the format.

## 6. Algorithms and behavior

### 6.1 One slot, step by step

`seq_slot()` runs one slot of every running core. It has four phases,
and no phase starts before the previous one has finished for every core
(design D15). A slot exists when some core runs; the scheduler passes it
the route of committed R0 (`design-partitions.md` §5.2).

**1. Inputs.** A running core whose store is dirty is first identified
(section 6.11); under the strict switch an unknown store stops the
machine here. The scheduler then checks that the microcycle limit has a
microcycle left for the slot; if it has none, the slot raises the
modeled stop `budget` and executes nothing (section 6.12). Identity
comes first, so a warning or a strict stop for an unknown store does not
depend on how much budget is left. For each running core the scheduler
then finds the word it executes: the reset word when `reset_word_next`
is set, otherwise the word at `next_address`, decoded (from the
predecoded copy, or decoded at the fetch with `microword-predecode`
off). From the words it decides which samples the slot needs:

- a word whose D bus selects RDATA or RDATA-SWAP needs its section's
  read data;
- a word that latches the global (ENC-FLD-A SAVE-GLOBAL) or shifts the
  shift register (ENC-FLD-B SHIFT), which takes the returned global into
  bit 31, needs the returned global, and with it the global lines of
  every member of its group whose global-output source is the array,
  members that do not execute included (`design-partitions.md` §6.6);
- every running core latches its section's error lines: when one of its
  section's error marks is set, the slot makes an error inspection of
  the section, and the core needs the lines sampled when the inspection
  finds a pending line; otherwise it latches zero without a sample
  (section 6.14).

With UCSR0 bit 3 set, phase 1 also asks the array whether each running
core's word is idle by itself: it forms the word's own record,
`microword_form()` of the word with a zeroed datapath view, and gives
the computation `cm2_array_record_idle()` of it as `own_idle`
(section 6.5; `design-array.md` §6.15). The reset word's own record is
the idle record.

A core that needs any of these, or an inspection, is a *sampling core*
of the slot. Everything else a core reads is in the slot environment,
through its view (section 5.7): the committed registers of every core,
the host's UCSR0 bits among them; the codes that time the slot, the
pending record of the core's section in the cost model's committed state
(section 5.1); and the route, from which the core forms the lines the
Nexus returns to its group, `seq_nexus_in_t`: the error from
`seq_group_error()` over the group's composite errors committed before
the slot, and the global from the OR of the members' outputs, an
inference (section 6.10; `design-partitions.md` §5.3, §6.5, §6.6).

**2. Compute.** Each running core computes from the environment, its
memories and its word, in this order, writing only its delta and
effects record. The order is the order in which the board's values
become available within a cycle; every step reads committed state or
values an earlier step computed:

1. **Faults.** An undefined word raises the modeled stop
   `undefined-microword` and computes nothing more
   (`design-microword.md` §6.3). With UCSR0 bit 3 set, a word whose own
   record the array's idle test finds active, `own_idle` false, raises
   `diagnostic-mode` and computes nothing more, and any other word marks
   `seq-diagnostic-mode` (section 6.5).
   Even parity marks the microword parity error, a trap source of this
   slot (section 6.8); the word executes. The reset word has no faults.
2. **Trap substitution.** With `trap_pending` set, the word's SEQ-I and
   BR-BUS-SRC-SEL are replaced by a jump through the branch-address bus,
   and the bus carries the trap address (section 6.8). The word's other
   fields execute. Taking vector 0 or 3 saves the trap image here and
   clears the trap enable before this slot's own decision (step 15).
3. **D bus.** The source DBUS-SRC-SEL selects (section 6.2).
4. **ALU.** Operands, function, result, carry, the 2901 output, the
   register and Q writes, the shift ends, and the status the next word's
   branch conditions read (section 6.3).
5. **Y bus.** The 2901 output, or the D bus with YBUS-SRC-SEL BYPASS.
6. **Condition.** Under an instruction that uses the test, BR-CNTL
   selects one of the sixteen conditions from committed state and
   INVT-BR inverts it; under one that does not, no condition is tested,
   so none raises a stop or sets a mark (section 6.4).
7. **Branch-address bus.** The literal's LIT<17:0>, the dispatch
   register, or the trap address.
8. **Next address.** The 2910 instruction with the condition, the bus,
   the micro-PC (the executing address plus one), the stack and the
   counter (section 6.4); the bank bits; a breakpoint hold when the next
   word has BREAKPOINT set (section 6.5).
9. **Y destination.** The register YBUS-DEST-SEL names takes the Y bus
   (section 6.2).
10. **MADDR.** LD-MADDR loads MADDR's lines or a bound register from the
    2901 output; the bounds checkers compare that output; NEW PAGE
    (section 6.7).
11. **Encoded controls.** ENC-FLD-A's and ENC-FLD-B's actions on the
    core (section 6.2).
12. **Holding register.** A pop empties it; then, when it is empty and
    the input chips hold a word, the oldest word moves in, read through
    the memories view, and a false parity flag latches the input-FIFO
    parity error (section 6.6). The move is the effect
    `SEQ_FX_IFIFO_REFILL`; the register's new value is in the delta.
13. **Scratch RAM.** SRAM-W writes the Y bus at the counter as it stood
    during the word, whatever the word's own load or step of the counter
    (section 6.2).
14. **Performance monitor.** PERF-MON's mode and one-slot count for the
    next slot (section 6.2). A word that loads the count from the Y bus
    (step 9) or clears it (step 11) has put the new count in the delta;
    it sets `pm_replaced`, and the slot's own events are not counted.
15. **Trap decision.** The vector, if any, for the next slot; deciding a
    host vector clears the host's request (section 6.8).
16. **Pipeline and count.** `pipe_op` takes this word's OP for the next
    slot (section 5.1). `slots_running` steps by one, up to 3; if the
    slot stops the core, the stop transition sets it to 0 (section 6.5).
17. **Formation.** The core fills its datapath view
    (`design-microword.md` §5.6) from the values above, its marks among
    them, and calls `microword_form()`, which fills the effects record's
    section record and timing record.
18. **Lines.** The core's exported lines after the slot, formed from the
    delta and the chips' counts that the record's pop, refill and push
    leave, by the function that forms the committed lines (section 5.6),
    go into the record's `lines`; when they differ from the committed
    lines, the effect `SEQ_FX_LINES`.

**Two passes.** Compute runs twice in a slot that needs samples, so
that a slot samples the array only once it is sure to commit:

- **The decision pass.** Every running core computes with its samples
  absent: each read of a sample gives zero, and every error inspection
  finds no pending line. If any core's record holds a stop, the slot
  ends with the stop of the lowest-numbered such core: the scheduler
  takes no sample, issues no bundle, does not call the cost model and
  commits nothing, so the machine halts at the slot's start (section
  6.15). Otherwise the scheduler checks that the slot keeps every group
  in step: for every group with an executing member, it compares each
  member's group state after the slot, its lines and whether it holds a
  pending output word, from the record's `lines` and the delta for a
  member that executes and from committed state for one that does not,
  with the lowest member's through `seq_group_states_in_step()`
  (`design-partitions.md` §1.3, §5.3). A difference
  raises the modeled stop `gang-skew`, and the slot ends as a slot with
  a stop does (`design-partitions.md` §6.2, §6.7). A group of one is
  always in step.
- **The sampling pass.** If the slot goes on and has a sampling core,
  the scheduler observes the array once at the slot's cycle
  (`cm2_array_observe()`), makes the slot's error inspections, and takes
  the samples through `cm2_array_sample()`: read data and global lines
  as the words need them, and a section's error lines when its
  inspection found a pending line. A strict-mode stop the array raises
  at a sample ends the slot as a stop does. Each sampling core then
  computes again, with its samples and its inspections' results, into a
  fresh delta and effects record, which replace its decision pass's. A
  slot with no sampling core keeps the decision pass's results, so it
  computes once.

No stop and no FIFO line depends on a sample. Every step that raises a
stop or decides a FIFO effect reads only the word, committed state, the
memories and the configuration (sections 6.6, 6.15): no stop condition
and no pop, push or refill reads a value the slot computes from its D
bus, its ALU, its Y bus or a sample, and the lines count words, never
their values. The samples reach only data paths, the error latches and
the marks. The sampling pass checks this rather than trusting it: a
sampling core whose second computation raises a stop, or leaves FIFO
lines that differ from its first, fails the machine with
`CM2_ERR_INTERNAL`, naming the core and the word. A word whose stop came
to depend on a sample would therefore fail loudly, never sample and then
stop, and every inference a sample records belongs to a slot that
commits (design D7).

**3. Effects.** The scheduler applies the effects records in a fixed
order: the bundle, assembled from every executing core's section record
and timing record with `clocked` set to the mask of their sections
(every other section's records zero), to the array through
`cm2_array_issue()`; the slot to the cost model through
`cm2_timing_slot()`, with the mask, which returns the slot's events;
for each executing core whose delta's `pm_replaced` is clear, the
delta's monitor count, set to `seq_pm_advance()` of the committed core
and those events (section 6.2); and the slot's microcycle, charged to
the budget, which cannot fail because phase 1 found it available. The
bundle's `may_raise_error` mark becomes the newest error mark of every
section the bundle clocks (section 6.14). Phase 3 changes no core and no
memory: every memory effect of a core, the holding register's refill,
the output push and the scratch-RAM write, is applied once, in phase 4,
inside the slot's batch.

**4. Commit.** First, when the environment carries a slot observer, it
sees each executing core's samples, delta and effects record, in
ascending core order, before anything changes; it may read committed
state and changes nothing (section 7.1). The phase then calls
`seq_slot_batch()`, which runs the slot's batch inside `seq.c` (section
7.1). It opens the batch with `seq_batch_open()`, keyed by the slot's
start tick and expecting the executed mask, which takes the running
mask, the executing cores, before anything changes. Through
`seq_commit_slot()`, each executing core then applies its memory
effects, the holding register's refill, the output push and the
scratch-RAM write, each once, and its delta becomes its committed state,
the monitor's count, the error latches, the trap decision and
`slots_running` among it; outside the state, `seq_commit_slot()` also
counts what observers read of the slot: an input word for a pop, an
output word for a push into the chips, and a macroinstruction with its
code (section 7.3). The commit ends in `seq_commit_end()` with the
slot's kind and start tick, whose stop transition (section 6.5) compares
that mask with the run states the slot left and sets `slots_running` to
0 for every core the slot stopped, a core it holds at a breakpoint among
them. If the bundle is marked `may_stop`, or always with `seq-run-ahead`
off, it then drains the array through the bundle (section 6.14); a stop
the bundle raises halts the machine with this slot committed and timed.
Unless that drain stopped the machine, it takes the halt sample of every
stopped core's section at the next cycle to issue, in ascending core
order, which covers the slot's own bundle; a strict-mode stop the array
raises at one of them halts the machine, once every halt sample is
taken, with the slot committed and timed. If any executing core's record
has `SEQ_FX_LINES`, the slot's result says so, and the scheduler has the
FEBI sample its conditions at once, before anything else runs
(`design-febi.md` §5.2). The sampling takes no stamp: the access cut has
already ordered every access against the slot, so whatever it latches is
first seen by an access at `cm2_time_ns_after()` of the slot's start, as
the slot's other effects are (section 6.12).

The reference step copies each core into its delta before computing and
commits by assignment (section 5.5). A core that is halted, held at a
breakpoint or held in reset computes nothing in the slot: its section is
outside the mask, its pending record is not reduced and stays, its
performance monitor counts nothing, and its committed composite error
and global output still enter its group's combined lines
(`design-partitions.md` §6.2). When no core runs there is no slot, and
modeled time passes as halted time (`design-timing.md` §6.6).

### 6.2 Every field

Each field of the 57 in the field table, by word, with what the core does
with it. "Formation" means the field reaches the array or the cost model
through `microword_form()` and the core has no other use for it
(`design-microword.md` §5.2, §6.5). Sources are the companion's sections,
which cite the documentation, drawings and data sheets; readings
registered in section 16.2 are named.

**Word 0: the ALU and the buses.**

- **DP-SOURCE** (bits 0-2) selects the operand pair (R, S) of the ALU
  (section 6.3; companion §3.4).
- **DP-ALU** (3-5): the ALU's function of R, S and the carry in.
- **DP-DESTINATION** (6-9): what the register file and Q receive,
  whether they shift, and whether the 2901 output is F or the A port
  (section 6.3).
- **DP-CN** (10): the carry in.
- **DP-A, DP-B** (11-16, 17-22): the registers read on ports A and B; B
  is the register written (IDT402 pp. 5-6).
- **YBUS-SRC-SEL** (23): the Y bus carries the 2901 output (0) or the D
  bus through the bypass (1) (companion §2.7).
- **DBUS-SRC-SEL** (24-27): the D-bus source, below.
- **YBUS-DEST-SEL** (28-31): the register loaded from the Y bus, below;
  codes 10-13 are undefined and never execute.

The D-bus sources (companion §3.5):

- **0, 1, input FIFO head:** the holding register, halves exchanged for
  code 0; its last word when it is empty (section 6.6).
- **2, input FIFO bits 31:20:** the holding register's bits 31:20 in
  bits 11:0, zero above.
- **3, MADDR:** the twenty lines, zero-extended (section 6.7).
- **4, chip select and status:** chip select in bits 12:0, I/O select
  bits 1:0 in bits 14:13, and the CLK-CNTL in bits 29:26, REF-CNTL in
  bit 30 and SYNC-CNTL in bit 31 that time this slot, the pending
  record of the core's section (section 5.1); zero elsewhere
  (`seq-dbus-layouts`).
- **5, 6, read data:** the section's sampled read data, zero-extended,
  then halves exchanged for code 5 (`design-array.md` §6.10).
- **7, scratch counter:** zero-extended.
- **8, 9, scratch data:** the word at the counter, halves exchanged for
  code 8; a word with bad parity latches the scratch parity error.
- **10, shift register.**
- **11, literal:** LIT<31:0> in LIT-32, LIT<19:0> in LIT-20, LIT<15:0>
  in LIT-16, zero-extended; the field table's `requires` rule makes any
  other format an undefined word.
- **12, op and FP register:** the latched FP static field in bits 25:6
  and `pipe_op`, the OP field of the bundle the array executes in this
  slot, in bits 5:0 (`seq-dbus-layouts`).
- **13, diagnostics register:** no source gives its layout: the modeled
  stop `diagnostics-register`.
- **14, 15, performance monitor:** bits 31:0, or bits 39:32
  zero-extended.

The chip-select source's layout follows the documentation for bits 12:0
and 31:26 (rev-4-uwdefs, DBUS SRC SEL) and the March 1987 definition for
the I/O select in bits 14:13 (DEF5 p. 6); the board status the 1991
documentation also names has no recovered layout and reads 0. The OP
register's layout is derived from the one routine that reads it: the
CM-200 test of companion §3.12 latches a static field and subtracts an
expected constant from the OP source, and that constant is the static
field with its low nine bits from the Y bus, shifted left six bits, with
zero opcodes. A CM-2 core, which lacks the change (`static-fparg-absent`,
`design-microword.md` §16.2), therefore answers the test with the
nonzero difference that makes the loader keep the CM-2 microcode
(manual §16.4, step 6).

The Y-bus destinations (companion §3.5):

| Code | Destination | What it takes |
|---:|---|---|
| 1, 2, 3 | output FIFO | Y<15:0>, Y<31:16> or the whole word (6.6) |
| 4 | chip select | Y<12:0> (section 6.7) |
| 5 | dispatch register | Y<15:0> |
| 6 | scratch counter | Y masked to the counter's width |
| 7 | I/O select | Y<15:0>; bits 9:0 enter the bundle as `io_select` (`design-framebuffer.md` §5.2) |
| 8 | shift register | Y |
| 9 | time-sharing register | Y<2:0> (`seq-time-share-from-y`) |
| 14, 15 | performance monitor | bits 31:0 from Y, or 39:32 from Y<7:0> |

**The time-sharing register's bus.** The documentation loads it from the
Y bus and the drawing from D-bus bits 2:0 (companion §2.10; evidence map
§8.1, Conflicting). The model takes the Y bus, from the image's use. Of
the 23 words of the 6.1.04 image that load the register, 17 put the same
bits on both buses, and six do not: the fifth word of each of the five
dispatch cycles, the one the wait falls through to, and one word of
START-NEW-TIMER-DISPATCH-LOOP compute 0 AND Q, which is 0, onto the Y
bus while the D bus carries the input FIFO's head, whose low bits are
the macroinstruction's argument (research survey §27, finding 5;
companion §4.4). Under the D-bus reading every dispatch would load the
argument's low bits, changing both the state the host reads and the
request bit condition 14 tests, against the source's comments that the
state reads 0 once a word arrives (`common-ucode-uc.lisp`, companion
§2.10). The conclusion is conditional (research survey §27, finding 5;
companion §2.10; evidence map note 10): the 17 agreeing loads fit
either bus, the six others favour the Y bus, and the drawing still
shows the D bus, so the bus remains an inference. The reading is
`seq-time-share-from-y`, marked when a load's D<2:0> and Y<2:0> differ.

**Word 1: the literal.**

- **LIT** (bits 32-63): the D-bus literal (above).
- **ALU-SF, INSTR-5, INSTR-10** (56-63, 57, 62): formation
  (INSTR<11:4>).
- **CUBE-CNTL-SF, IO-CNTL-SF** (53-55, 50-52): formation: the cube and
  I/O controls.
- **LIT-20-SF, LIT-16-SF** (32-51, 32-47): the D-bus literal in their
  formats.
- **NA-SF** (32-49): the branch-address bus's literal (section 6.4).
- **COUNT-SF** (32-47): the counter's load from that bus.
- **FP-S-SF** (32-51): formation; a format-4 word also latches its FPU
  instruction's bits 19:0 into the op and FP register's static field.
- **FP-D-SF** (32-55): formation.

**Word 2: overlay, memory address, nanoinstruction, branch condition.**

- **LIT-VERT** (bits 64-66) selects the literal's format (decoding); 7
  is undefined.
- **LD-MADDR** (67-69) loads MADDR's lines or a bound register (section
  6.7); 6 and 7 are undefined.
- **BREAKPOINT** (70) holds the core before the word executes until the
  host's CONTINUE (section 6.5).
- **SRAM-W** (71) writes the Y bus into the scratch RAM at the counter
  as it stood during the word. The RAM is addressed by its own counter
  (companion §2.9; SEQSCH sheet 13), which the model takes to change
  only at the clock that ends the word, so a load or a step of the
  counter in the same word moves only the next word's address
  (*reading,* `seq-scratch-model`). TMC's 1991 scratch-memory test
  expects this for a word that writes and increments (research survey
  §33, finding 5); a decrement or a load in a writing word follows by
  analogy.
- **FLAG, INSTR-0, INSTR-2, PMODE** (72-79): formation (INSTR).
- **WE-CNTL** (80-81): formation; code 3 is undefined.
- **OP, CM-OP-SF, SPRINT-OP-SF** (82-87): formation; SPRINT codes 6
  and 7 are undefined.
- **ODD-PARITY** (88): parity, checked by the decoder: even parity is
  the microword parity error (section 6.8).
- **STATIC-FPARG-INSTR** (89): no effect on a CM-2
  (`static-fparg-absent`, which formation marks).
- **FPARG-INSTR** (90): formation (the Y bus XORed into the FPU
  instruction); the static field the core latches is formation's value.
- **INVT-BR** (91) inverts the branch condition.
- **BR-CNTL** (92-95): the branch condition (section 6.4); 15 is
  undefined.

**Word 3: sequencer instruction, encoded controls, timing.**

- **SEQ-I** (bits 96-99): the 2910 instruction (section 6.4).
- **BR-BUS-SRC-SEL** (100): the branch-address bus from the literal path
  (0) or the dispatch register (1); a trap forces the literal path.
- **ENC-FLD-A** (101-104), **ENC-FLD-B** (105-107): below.
- **BOUND-CHK** (108): 0 latches a failing bounds comparison (section
  6.7).
- **ARG-INSTR** (109): formation (the Y bus XORed into INSTR).
- **WCS-SP-1 to -9** (110, 111, 118, 119, 123-127): no effect
  (`seq-spare-bits`).
- **CLK-CNTL, REF-CNTL, SYNC-CNTL** (112-117): formation's timing record
  (`design-timing.md` §6.2); CLK-CNTL codes 1, 2, 3, 6, 9 and 11 are
  undefined.
- **PERF-MON** (120-122): the performance monitor's mode (below).

ENC-FLD-A's actions (companion §3.9):

- **1 POP-IFIFO** empties the holding register at commit; nothing when
  it is empty (`seq-ififo-model`).
- **2 LATCH-LED:** formation only: the array's lights (`design-panel.md`).
- **3 SAVE-GLOBAL:** `saved_global` takes the returned global of this
  slot (section 6.10).
- **4, 5 TRAP-ENABLE, TRAP-DISABLE:** the trap enable, from the next
  slot's decision. In a slot that takes vector 0 or 3, the trap's clear
  of the enable wins over TRAP-ENABLE (section 6.8).
- **6, 7, 8:** the page modes normal, fault always and fault never; the
  page mode this word's own MADDR load uses (`page-mode-same-word`).
- **9, 10 INC-COUNTER, DEC-COUNTER:** the scratch counter steps by one,
  wrapping and latching overflow or underflow (`seq-scratch-model`).
- **11, 12 RESET-ODD, TOGGLE-ODD:** the odd flip-flop, from the next
  word; the view's load bit for `odd` is set, so that formation carries
  `odd-before-change` as the value's provenance (`design-microword.md`
  §16.2).
- **13 FORCE-TRAP:** a trap source of this slot (section 6.8); latches
  status bit 18.
- **14 CM-PARITY-ERROR:** formation only: the chips' forced
  instruction-parity error (`design-array.md`).
- **15 CLEAR-PERFORMANCE-MONITOR:** the count becomes 0 at commit, the
  slot's own events included (`pm_replaced`, section 6.1).

ENC-FLD-B's actions:

- **1 SHIFT:** `sr = (sr >> 1) | (returned global << 31)` (companion
  §2.11; SEQSCH sheet 16).
- **2 MATRIX-PARITY-ERROR:** formation only: the matrix boards
  (`design-array.md` §7.2).
- **3, 4 GLOBAL-OUT-CM, GLOBAL-OUT-SR:** the global-output source latch,
  from the next slot (`seq-global-path`).
- **5 CM-RW:** formation only: the direct CM path, an array part
  (`design-array.md` §7.2).
- **6 OFIFO-PARITY-ERROR:** a word this slot pushes to the output FIFO
  carries bad parity (`seq-ofifo-model`).
- **7 IFIFO-PARITY-ERROR:** latches the scratch-RAM and the input-FIFO
  parity errors (`seq-scratch-model`).

A word that both loads the scratch counter from the Y bus and steps it
with ENC-FLD-A raises the modeled stop `counter-conflict`: no source
says which wins, and no word of the image or of TMC's diagnostic
microcode does both (section 12; research survey §32, §33). Two
other pairs are modeled stops because no source orders them either: a
word that loads the shift register from the Y bus and shifts it with
ENC-FLD-B SHIFT raises `shift-conflict`, and one that loads the
performance monitor's count from the Y bus and clears it with ENC-FLD-A
CLEAR-PERFORMANCE-MONITOR raises `monitor-conflict` (section 6.15); no
word of the image or of TMC's diagnostic microcode does either (section
12; research survey §32, §33). A scratch write and a load
or step of the counter in one word are no conflict: the write takes the
counter as it stood during the word (SRAM-W, above).

**The performance monitor** counts in its sticky mode the events the
cost model reports for each slot (`design-timing.md` §5.5): LS edges in
real-time mode, slots in cycle mode, the section's page faults in
page-fault mode, refreshes in refresh mode (rev-4-uwdefs, PERF MON;
manual §9.4). PERF-MON codes 1, 3, 5 and 6 set the sticky mode, 7 clears
it, 2 counts one more slot and 4 counts the slot's page fault; like the
other registered timing fields, a word's code acts on the slot in which
its bundle executes, the next one (`seq-pm-model`). One function counts:
`seq_pm_advance()` returns the committed count plus the events that the
committed mode and one-slot count `pm_next` count, modulo 2^40 (section
7.1). TMC's 1991 monitor diagnostics expect the 40-bit wrap, a count of
exactly one for code 2, no count outside a sticky mode, 0 after
CLEAR-PERFORMANCE-MONITOR, and the page-fault counts of section 6.7's
NEW PAGE rule in each page mode (research survey §33, findings 8 and 9).
The effects phase applies it to each executing core's delta with the
slot's events (section 6.1, phase 3), and idle skipping with the events
of the periods it skips (section 6.9), so the two cannot count
differently. The order within a slot follows from it. A slot's events
count in the mode in force when the slot began, so a mode a word sets
counts from the next slot. A load of the count from the Y bus
(YBUS-DEST-SEL 14 or 15) or a clear (ENC-FLD-A 15) replaces the count,
the slot's own events included, as a loadable counter's load takes
precedence over its count (*reading,* `seq-pm-model`); a word that does
both stops with `monitor-conflict` (above). The real-time rate, one
count per LS edge, is the documentation's against IMP's
(`design-timing.md` §16.3, question 1). While the core runs no slot,
halted, held or in reset, the monitor counts nothing, even in real-time
mode, whose clock the board may keep running: the events come from the
slots the core executes (*reading,* `seq-pm-model`).

### 6.3 The ALU

Two IDT49C402A slices form a 32-bit ALU equivalent to eight AMD 2901s
with carry lookahead (IDT402 p. 1; companion §2.6). The core computes it
in one 32-bit step:

- **Operands.** DP-SOURCE selects (R, S): AQ (A, Q), AB (A, B), ZQ (0, Q),
  ZB (0, B), ZA (0, A), DA (D, A), DQ (D, Q), DZ (D, 0), with A and B the
  registers DP-A and DP-B address (companion §3.4).
- **Function.** ADD: R + S + Cn; SUBR: S + ~R + Cn; SUBS: R + ~S + Cn;
  OR; AND; NOTRS: ~R & S; EXOR; EXNOR, with Cn = DP-CN (IDT402 p. 8;
  AM2901 p. 5-7). F is the low 32 bits.
- **Carry.** For the three arithmetic functions, the carry out of the
  33-bit sum. For the logic functions, the 2901's flag equations for the
  function, applied to the eight four-bit groups and combined by
  lookahead as the slices combine them (AM2901 p. 5-8, figure 9): for OR,
  the carry is Cn or some bit where R | S is 0; for AND, Cn or some bit
  where R & S is 1; for NOTRS, Cn or some bit where ~R & S is 1; for
  EXNOR and EXOR, the figure's group terms, with R inverted for EXOR.
  That the 49C402A's lookahead composes the 2901's group terms this way
  is the reading `seq-alu-logic-carry`, marked when a word tests the
  carry after a logic function; arithmetic carries are the data sheet's.
- **Status.** Zero is F = 0 (the slices' wired zero outputs), negative is
  F bit 31, carry as above (SEQSCH sheet 10). They are latched for the
  next word on every microcode clock (companion §2.3); the reset word
  keeps them (section 6.5). Beside them the model latches whether the
  carry came from a logic function, `carry_from_logic`, which no wire
  carries: a word that tests the carry marks `seq-alu-logic-carry` only
  after a logic function (section 6.13). It is canonical state, saved
  and restored with the others, because that mark depends on it.
- **Destinations.** The table of companion §3.4: codes 0-7, the 49C402A's
  extensions, write the register file or Q from the D bus; codes 8-15 are
  the 2901's. The 2901 output is A for DFA (1), FDA (3) and RAMA (10),
  and F otherwise; DFA's A output is the data sheet's, which the
  bit-reversal routines need (companion §3.4).
- **Shifts.** RAMQD and RAMD shift the register-file write down by one,
  RAMQU and RAMU up; RAMQD and RAMQU, XQDF and XQUF shift Q the same way.
  Every shift fills with 0, and Q does not feed the register file's end
  (`seq-alu-shift-ends`): the register file cannot rotate or keep its
  sign on the drawing, and in the March 1987 design neither it nor Q
  rotates (companion §2.6; DEF5 p. 20).
- **Shift ends.** After a word that shifts the register file down, RAM0
  holds the bit shifted out (F bit 0) and RAM31 the fill; after an up
  shift, RAM31 holds F bit 31 and RAM0 the fill. After any other word
  the latched shift ends are undefined: `ram_ends_valid` is clear and
  both ends are kept 0, so undefined ends have one form, and a branch on
  condition 12 or 13 raises the modeled stop `ram-end-undefined`. In the
  image every test of RAM0 follows a down shift of the register file and
  RAM31 is never tested (the decoded image, the count of section 12).

### 6.4 Sequencing: the 2910, the stack and the conditions

The 2910 instruction set is the IDT49C410A's (IDT410 pp. 3-8; companion
§2.2), with D the branch-address bus's bits 15:0, R the counter, and the
micro-PC the executing address plus one. "Push" pushes the micro-PC.

| SEQ-I | Test passes | Test fails |
|---|---|---|
| 0 JZ | next 0; stack emptied | |
| 1 CJS | push; next D | next micro-PC |
| 2 JMAP | next D | |
| 3 CJP, 6 CJV | next D | next micro-PC |
| 4 PUSH | push; R = D; next micro-PC | push; next micro-PC |
| 5 JSRP | push; next D | push; next R |
| 7 JRP | next D | next R |
| 8 RFCT | R ≠ 0: next top, R − 1; R = 0: pop, next micro-PC | |
| 9 RPCT | R ≠ 0: next D, R − 1; R = 0: next micro-PC | |
| 10 CRTN | next top; pop | next micro-PC |
| 11 CJPP | next D; pop | next micro-PC |
| 12 LDCT | R = D; next micro-PC | |
| 13 LOOP | pop; next micro-PC | next top |
| 14 CONT | next micro-PC | |
| 15 TWB, R = 0 | pop; next micro-PC | pop; next D |
| 15 TWB, R ≠ 0 | pop; next micro-PC; R − 1 | next top; R − 1 |

- **The test.** A test passes when the selected condition, inverted when
  INVT-BR is set, is true; condition 0 is false (companion §2.2: CC is
  tied high and the condition drives CCEN). JZ, JMAP, RFCT, RPCT, LDCT
  and CONT ignore CCEN (IDT410 pp. 3-8), and so does the jump a trap
  substitutes (section 6.8): under them no condition is tested, so none
  raises a stop or sets a mark. A word *tests* a condition only under
  one of the other ten instructions, the sense in which sections 6.13
  and 6.15 use the word.
- **JMAP and CJV.** The 2910's map and vector enables are unconnected and
  the microword chooses the bus's source, so JMAP is an unconditional
  jump and CJV is CJP (companion §2.2; `seq-branch-timing`).
- **The stack.** A push onto 33 entries overwrites the top and leaves the
  depth at 33; a pop from an empty stack leaves it empty (IDT410 pp. 3,
  5). When a push leaves 33 entries the stack-full error latches
  (SEQSCH sheets 21-22; `seq-stack-model`). An instruction that takes the
  top of an empty stack as its next address (CRTN, RFCT, LOOP or TWB
  going to the top) raises the modeled stop `stack-empty`: the data sheet
  gives unknown data on the address output. Popping an empty stack
  without using it is normal: the dispatch cycle does it on entry after a
  reset (companion §4.4).
- **The counter** loads only by instruction, never by the RLD pin, which
  the board ties inactive (companion §2.2). A load from the bus while it
  carries the dispatch register takes the register's 16 bits (companion
  §4.2).
- **No delay slot.** The next address a word decides is the word executed
  in the next slot (`seq-branch-timing`; companion §2.5).
- **Bank bits.** UA<17:16> become ones on a trap, LIT<17:16> on a
  transfer to the bus through the literal path, 0 on a transfer through
  the dispatch register and on JZ, and keep their value otherwise
  (companion §2.4, §4.7; `seq-branch-timing`). They select no word and
  appear only in the host's reads of the micro-address.
- **Marks.** A transfer to the bus while it carries the literal, under a
  LIT-VERT other than NA, sets `NEXT-ADDRESS-EVERY-FORMAT`; a counter load
  under the same conditions sets `COUNT-EVERY-FORMAT`; a trapped word or
  an untaken branch sets neither (`design-microword.md` §5.6).
- **Macroinstructions.** A slot starts a macroinstruction when its word
  carries WCS-SP-4, the slot's source for the bus is the dispatch
  register (`slot->br_bus_src_sel` is BR-BUS-SRC-SEL 1; a slot that
  takes a trap never qualifies, since `substitute_trap()` replaces the
  word's selection with the literal path's), and the 2910 takes the next
  address from the bus (`SEQ_NEXT_BUS`). `sequence_next_address()` tests
  this where it installs the 2910's result and records the effect
  `SEQ_FX_MACRO` with the bus's 16 bits, the dispatch register's value,
  as the code (section 5.5); the commit counts it (section 6.1, phase
  4). The effect changes nothing in the machine: it serves the front
  panel's feed, and a skipper refuses a period that holds it, as it
  refuses every effect but the bundle and the sample (sections 6.9,
  6.17). That such a word is a dispatch call and its code a dispatch
  code is TMC's convention, not the hardware's: in the 6.1.04 image
  WCS-SP-4 marks exactly the six dispatch cycles' calls through the
  register, each of which takes a request's first FIFO word, and the
  sequencer is not known to read the bit (companion §§3.12, 4.4; reading
  seq-spare-bits; research survey §71, findings 1, 2 and 5). A jump
  through the register without the bit, such as an IMP step's closing
  jump, starts nothing (`design-panel-page.md` §6.5).

The sixteen conditions (companion §2.3), read from committed state:

| Code | Condition |
|---:|---|
| 0 | false |
| 1 | `saved_global` |
| 2, 3 | shift register bit 31, bit 0 |
| 4 | I/O ready: true on every machine (decision D34) |
| 5 | IFOR: the holding register is full (`seq-ififo-model`) |
| 6 | the output FIFO half full, as the Nexus returns it (section 6.6) |
| 7 | the output FIFO empty, as the Nexus returns it |
| 8, 9, 10 | the latched zero, carry and negative |
| 11 | IFOR and not I/O ready: false on every machine (decision D34) |
| 12, 13 | the latched RAM31 and RAM0, or `ram-end-undefined` |
| 14 | the host's time-sharing request (below) |
| 15 | undefined: the word never executes |

Condition 6, the half-full flag the Nexus returns, rests on
`seq-fifo-lines`, which gives its threshold, and on
`nexus-signal-path`; condition 7, the empty flag the Nexus returns,
rests on `nexus-signal-path` alone (section 6.6). Condition 14 is UCSR0
bit 29 when time-sharing bit 2 is 0, and bit 30 when it is 1 (companion
§2.10).

I/O ready is the Nexus's ready signal, and each sequencer sends the Nexus
the AND of its own two ready inputs (manual §11.1). Decision D34 makes
the line read 1 on every machine, with or without a framebuffer
(`design-framebuffer.md` §6.11): TMC's I/O microcode tests it only in
order to wait, so its loops fall through and run at the time their
clock fields set, and no source says when a board drops it. How the
Nexus combines the sequencers' signals across a gang is unknown and
moot, since every combination of ones is 1. A word that tests condition
4 or 11, under an instruction that uses the test, marks
`io-ready-always` in `seq_marks` bit 29, in the one place the core
evaluates the condition (section 6.13); a word under JZ, JMAP, RFCT,
RPCT, LDCT or CONT, and a trapped word, marks nothing for it. No word of
the image tests I/O ready outside the I/O and framebuffer routines, and
cold boot's one I/O-system macroinstruction does not test it (the
decoded image, the count of section 12), so cold boot records no
`io-ready-always`.

### 6.5 Reset, RUN, the reset word, breakpoints

A core is in one of four run states, derived from UCSR0's RUN and RESET
bits and `breakpoint_held` (section 5.1), which host writes to UCSR0
change at their place in the stream (`design-timing.md` §6.6). A write
reaches every core of the host's write group (`design-partitions.md`
§6.3), so the cores of a gang change state together.

| State | Entered when | Slots |
|---|---|---|
| reset | a write sets RESET | none |
| halted | RUN clear and RESET clear | none |
| running | RUN set, RESET clear and not held | one per slot |
| held | `breakpoint_held` is set (below) | none |

**The stop transition.** RUN, RESET and `breakpoint_held` change only
at a commit, a slot's (section 6.1, phase 4) or a host operation's
(`cm2_seq_commit()`, section 7.2), and at restore: a skip applies
periods that change none of them (section 6.9), and creation starts
every core halted. Every commit belongs to a batch, which opens before
its first change and takes `seq_running_mask()` then, and ends in
`seq_commit_end()` (section 7.1), the one place where a core's change
from running to not running, its stop transition, takes effect, whatever
caused it: RUN cleared, RESET set, a breakpoint hold or any other cause.
For each core that ran when the batch opened and does not after it,
`seq_commit_end()` sets `slots_running` to 0 (section 5.1) and takes the
halt sample of its section at the next cycle to issue (section 6.14).
The transition is found by comparing run states, never by asking what
the commit did, so a cause of stopping needs no code of its own to take
its halt sample. Restore, which writes run states whole, ends in the
same transition, in `seq_restore_state()`, as if every core had run
before it, so every core it restores not running takes its halt sample
(section 5.9).

That run states change nowhere else, and that no batch ends without its
transition, hold by construction. `seq_t` is opaque, one private writer
in `seq.c` is the only code that writes its cores, and every writer
requires the open batch of its kind and key. A batch opens explicitly,
before its first change, and an open while one is open fails with
`CM2_ERR_INTERNAL` and changes nothing (section 7.1). No caller can skip
`seq_commit_end()`: only the batch operations of `seq.c` open and end a
batch, each in one call (section 7.1), and a skipped end inside `seq.c`
would be found at the next open, before the halt sample it owed could be
lost.
The rule is always on and costs one comparison per commit, and it needs
no list of the callers between two commits: the scheduler, the FEBI,
the native API and a test all reach a core's registers only through the
functions of section 7.1 that call the writer.

**Reset.** A write that sets RESET empties both FIFOs, the output half
registers and any pending output word, and marks the holding register
empty, which keeps its last word for the D bus; clears the pending trap,
the host's trap request and the trap enable; clears `pipe_op` and
`breakpoint_held`; sets `reset_word_next`; and makes the pending records
of the reset cores' sections those of the reset word, which the commit
does itself through `cm2_timing_reset_pending()` with the mask of those
sections (section 7.2; `design-timing.md` §7.2). One function,
`seq_reset_image()`, gives these changes to the registers: it applies
the `host` reset rules the state schema declares for every register, a
value or `keep` each (`design-state-schema.md` §6.5), to a copy.
`seq_host_commit_core()` installs the image whenever the registers it
writes have RESET set, and empties both FIFOs' chips, so a core held in
reset always equals its image with empty chips (*inference*, part of
`seq-reset-effects`: a reset held active keeps clear what it clears):
restore requires it (section 5.9), and every batch end checks it
(section 7.1). The reset word's record has CLK-CNTL, REF-CNTL and
SYNC-CNTL 0, so D-bus source 4 reads them cleared, as the board's reset
clears the pipeline register they are latched from (section 5.1). The
write issues no bundle: the reset reaches the array side through the
reset word, which its core executes in its first slot after the reset is
released (design §4.1, §4.2). The FIFO resets are drawn. The board's
reset signal, which UCSR0 bit 1 sets, drives:

- RESET A L, to the input FIFO chips' reset pins and the read PAL U140;
- RESET C L, to the output chips' reset pins, the clear pins of the output
  half registers and the write PAL U216;
- RESET B L, a third net, which clears pipeline registers.

RESET A L also clears the bus-select register U228 (SEQSCH sheets 1, 3, 4,
27). TMC's 1991 FIFO test expects both FIFOs empty after a reset that
follows a fill (research survey §31, finding 1). The holding register has
no clear pin (SEQSCH sheet 1). That U140 marks it empty after a reset, and
that reset leaves the trap enable clear, are the reading
`seq-reset-effects`. Cold boot does not depend on the first: it drains
the input FIFO before each restart. The one SET-UC-TRAP-ENABLE it issues
reaches the microcode with argument 0, after RESET-2901-REGISTERS has
cleared the argument mask, and disables traps; so cold boot ends with
traps disabled unless a later restart's reset sets the trap enable,
which no source shows and the reading excludes. What a reset does to
the enable is unknown on the board, since the trap logic's PAL
equations are not drawn (manual §16.4, §22 question 13; companion §4.4,
§4.7; research survey §45). The loader's
CM-error handler pulses reset (UCSR0 0x1CE, 0x1CF, 0x1CE) with every
error mask set and no restart, then takes
host traps 4 and 6 and drains both FIFOs (manual §10.3; research survey
§28, finding 8). So its drains find nothing the sequencer held before the
pulse. Registers, MADDR, the chip select, the scratch counter and RAM,
the shift register, the error latches, the performance monitor and the
control store keep their values: reset clears pipeline fields, not the
datapath (SEQSCH sheet 27).

**Start.** When RESET is clear and RUN is set, the core runs from the
first slot that begins at or after the write. If `reset_word_next` is
set that slot executes the reset word: the pipeline register as reset
leaves it. Reset clears the registers of SEQ-I and BR-BUS-SRC-SEL, the
encoded controls, the loads and writes, OP, the timing codes and
BREAKPOINT (companion §4.8). So the reset word is a JZ, a jump to
address 0 that empties the stack, which loads, writes, pushes and pops
nothing, with a timing record all zero, 4 ticks. The registers of the
other fields, BR-CNTL, the literal, PERF-MON and the ALU fields among
them, have no clear (companion §4.8), and no source says which word's
values they hold after a reset, since none says whether the pipeline
register is clocked while the core is halted or in reset. The model
gives each the value that changes nothing: the ALU writes no register or
Q and the status keeps its committed value; the section receives the
idle record; JZ tests no condition (section 6.4); and PERF-MON leaves
the monitor's sticky mode and one-slot count as they were, as the last
executed word's code would, acting again. The reset word marks
`seq-pm-model` when the one-slot count it keeps is not none, the one
case in
which a count rests on that choice. It takes no parity check: reset
clears VAL UW PE, which keeps the parity checker from flagging the
cleared word (companion §4.8). In everything else its slot is like any
other:

- the holding register refills (section 6.6); ENC-FLD-A is 0, so
  nothing pops;
- the error latch takes the section's error lines (section 6.14);
- the trap decision runs (section 6.8); reset has cleared the trap
  enable and the word forces no trap, so only a host vector can be
  decided there;
- choosing address 0 is a transfer like any other, so a word there with
  BREAKPOINT set holds the core (below).

The next slot executes the word at address 0, with its sequencing
replaced by the trap's jump when the reset word's slot decided a host
vector. This is the start the loader's routine is named for: reset
clears the pipeline register's SEQ-I to JZ, the trap logic passes it
with no trap pending, and JZ goes to 0 and empties the stack (companion
§4.8; IDT410 p. 6). The reading is `seq-start-at-zero` (*inference,
strong,* in the companion), marked in the reset word's bundle; the
values the model gives the uncleared fields are part of it, and the kept
monitor flags are also part of `seq-pm-model` (section 16.2). Plan Stage
3's exit criterion 2 names this inference.

**Halt.** A write that clears RUN stops the core after the slot that
began before the write; a write that sets RUN again resumes at
`next_address`, with no reset word.

**RESET ERROR** (UCSR0 bit 2) clears the error latches and holds them
clear while it is set; no composite error arises from them meanwhile
(section 6.8).

**DIAGNOSTIC MODE** (UCSR0 bit 3). The March 1987 definition forces the
opcodes and controls sent to the boards to no-operations in this mode
(DEF5 p. 14); nothing says what the 1991 board does. The loader sets the
bit only while the sequencer is halted (manual §10.3). TMC's 1991
sequencer diagnostics run the sequencer with the bit set by default and
expect its own units to work (*inference, strong*, research survey §33,
finding 12), which fits DEF5's description: the mode acts on what the
sequencer sends to the boards, not on the sequencer. A slot that runs
with the bit set therefore executes its word and marks
`seq-diagnostic-mode` (*inference*). It raises the modeled stop
`diagnostic-mode` instead when the word's own record is not idle by the
array's own test (below).

**How the computation tells an idle bundle.** The decision reads only
the word, committed UCSR0 and the array's configuration, never a sample,
as every stop's (section 6.1). In phase 1 the scheduler forms the word's
own record, `microword_form()` of the word with a zeroed datapath view,
which holds what the word itself sends and none of the datapath's
values, and asks the array's one idle test, `cm2_array_record_idle()`,
whether that record is idle (`design-array.md` §6.15). The test is the
array's, by action: a record is idle when every cycle it decodes to has
opcode NOP and no action it selects declares a stop, an error, a bus, a
part use or an item it loads. So a word that acts only on the
sequencer, such as ENC-FLD-A 15, which clears the performance monitor
and leaves its code in the record, sends the array nothing and runs,
where a comparison with the all-zero record would stop it. The
computation receives the answer as `own_idle` and decides at its first
step, with the faults. The datapath's values, MADDR and the data merged
into INSTR and into the FPU's instruction among them, matter only to an
action that reads them, and an idle record selects none. The stop, or
the mark, then leaves through the effects record like every other: the
stop as the record's stop, decided in the decision pass before any
sample, and the mark in `seq_marks` of the section record formation
fills, which is what the array receives.

**Breakpoints.** When the word at `next_address` has BREAKPOINT set and
`breakpoint_released` is clear, the core enters the held state before
executing it: `breakpoint_held` is set, so UCSR0 bit 4 reads 1, and the
trap image takes the word's 18-bit micro-address and raw word. The hold
is decided where `next_address` comes to name such a word: by the slot
that chooses it, which reads the word's BREAKPOINT bit through the
`const` store and has the effect `SEQ_FX_HOLD` (section 6.1, step 8), or
by the commit of a host write that sets RUN while `next_address` names
such a word and no reset word is pending. A host write with CONTINUE set
clears `breakpoint_held`, sets `breakpoint_released` and so returns the
core to running; the word then executes once and the flag clears. The
rev 4 documentation says the bit holds the sequencer until the host
continues (rev-4-uwdefs); that the hold comes before the word and that
the image shows it follow TMC's host-trap diagnostic, which sets a
breakpoint at a trap vector and reads that vector's address back from
the saved micro-address (companion §4.7). The reading is
`seq-breakpoint-hold`. No word of the image sets the bit.

**A breakpoint on vector 0 or 3.** The slot that takes vector 0 or 3
saves the trap image (section 6.8) and chooses the vector's word as the
next word; when that word has BREAKPOINT set, the same slot decides the
hold. The hold then keeps the trap's image and saves none of its own.
No source covers the case, so this is part of `seq-breakpoint-hold`
(*inference*), and the slot marks it (section 6.13). The other reading
would destroy information: the held word's address is fixed by the
vector, 0x3FFF0 plus its number, and its raw word is the store's word
there, both known to the host that set the breakpoint, while the
trapped word's image exists nowhere else, and the host's error handler
reads it to report the error (companion §4.7). A host vector saves no
image, so a breakpoint on vectors 4 to 7 meets none and saves its own,
which is the case TMC's diagnostic reads.

### 6.6 The FIFOs

**The input FIFO.** Four 7201A chips of 512 x 9 bits hold 512 words of
32 bits and a parity bit (SEQSCH sheet 1). The microcode reads the head
from registers clocked by the chips' read strobe, which the PAL U140
makes on its own clock and which also drives IFOR (SEQSCH sheets 1, 38;
companion §2.10). The model:

- **Push**, by the host only, between slots: accepted when the chips
  hold fewer than 512 words and the core is not in reset; the word and
  its parity flag join the chips. A push on which the FEBI forces a
  parity error carries a false flag, which stays with the word
  (`design-febi.md` §6.3). A push while the chips hold 512 words is
  dropped and changes nothing: the board acknowledges the write, the
  chips ignore it and nothing records it (SEQSCH sheets 1, 2, 7, 8, 42;
  IDT7201 p. 4; research survey §31, finding 3). The FEBI completes the
  transfer (`design-febi.md` §6.2, `febi-ififo-full`). A push while the
  core is in reset raises the modeled stop `push-in-reset` (section
  6.15). One pure function, `seq_ififo_push_outcome()`, decides among
  the three, and every host push goes through one funnel,
  `seq_ififo_host_push()`, which applies it (section 7.1).
- **Refill**, in every running slot, after the slot's pop: when the
  holding register is empty and the chips hold a word, the oldest word
  moves into it and IFOR becomes true. A word whose parity flag is false
  latches the input-FIFO parity error as it moves (status bit 6). The
  slot computes the refill with everything else and its commit applies
  it (section 6.1, step 12).
- **Pop**, by ENC-FLD-A POP-IFIFO: the holding register empties, and the
  same slot's refill takes the next word, so a routine can pop words
  back to back. A pop of an empty holding register does nothing.
- **Read**, by the D bus: the holding register's word without removing it;
  its last word when it is empty, which the dispatch wait loop reads on
  every pass and discards.

The prefetching holding register, its refill at the end of a slot, the
ignored pop and the parity check at the refill are the reading
`seq-ififo-model`, from the board's structure (companion §2.10) and the
7201A's behavior: it drives its outputs only while its read strobe is
active, advances on every read, and ignores a read while empty (IDT7201
pp. 4, 10). A host push becomes visible to a branch on IFOR two slots
after the push's place in the stream: the first slot's commit refills,
the second slot reads. TMC's 1991 FIFO test shows the prefetch and the
capacity: one push to a core that pops nothing leaves the chips empty,
and the chips report full after 513 pushes (research survey §31, finding
2).

**The output FIFO.** Four 7201A chips through two half registers per half
(SEQSCH sheet 3; companion §2.10):

- **Push**, by a microword, at commit: YBUS-DEST-SEL OFIFO pushes the
  whole Y bus and clears both half registers; OFIFO-LO loads the low half
  from Y<15:0> and pushes when the high half is already loaded, OFIFO-HI
  the high half from Y<31:16> likewise, and the push clears both. A half
  loaded twice before its partner keeps the second value. A push while
  the chips hold 512 words becomes the one pending word, and the commit
  of the next host pop writes it to the chips after the pop. A word that
  would load the output registers (YBUS-DEST-SEL OFIFO, OFIFO-LO or
  OFIFO-HI) while a word is pending raises the modeled stop
  `ofifo-overrun` (section 6.15). TMC's 1991 diagnostics expect the
  pending word to be delivered after the 512 before it, and none of them
  pushes again while it waits (research survey §31, finding 4). The
  word's parity flag is good unless the pushing word sets
  ENC-FLD-B OFIFO-PARITY-ERROR. These details beyond the documentation's
  push rule are the reading `seq-ofifo-model`. Beside the pushed word
  the push stores the quarter tag of the chip-select register as
  committed before the slot, not as the pushing word loads it, whether
  the word joins the chips or waits as the pending word (section 5.6).
  The board latches QTR with the word's upper half, and its QTR PAL
  takes a copy of chip-select bits 11:8 delayed by two clock stages
  (SEQSCH sheets 3, 34); the two agree unless the chip select's section
  changes within the two words before that load or between it and the
  push (`design-partitions.md` §6.3).
- **Pop**, by the host only, between slots: the oldest word, its parity
  flag and its tag leave the chips, when they hold one, and the host
  receives the word and the flag; otherwise the pop finds nothing and
  nothing changes. A pending word then moves into the chips, after the
  removal, with its tag. A word whose flag is false is removed like any
  other, and the FEBI reports the parity error, so a bad word never
  sticks at the head (`design-febi.md` §6.3).

**Lines.** From committed state, after the slot's commit:

| Line | True when | Reading |
|---|---|---|
| `ififo_full` | the input chips hold 512 words | IDT7201 full flag |
| `ififo_half` | they hold more than 256 | IDT7201 p. 4 |
| `ififo_ready` | they hold at most 256 | `seq-fifo-lines` |
| `ififo_empty` | the input chips hold no word, whatever the holding register holds | TMC's 1991 FIFO test (research survey §31) |
| `ofifo_full` | the output chips hold 512 words | IDT7201 flags |
| `ofifo_half` | they hold more than 256 | IDT7201 flags |
| `ofifo_empty` | they hold none | IDT7201 flags |
| `ofifo_ready` | they hold a word | manual §10.2 |
| `exception` | the composite error (section 6.8) | `seq-composite-error` |

`ififo_ready` means room for at least 256 words (manual §10.2).

The chips' flags reach the host and the Nexus only through the flag PAL
U186, the read PAL U140 and the write PAL U216, whose equations are not
drawn (companion §2.3, §2.10; `design-febi.md` U3), so a line that
depends on them carries its reading in its own provenance bits (section
5.6) wherever the readings it was chosen among would give it another
value, and the FEBI records the reading when HSTAT or an interrupt
request uses the line (`design-febi.md` §7.2). For `ififo_ready` those
readings are the half-full flag inverted, "not full", and a count that
includes the holding register; they agree below 256 words and at 512, so
the line carries `seq-fifo-lines` only while the chips hold 256 to 511
words. `ififo_empty` follows TMC's 1991 test, which reads UCSR0 bit 18
as empty while the chips are empty and the holding register full
(research survey §31, finding 2); the bit's net, U140's LOCAL IF EMPTY
H, has no drawn equations. *Inference:* HSTAT's input-empty bit carries
GBUS IF EMPTY, another U140 output, through the Nexus, whose logic is
not drawn; no test reads it with a word in the holding register. So in
that one case, chips empty and register full, the exported line carries
`seq-ififo-model`, and so does every reading of it through the Nexus:
HSTAT's input-empty bit and UCSR0 bit 22, the Nexus's input-empty line
(manual §10.2). UCSR0 bit 18 carries nothing, since it is LOCAL IF EMPTY
H, the net the test reads (section 7.2).

**Conditions 6 and 7** read the Nexus's returned output half-full and
empty lines, from committed state: the board registers the returned
lines before the condition multiplexer (SEQSCH sheets 2, 21, 38). The
members of a group have equal FIFO lines at every boundary
(`design-partitions.md` invariant M6), so whatever the Nexus combines
over the group is each member's own value, and the core reads its own
`ofifo_half` and `ofifo_empty` under the reading `nexus-signal-path`
(`design-partitions.md` §6.4). Condition 6's sense is drawn: input 6 is
the registered NEX OFHF, the Nexus's half-full line (SEQSCH sheets 2,
21, 38). TMC's 1991 branch test makes it true from 257 words,
`ofifo_half`'s threshold (companion §2.3; research survey §31, finding
5). That threshold, which the test gives through the assembler's naming
rule, is the reading `seq-fifo-lines`.

### 6.7 MADDR, the twenty lines, bounds and NEW PAGE

**MADDR holds lines, not an address.** The three MADDR PALs register the
address the ALU computes, rearranged by the memory-size code of register
2, and the board drives those twenty lines bit for bit to the processor
boards (manual §5.3; SEQSCH sheets 29, 35). TMC's MADDR test loads each
pattern under each code and reads the lines back on the D bus (manual
§5.3, after `uc-maddr.sbin4`). A word with LD-MADDR MADDR loads, from p,
the 2901 output's bits 19:0:

| Line | Code 0 (64K) | Code 1 (256K) | Code 2 (1M) |
|---|---|---|---|
| 19 | p19 | p19 | p19 |
| 18 | p18 | p9 | p9 |
| 17 | p17 | p17 | p18 |
| 16 | p16 | p8 | p8 |
| 15:8 | p15:8 | p16:9 | p17:10 |
| 7:0 | p7:0 | p7:0 | p7:0 |

The test accepts p18 or p9 on line 18 under code 1, by inference two
versions of the sequencer (manual §5.3); the model drives p9, the
version under which the sequencer and SPRINT agree on every pin of a
1,048,576-bit memory (research survey §23, finding 8), as the reading
`seq-maddr-line-18`, marked when a load under code 1 has p9 and p18
different. Code 3, which the loader never writes and no source
describes, raises the modeled stop `maddr-code-3` at a load. MADDR is
loaded from the 2901 output, not the Y bus, so a word can load MADDR
while the bypass drives the Y bus (companion §2.1).

The section record's `maddr` is the lines after the word's own load
(`maddr-same-word`, `design-microword.md` §6.5). The array maps lines to
DRAM cells by the processor boards' wiring, rows on lines 8-15, 17 and 19
and columns on lines 0-7, 16 and 18, a memory of 2^m bits decoding lines
0 to m − 1 (manual §5.3, *inference, strong*), so under the matching code
a memory decodes p modulo its size, and under the 1-Mbit code before the
probe the smaller memories alias as the hardware's do. That mapping is
`design-array.md`'s (§5.5). With it, a 262,144-bit machine answers cold
boot's probe 0x100, as the hardware does (section 6.16), and the array
refuses no memory size.

**Other readers of MADDR** take the lines too, because the lines are all
the boards receive: the I/O boards' register numbers, below 256 in the
image and on lines 7:0, which no code moves; the matrix boards'
configuration EEPROM, which TMC's routines read and write under the
1-Mbit code "to shuffle the address bits right" (manual §5.3), so its
model decodes the lines as that code places them; and the direct CM path,
which reaches memory through the array's row accessor. Their models
belong to `design-matrix-board.md` and `design-framebuffer.md`.

**SPRINT's addresses.** In indirect addressing each node's SPRINT chip
drives the DRAM address pins itself, with a row and a column it forms
from its address p by its own memory-size field: under the 1M setting
its RAS/CAS register holds p, column in bits 9:0 and row in bits 19:10,
and the smaller settings move the address's bits down (manual §5.3). A
processor and SPRINT reach the same cell for the same address only
through the board's wiring, so the array must take SPRINT's address
through that wiring too: it places SPRINT's RAS/CAS register on the
lines wired to the same pins and decodes those lines as it decodes
MADDR's, with one wiring table for both. Under the 1M and 256K settings
the lines it gets are the sequencer's rearrangement of p for the same
code (with p9 on line 18 under 256K), and under the 64K setting they
agree on lines 0 to 15, all a 65,536-bit memory decodes. On a 1M
machine, a processor write at p = 0x400 and a SPRINT read of 0x400 both
reach lines 0x100 (`design-array.md` §5.5). SPRINT's reserved setting 3
is `design-sprint-fpu.md`'s, as code 3 is this document's.

**Bound registers.** LD-MADDR codes 1, 2, 4 and 5 load the user window's
lower and upper bound and the scratch window's lower and upper bound from
the 2901 output's bits 19:4 (companion §2.8; SEQSCH sheet 30).

**The bounds check.** Two Am29337 checkers take the 2901 output's bits
19:4, before the rearrangement (manual §5.6; SEQSCH sheet 30). With v
those bits and ul, uh, sl and sh the bound registers, the model forms
the three errors as the drawing does, each from its own comparisons
(companion §2.8): below when v < ul, above when v > sh, and between when
uh < v < sl. Each latches on its own, so one address can latch two. For
an address loaded into MADDR every bound is inclusive, so a bound admits
all 16 addresses of its block: the 1991 field definitions state it
(manual §5.6, after rev-4-uwdefs, LD MADDR); TMC's 1991 MADDR diagnostic
expects it at the scratch window's upper bound and the user window's
lower bound; and cold boot's memory check, in this model, completes only
with it (research survey §36, finding 7; §38). The March 1987
single-window design had made the upper bound exclusive (DEF5 p. 7). On
windows in order these errors are rev-4-uwdefs' rule, an address legal
in either window. Windows pass through other orders while a program
reloads them one register at a time, and then an address inside one
window can still latch: TMC's Lisp boot notes that the rev 4 board needs
the scratch registers set before the user window's, a constraint that,
by inference, matters only if the comparisons are separate (manual
§5.6). BOUND-CHK 0 latches the errors in status bits 7 (below), 8
(between) and 9 (above) at commit (SEQSCH sheets 22, 30). The datapath
view's `bound_error` reports a failing comparison whatever BOUND-CHK
says, as the opcode PAL receives it (`design-microword.md` §5.6).

One reading, `seq-bounds-model`: in a word that does not load MADDR, one
that loads nothing or loads a bound register, the checkers compare as
for a MADDR load, inclusively and with the bound registers as committed,
and BOUND-CHK 0 latches a failure. The sources describe the check only
for MADDR loads (every edge TMC's diagnostic probes is one), and the
drawing gates the errors with BOUND-CHK alone (SEQSCH sheets 22, 30).
Two kinds of word meet the reading:

- the linker's dispatch-table words, which load nothing, ask for the
  check and put 0 on the ALU output (companion §3.10). Every window
  that cold boot, the Lisp boot and the timesharing daemon set has a
  user lower bound of 0, so under the reading every dispatch checks
  address 0 and passes (manual §16.4; research survey §38, finding 4);
- a checked word that loads a bound register, which the model compares
  with the bound it replaces. TMC's MADDR diagnostic expects otherwise:
  after raising the scratch upper bound with such a word it expects no
  above-window error (research survey §38, finding 6), so the
  diagnostic fails under the model. The 1991 product's bound loads all
  ask for no check.

The registered PAL U292, which decodes LD-MADDR's three bits into the
checkers' carry and signed-compare inputs, could give these words
another edge rule or suppress their comparison, and the error PAL EREGA
and the checkers' limit registers run on different clocks (SEQSCH sheets
22, 30); their equations settle the reading. It is marked by every word
with BOUND-CHK 0 that does not load MADDR, whether it latches or not,
since a different comparison could change either outcome.

**NEW PAGE.** The new-page PALs compare, in a word that loads MADDR, the
address bits the code places on row lines with the lines that hold them,
and NEWPG C combines the comparisons with the page mode into the
registered new-page signal (manual §5.4; SEQSCH sheet 29). On the lines
the comparison is simply between the row lines, 8-15, 17 and 19, of the
old and the new value: the code has already placed each row bit on its
line, which is why NEWPG C needs no code. NEW PAGE is set for a word
that loads MADDR when the page mode is "fault always", or when it is
"normal" and the row lines differ; never in "fault never"; and never in a
word that does not load MADDR. The page mode is the one after the word's
own ENC-FLD-A (`page-mode-same-word`, marked when the word changes the
page mode and the two modes would give different NEW PAGE values). The
comparison of row lines is the reading `seq-new-page-rows`, which also
counts a change in a row line above the installed memory's size, since
the PALs see the code and not the size (manual §5.4 leaves that
unknown); it is marked by every word that signals NEW PAGE. NEW PAGE goes
into the timing record (`design-timing.md` §5.3) and lengthens the next
slot (`design-timing.md` §6.3).

### 6.8 Traps and error conditions

**Error latches.** Status register 1's bits latch at commit (manual §8.5;
companion §4.7):

| Bit | Set by |
|---:|---|
| 1, 2 | the CM error line of half 0 (lower) and of half 1 (upper) |
| 5 | an executed word with even parity |
| 6 | a refill of a word with bad parity; ENC-FLD-B 7 |
| 7, 8, 9 | a failing bounds comparison in a word with BOUND-CHK 0 |
| 12, 13 | the scratch counter stepping past its top or below 0 |
| 14 | a push that leaves 33 entries on the stack |
| 15 | a D-bus read of a scratch word with bad parity; ENC-FLD-B 7 |
| 18 | FORCE-TRAP |

Bits 1 and 2 take the error lines of the core's section, sampled three
of the section's bundles after a marked one (section 6.14;
`seq-cm-error-halves`; `design-array.md` §6.10). Bits 3 and 4, the I/O
errors, are never set: the framebuffer raises no I/O error
(`design-framebuffer.md` §5.8, `fb-status`); bits 10 and 11, read-data
parity, are never set (`seq-rdata-parity`: no source says when the check
fires, and the 1991 slice reads take all ones from sections without the
chip, where a parity check would fire on every read if it were active,
manual §5.7); bit 20, the sync error, needs a clock glitch the model has
no way to make.

**The composite error.** An error PAL combines the latches under UCSR0's
three masks into UC ERROR, sent to the Nexus, and LOCAL ERR, status bit
0 (companion §4.7). The model: the sequencer errors (bits 5-15, 18 and
20) count unless UCSR0 bit 6 masks them, the CM errors (1 and 2) unless
bit 7 does, the I/O errors (3 and 4) unless bit 8 does; the composite is
true when any counted latch is set. It is status bit 0 and the
`exception` line of the core's lines. The Nexus returns to every member
of a group the OR of the group's committed composite errors, which one
accessor, `seq_group_error()`, forms for every consumer
(`design-partitions.md` §6.5, `nexus-error-combine`): that OR is the
trap logic's NEXUS ERROR input and status bit 31, and over a host's
write group it is the CM exception the FEBI reports. In a group of one
the OR is the core's own composite error. The diagnostics establish
this path for the forced trap and the two parity errors (companion
§4.7); for every other error it is the reading `seq-composite-error`.

**The trap decision.** The TRAP PAL is a registered PAL that sees every
trap source (companion §4.7; SEQSCH sheet 22). In slot c the core decides
the vector for slot c+1, in this order (`seq-trap-model`):

1. **Vector 0** when traps are enabled and either the executing word has
   even parity and UCSR0 bit 6 is clear, or NEXUS ERROR, the OR over the
   core's group of the composite errors committed before slot c, is
   true. The parity error is a direct input of the TRAP PAL; every other
   error reaches it through the Nexus as NEXUS ERROR, so it traps a slot
   after it latches.
2. **Vector 3** when the word issues FORCE-TRAP, whatever the enable and
   the masks: TMC's trap diagnostic expects the forced trap taken in all
   three configurations it tries (companion §4.7, *inference, strong*).
3. **Vector n**, 4 to 7, when the host's request register holds n,
   whatever the enable and the masks (companion §4.7). Deciding it
   clears the request, in slot c. The board clears the request register
   with CLR HM TRAP, which the TRAP PAL registers together with the
   vector (companion §4.7); a request left set until the taking would be
   decided again in slot c+1 and trap twice (*reading,*
   `seq-trap-model`).

Vectors 1 and 2 are never produced. The order is the March 1987 design's
priority (DEF5 p. 18). With the forced trap's own composite error arriving
a slot later, when vector 3 has already disabled traps, the order gives
vector 3 for a forced trap that also latches an error, which is what the
1991 diagnostic expects; that explanation is the companion's second
(companion §4.7).

**Taking a trap.** In slot c+1 the executing word's sequencing is
replaced by an unconditional jump through the literal path, and the
branch-address bus carries 0x3FFF0 plus the vector: the bank bits become
ones and the next word is the one at 0xFFF0 plus the vector, since the
store ignores bits 17:16 (companion §2.4, §4.7). The jump ignores the
word's condition (section 6.4). The word's other fields execute, because
the TRAP INST PAL replaces only the instruction and the branch-source
select (companion §3.7; `seq-trap-model`). Vectors 0 and 3 also keep RUN
and clear the trap enable, in time for slot c+1's own decision, so that
slot decides no vector 0, as section 6.16's forced trap needs; the clear
wins over a TRAP-ENABLE in the trapped word (*inference:* no source
orders the two; `seq-trap-model`). They save the trap image when the
trap is taken, in slot c+1: the 18-bit micro-address of the word that
executed in slot c, which slot c's decision keeps in `trap_address`
(section 5.1), and the raw word the store holds there. For vector 0 by
the composite error, slot c is the slot after the one whose commit
latched the error, so the image holds the word that executed while the
error crossed the Nexus, not the word that caused it (*reading,*
`seq-trap-model`). Saving at the taking, not at the decision, keeps a
breakpoint hold decided in slot c from losing its image: the hold saves
the held word's image in slot c, the trap waits while the core is held,
and its image replaces the hold's only when the core runs again and
takes the trap (section 6.5). A hold that slot c+1 itself decides, on a
vector word with BREAKPOINT, keeps the trap's image (section 6.5). Host
vectors change neither the enable nor RUN and save nothing (DEF5
p. 18).

The vector words of the image fit these rules: those at 0 to 3 loop on
themselves without enabling traps, and those at 4 and 5 enable them
(companion §4.7). Whether vectors 0 and 3 clear RUN on the 1991 boards is
unknown (companion §4.7): the March 1987 design clears it, and the 1991
diagnostic reads the vector-3 word's own jump in the micro-address after
a forced trap, which fits a core that kept running. The model keeps RUN,
under `seq-trap-model`; the loader writes RUN with every trap request
either way (manual §10.3).

**In a gang.** A microword parity error traps its own core a slot
before the other members, which take vector 0 when the OR reaches them;
every other error traps the whole group in the same slot; a forced trap
is each core's own; a host trap request reaches every member of the
write group at once (`design-partitions.md` §6.5). A core whose trap
came through NEXUS ERROR while the group's composite errors differ marks
`nexus-error-combine` (section 6.13). A member that does not execute
keeps an error line pending in its section out of its composite error,
and so out of NEXUS ERROR, until it runs again; the halt sample it took
when it stopped recorded that reading, so no trap decision records it
(section 6.14).

### 6.9 Idle skipping

Design §8.3 skips idle stretches when every clocked component reports a
nonzero quiescence horizon. For the sequencer, "the next state equals
the current state, apart from counters that advance in closed form"
(design §3) is read over a period: every p slots the running cores
return to the slot environment they started from (section 5.7:
everything a slot reads besides its word and the memories), apart from
counters whose advance and whose first effect are computed in closed
form. Cores that do not run are outside the period and unchanged by it,
and their sections are outside every bundle's mask
(`design-partitions.md` §6.10). The array's horizon is infinite while
its bundles are idle and it is quiescent (`design-array.md` §6.15); the
FEBI's is the time of its next scheduled event (`design-febi.md` §5.5).

**The argument in brief.** Five facts carry it. A summary is made only
from a period the reference path has just executed, and lives only
while every stepped slot follows its log with no effect but its
bundle, which keeps the memories as that period read them (section
5.7). Eligibility shows that such a period repeats: everything a slot
reads is in the slot environment, which returns to its value but for
one counting register and the monitor's count, and the read sets show
that the counter reaches only its own update and one test. Before each
application the head re-check confirms that the next period starts as
the observed one did ("The head re-check"). The test's value at the
head fixes how many further periods repeat ("How many periods"). The
skipped periods' effects go through functions defined as equal to
their stepped forms: the array's periodic repeat, the cost model's
period advance and `seq_pm_advance()` ("Applying it"). The induction
of "Why it equals stepping" joins the five.

**Finding a period.** While no summary lives, when a slot transfers
control to an address not above its own in any running core (a loop's
backward branch, or a branch to itself), the scheduler takes every
running core's next address as a candidate head ("Cores out of
phase"). A head named where not every running core branched back is a
candidate for an idle summary alone: an active log drains the queue
run-ahead fills, at its audit's begin and at every slot it logs
(section 6.17), and groups running programs of their own would open
one at nearly every backward branch; with `seq-idle-skip` off, such a
head opens no log. Unless the head is in back-off, the scheduler
captures the slot environment and then steps the next slots as usual
while it logs, for each slot, every running core's address, effects
record, bundle and timing records. The log ends when every running
core's next address is its head again after p slots, p at most the
array's `CM2_ARRAY_PERIOD_MAX` (32), or fails when that many slots pass
or a slot's effects record has any `kinds` bit but `SEQ_FX_BUNDLE`
(with `seq-active-skip` on, also `SEQ_FX_SAMPLE`, and section 6.17's
additions to the log). The observed period was executed by the
reference path like any other; the log only watches it.

**Read sets.** What each word of the period reads is derived from its
fields by one generated predicate, `microword_reads()`, conservatively,
so that a word can read nothing the predicate does not name:

- **Registers.** A word reads register x when its DP-A or its DP-B is x,
  whatever its source and destination: those two fields are the only
  addresses of the register file (companion §2.6), and the A port
  reaches the 2901's output under three destinations (section 6.3).
- **The latched status.** A word reads the ALU status latched by the
  word before it when its BR-CNTL is a code that tests it, 8, 9, 10, 12
  or 13 (rev-4-uwdefs, BR-CNTL; SEQSCH). No D-bus source carries the
  status, and the carry in is the word's own DP-CN.
- **The performance monitor.** A word uses the monitor when it reads,
  loads, clears or counts it: DBUS-SRC-SEL 14 or 15, YBUS-DEST-SEL 14 or
  15, ENC-FLD-A 15, or any PERF-MON code but NIL.
- **The ALU's result in the records.** Formation reads the datapath
  view, and two of its members carry the 2901 output: the Y bus, under
  YBUS-SRC-SEL 0, and `bound_error`, since the bounds checkers compare
  the output in every word (section 6.7). Each formation hook's line in
  the field table names the view members the hook reads, each with the
  fields whose value gates the read: the instruction merge reads the Y
  bus under ARG-INSTR, the FPU word's merge under FPARG-INSTR, and the
  inferred-mask hook the Y bus under ARG-INSTR and `bound_error` under a
  CM or SPRINT opcode other than NOP (`design-microword.md` §6.5). The
  predicate reports, for each word, whether its records depend on the
  Y bus and whether they depend on `bound_error`.

Each of these facts is an attribute of a code, a field or a hook in the
field table, beside the meaning it qualifies, and the generator emits
the predicate with the decoder (`design-microword.md` §5.8), so the read
sets cover a field or a hook the moment the table defines it. The same
lines generate each hook's input: a structure holding only the fields
and view members its line names, a gated member zero in a word whose
gates are all zero, so a hook cannot read what its line leaves out
(`design-microword.md` §6.5, invariant I7).

**Eligibility.** The period is summarized only when all of these hold,
for every running core:

1. **Effects.** Every logged slot's record has only `SEQ_FX_BUNDLE`, and
   the array reported every logged bundle idle when it was issued, by
   the `idle` mark of `cm2_array_issued_t` (`design-array.md` §6.15,
   §7.1). So no slot sampled the array, popped, refilled or pushed a
   FIFO, wrote the scratch RAM, changed a line the FEBI reads, latched
   an error, decided a trap, held or stopped (invariant S3).
2. **Environment.** The environment after the period equals the one
   before it under `seq_environment_matches()`, which compares every
   member of the list (section 5.7) but, in each core, at most one
   register c and the performance monitor's count. The host generation
   is part of the environment, so a host operation or an R0 commit
   during the log, a control-store write among them, makes the period
   ineligible; so does a changed pending record or a change in any
   register but c, the 2910's counter and `slots_running` included.
3. **The counting register.** If a register c changed, it changed by +1
   or −1, and exactly one word u of the period reads it. That word
   counts: its DP fields compute F = c ± 1 for every value of c and
   write F to c alone, DP-SOURCE ZB with DP-B = c or ZA with
   DP-A = DP-B = c, DP-ALU ADD with DP-CN 1 (up) or SUBR with DP-CN 0
   (down), and DP-DESTINATION RAMF or RAMA. Every other field of u
   decodes to 0, as every field absent under its LIT-VERT does
   (`design-microword.md` §1.3), or is on the allowlist below, and
   `microword_reads()` reports that u's records depend neither on the Y
   bus nor on `bound_error`, so no record carries c. The word after u,
   the period's first when u is its last, reads the latched status
   only through condition 8, if at all. Every word latches its own
   status, so when u is not the period's last the status a period
   starts with never depends on c; when u is its last, the period
   starts with the status u latched, which item 2 compares and "How
   many periods" keeps.
4. **The performance monitor.** No word of the period uses the monitor.
   Its count then changes only through `seq_pm_advance()`, by the events
   its sticky mode counts, and item 2 holds the mode fixed and the
   one-slot count none, so the count may differ from period to period
   and advances in closed form.

**The allowlist.** The fields of u that may be nonzero, besides its DP
fields, are those that steer the core, time the slot or select a source,
and take nothing from the 2901's output into the core's state or
effects: YBUS-SRC-SEL, DBUS-SRC-SEL, LIT and its subfields NA-SF,
COUNT-SF, LIT-16-SF, LIT-20-SF, ALU-SF, INSTR-5 and INSTR-10, LIT-VERT,
SEQ-I, BR-CNTL, INVT-BR, BR-BUS-SRC-SEL, CLK-CNTL, REF-CNTL, SYNC-CNTL,
ODD-PARITY and the WCS spare bits, and BOUND-CHK with the value
NO-BOUNDS (section 6.2). Every field that can carry the output out of
the datapath, YBUS-DEST-SEL, LD-MADDR, the encoded controls, SRAM-W, the
merges into the instruction and the FPU word and the array's own fields,
is off it. The allowlist is a table indexed by the generated field
enumeration whose unnamed entries mean "must decode to 0", so a field
the table gains is excluded until a reason admits it, and an omission
makes a loop stepped, never skipped wrongly. What reaches the records is
decided by the generated read sets above, not by the allowlist, so the
allowlist's soundness rests on no knowledge of formation's hooks. A
property test runs u's field values through the interpreter with c and
a different c and checks that only c and the status differ (section
11.3); it is a safety net, not the rule.

**The head re-check.** The observed period proves that a period from the
head's environment repeats; it does not prove that the next period at
the head starts from that environment, or takes the outcomes the
observed one took. A period stepped along the log reaches the same
addresses, but a test whose two outcomes reach the same next address
may have taken the other outcome and done something the observed
period did not, such as a CJS's push (section 5.7). So before each
application the skipper checks two things, and applies nothing unless
both hold:

- **The environment.** `seq_environment_matches()` finds the
  environment equal to the one captured at the head, each core's
  counting register and monitor count aside, as eligibility item 2
  compares it (section 5.8). Whatever a period along the log changed
  besides those is seen here, without a list of the instructions that
  can change it.
- **The observed outcome.** No tested counter read 0 in the observed
  period. A period whose tested count read 0 is not representative of
  the periods that follow: each further period counts once more from
  0, and no count of fewer than 2^32 steps by one returns to 0, so every
  one of them reads a result other than 0 and takes the outcome the
  observed period never ran. When the observed result was not 0, the
  periods counted in "How many periods" read results other than 0 too,
  the outcome the observed period took.

With both, the next period starts from an environment equal to the
head's but for the counts, with the memories the observed period read,
and every period the count allows takes the observed period's
outcomes, so it executes as the observed period did; that is the
starting point of the induction below.

**How many periods.** At the head, for each core whose counting result
is tested, the counting register's current value c1 is the result u
computed in the period that has just run, observed, skipped or stepped
along the log, and the test in the word after u read zero(c1). In the
k-th further period u computes c1 + k·δ modulo 2^32, with δ = +1 or −1,
and the period repeats while the result is not 0, the outcome the
observed period took (the head re-check). With c1 = 0 the period that
has just run read 0 along the log, the outcome the observed period did
not take, so nothing is skipped and the next period is stepped:
K_c = 0. Otherwise period k repeats while c1 + k·δ ≢ 0 (mod 2^32), so
the first to exit is k = (−c1·δ) mod 2^32, which is at least 1, and the
number of periods that repeat is K_c = (−c1·δ mod 2^32) − 1. A loop
that runs while its result is zero is therefore never skipped: its
observed period read 0.

When u is the period's last word, the status at each head is the one u
latched for the register's current value c1, read by the period's
first word, and a skip leaves it in place. The counting form computes
c ± 1 with a zero operand, and its status is the result's zero bit,
its bit 31 and the carry, the shift ends and the logic mark being
clear (section 6.3). Counting up sets the carry only for the result 0;
counting down clears it only for the result 2^32 − 1, whose count
started at 0. So every further result that is neither 0 nor across
bit 31 from c1 latches the same status, c1's unless c1 is 2^32 − 1
counting down, and such a counter bounds K, tested or not, by K_last,
the periods k = 1..K whose results c1 + k·δ keep it: with δ = −1, 0
when c1 = 2^32 − 1, c1 − 2^31 when 2^31 ≤ c1 < 2^32 − 1 and c1 − 1
when c1 < 2^31; with δ = +1, 2^31 − 1 − c1 when c1 < 2^31 and
2^32 − 1 − c1 otherwise; 0 when c1 = 0 (`seq_skip_status_repeats()`).
K_last ≤ K_c, and when the period's first word tests the status,
period k reads the result of period k − 1, c1 + (k − 1)·δ, which is
not 0 for every k ≤ K_last, so the outcomes hold too. Before a skip
changes anything, it runs the first and the last of the K_last counts
through the ALU (`seq_alu()`) and requires each to yield its result and
latch the status the core holds; otherwise the counter allows no
periods (`last_count_repeats()`). Each status bit of the counting
form either does not depend on the counted value (the shift ends and
the logic mark) or changes at most once along those counts (zero, sign
and carry), so the two end points decide every count between them; a
static assertion on the number of status fields makes a new one wait
for that judgment. Stepping latches every word's status, so the head's
status is the count into c1's, and the check refuses nothing the
closed form allows; it guards the closed form, and a mismatch costs a
skip, never a difference from stepping.

K_c depends only on the register's current value and the sense the
observed period fixed, so a period stepped along the log, or a loop
left and re-entered with another count, needs no correction of it. A
counting register that no word tests and whose counting word does not
end the period sets no bound. K is the least K_c of the tested
counters and K_last of the counters whose counting word ends the
period, over the cores; at most ⌊m / p⌋, with m the microcycles left before the
budget's limit, so that no skip passes the slot at which stepping would
stop with `budget`; and at most ⌊(CM2_ARRAY_CYCLE_LIMIT − 1 − n) / p⌋,
with n the array's next cycle, so that the periodic repeat never takes
the cycle count to the limit, which the repeat refuses; stepping then
fails at the bundle where it would have failed anyway
(`design-array.md` §7.1). The cost model's advance bounds K further by
the target and the next event. Because K is computed from the
register's current value, periods that the reference path steps along
the log between two applications need no bookkeeping beyond the head
re-check.

**Applying it.** `seq_skip_apply()` is an entry point: it runs between
`seq_enter()` and `seq_leave()` (section 7.1). Nothing is rolled back
after a failure once the cost model has advanced, so a failure of the
repeat or of the batch fails the sequencer for good, and a skip
applied part way is never built on; the budget charge cannot fail,
since K is bounded by the microcycles left. At the head, with the
summary's position 0 (section 5.7) and the head re-check passed, the
scheduler asks the cost model to advance over up to K periods of the
logged timing records, with the period's clocked mask, without
starting a slot at or after the advance's target or the next event
(`design-timing.md` §6.5), which returns k and the events of those
slots; with k = 0 it applies nothing and opens no batch. Otherwise it
draws k·p microcycles from the budget and applies the k·p bundles to the
array through the periodic repeat, `cm2_array_repeat()` given the
period's bundles (`design-array.md` §7.1). Each skipped bundle becomes
the newest error mark of the sections it clocks, as a stepped one does
(section 6.1, phase 3), and that mark is clear: the array never marks an
idle bundle `may_raise_error`. It then installs the advances through
`seq_skip_batch()` (section 7.1), which opens the skip's batch, keyed by
the start tick of the first slot it skips and expecting the cores the
summary covers; adds, through `seq_skip_commit_core()`, the register
writer's entry for a skip, k·δ to each core's counting register, modulo
2^32, and sets each core's monitor count to `seq_pm_advance()` of the
core and those events, the function a stepped slot applies to its own
(section 6.1, phase 3), which over slots of one mode with no one-slot
count sums what stepping sums slot by slot; and ends the batch in
`seq_commit_end()` with `drain` clear, whose transition finds no core
stopped, since a skip changes no run state. The cores are again at their
heads and the position stays 0. The scheduler goes on stepping, which
runs the exiting period, if K was reached, through the reference path;
the exit leaves the log and ends the summary.

**Why it equals stepping.** By induction over the periods that follow
the observed one. The observed period took the running cores from the
environment E0 at the head to E1, which equals E0 but for the counting
registers and the monitors' counts (eligibility, item 2). Suppose a
period starts from an environment that equals E0 in that sense, with the
memories the observed period read. A slot reads nothing but the
environment, the memories and its samples, since compute
has only their views (invariant S2), and the environment's other members
hold still: the cost model's state reaches a slot only through the
pending records; UCSR0's written bits and the route change only by host
commits and R0 commits, which end the summary, and the run states only
at those and at slot commits whose slot has an effect, `SEQ_FX_HOLD`,
which no slot of the period has (section 6.5); and
NEXUS ERROR is the OR of committed composite errors, which no slot of
the period latches and no core outside it changes.

The samples hold still too: no slot of such a period takes one. Whether
a word needs read data or a section's global lines follows from the word
and the environment, as in the observed period, which took none, so a
returned global is formed from the members' shift registers. A slot
latches zero without a sample when none of its section's last three
bundles asserted a line, and each of those is either a bundle of the
period, which is idle and asserts no line (`design-array.md` §6.15), or
one of the three bundles before the observed period. Those three were
the last three of the observed period's first slot, which found no line
pending among them, or it would have sampled (item 1). They stay among a
slot's last three only in the first three slots counted from the
observed period's start: with a period of three slots or more, all three
are the observed period's; with a period of one slot, the slots of the
two periods after it hold two and one of those bundles among their last
three; with a period of two slots, the first slot of the period after it
holds one. The observed period's first slot found no line pending among
any of them, so every slot latches zero without a sample.

The period's slots are therefore a deterministic function of that
environment, the memories and the decoded words. No word but u reads c,
by the read sets. u's result reaches only c, since its destination
writes c alone, each other field it sets is on the allowlist and its
records depend on neither the Y bus nor `bound_error`, and the status
the next word reads, whose only test is condition 8 and whose outcome
first differs in period K_c + 1. When u ends the period, that status is
also the one the next period starts with, and K_last keeps it equal to
the head's in every skipped period. No word uses the monitor, so its count
reaches nothing. So every such period executes the same words with the
same conditions, writes the same values everywhere but c and the count,
issues the same bundles and changes no memory, and the next period
starts from an environment of the same kind. The step covers the
skipped periods; the head re-check supplies the hypothesis at each
application, whatever the periods stepped along the log since the last
one did. The array's periodic repeat is defined as equal to issuing the
bundles, the cost model's period advance as equal to timing them, and `seq_pm_advance()` over the
periods' events as equal to counting them slot by slot. Every inference
those bundles mark was recorded when the observed period's copies
executed, so the skipped copies record nothing new, and they cannot stop
(section 6.14).

**What it leaves to stepping.** A loop that samples the array, pops,
refills or pushes a FIFO, writes the scratch RAM, changes a line the
FEBI reads, uses the performance monitor, takes traps, issues active
bundles, counts in two registers or by more than one, reads its counter
in a second word, carries the counting word's result into a record, or
runs longer than `CM2_ARRAY_PERIOD_MAX` slots is stepped. So is a loop
whose 2910 counter changes: the image's RPCT self-loops are delays
inside the routines that run them (section 12), not the machine's idle
waits, and a closed form for them would save little. The image's
one-word counted loops, its eight self-loops on condition 8, are
stepped because each shifts the shift register on every pass while the
shift register is the core's global output, taking in the global the
Nexus returns, so the shift register, a register other than the counter,
changes in every period. They do not sample the array: the word two
before each loop selects the shift register as the global source, and
the word after it selects the processors again (research survey §27,
finding 1). The blinking routine's address scan, which issues LOADB,
LOADA and STORE cycles and samples the global, is active work that idle
skipping steps; active skipping covers its passes over rows that hold
zero (section 6.17).

**Back-off.** A head whose log fails or whose summary is not eligible is
not tried again for 2^b loop-backs, b counting that head's consecutive
failures up to 16; a success resets b. Eight heads are remembered, the
oldest forgotten first. A failed attempt costs nothing but the log of
one period, so the overhead on a loop that never qualifies is one logged
period per 65,536 passes at most once the back-off has grown. With
`seq-active-skip` on, a failed attempt also pays for the array's audit,
up to the bundle that ends it (section 6.17, "What a refused attempt
costs").

**The blinking display's counted wait.** After cold boot the dispatch
cycle calls the blinking routine whenever the input FIFO is empty
(manual §11.4; companion §4.4). Its wait is a loop of three words: the
first branches out when IFOR is true and forces synchronization; the
second decrements register 37, branches out on the host's time-sharing
request and forces synchronization; the third loops back to the first
while the latched result of the decrement is not zero (research survey
§27, finding 6; `blinking.lisp`). The routine reaches the loop by
falling through the words before it, which load register 37 from the
scratch RAM and then restore the scratch counter from register 36, so
the first pass runs before any backward branch names a head, and the
second pass is the observed period. All three words issue idle bundles,
read nothing that changes from period to period and name register 37
only in the second, which counts it through ZB, SUBR and a zero carry
in, writes it through RAMF, sets no field off the allowlist and has
records that depend on neither the Y bus nor `bound_error`; the third
tests condition 8, inverted. The loop is eligible with δ = −1, and it
runs while the result is not zero. With the register at 120,000 when
the loop begins (manual §11.4), c1 is 119,998 after the observed period
and K = 119,997: all but the first two counts and the last are skipped.
At 4 ticks a slot and a refresh every 224 ticks, the cost model's
period advance covers each one-millisecond yield in about 125 jumps and
as many periods stepped through its slot function, about 375 slot calls
against 6,750 when stepping every slot (`design-timing.md` §6.5). A
yield is no host commit, so the summary lives across it. The blink-sync
routine's two-word wait is the same shape and is skipped too. Idle
skipping thus covers the display's counted wait, by a horizon in closed
form that the idle-skipping pair proves equal to stepping
(`design-panel.md` §6.7).

**Cores out of phase.** Sequencers in groups of their own run their
loops independently, at phases of their own (`design-partitions.md`
§6.10). When a program releases a gang, *Lisp's `(cm:detach)` or its
exit among them, each of its sequencers runs the dispatch cycle and
the blinking routine on its own, and their counted waits run a slot or
two apart: in each slot, one core branches back while another is at
its first word and a third at its counting word. A head named only by
a branch back in every core would never be named, and the waits would
be stepped while the front end, whose time follows the machine's,
waits for them. One core's branch names the head instead, and every
other core's period is a rotation of its loop, which the rules above
cover as they cover the loop from its first word: the period still
ends when every core is back at its head, and a core whose rotation
puts its counting word last is bounded by K_last. Each core leaves its
wait at its own count, so the least K_c over the cores ends each skip,
the leaving core's scan is stepped while the others wait, and the
next head is named when it returns.

**Other loops it covers.** The dispatch cycle's wait is a period of two
words with no counter: one calls the FIFO-drain handler on a time-sharing
request, the other loads register 59 and the dispatch register from the
head word's top bits and loops while IFOR is false, rewriting both with
the same values on every pass (companion §4.4). The FIFO-drain handler's
waits, `IF-TO-OF-FOREVER`'s self-loop on IFOR and the one-word loops on
IFOR and on condition 6 are periods of one or two words (153 and 111
such self-loops in the decoded image; section 12).

### 6.10 The Nexus signals

Each core meets the Nexus through these signals, each computed from
committed state or, for the global, from samples of the slot's own
cycle. How the Nexus forms them over a group is `design-partitions.md`'s
(§5.3, §6.4 to §6.6); this section gives the core's side.

- **The global.** The core's global output in slot k is bit 0 of its
  shift register when its source latch selects the shift register, and
  otherwise the OR of its section's two global lines, sampled at its
  section's own position (`seq-global-path`: how a sequencer combines
  its two lines is open, manual §7.6). The Nexus returns to every member
  of the core's group the OR of the members' outputs, which each
  member's computation forms from the members' committed source latches
  and shift registers and the slot's samples (`design-partitions.md`
  §6.6). That the returned bit is the OR over the group is an
  *inference* (manual §7.6; `nexus-signal-path`): the 1991 microcode
  relies on it, and the partitioning patent's global circuits OR the
  outputs. In a group of one it is the core's own output, which TMC's
  1991 global-bits test checks: a lone sequencer with the shift register
  selected reads its own SR bit 0 back in UCSR0 bit 26 and latches it in
  bit 25 (research survey §33, finding 3). SAVE-GLOBAL and SHIFT
  take the returned value in the same slot: the array's global latency
  of 2 covers the whole path, and the round trip adds no cycle
  (`design-array.md` §6.10). UCSR0 bit 26 is the returned global of the
  read's source at the host's read, whose lines `cm2_seq_sample()`
  samples at the access's cut, before preparation (section 7.2).
- **The FIFO lines.** The core reads its own lines. In a group in step
  they equal every member's, so they are the lines the Nexus returns,
  whatever function it combines them with (`design-partitions.md` §6.4,
  invariant M6); a slot or an R0 write that would make them differ
  stops the machine with `gang-skew` before it commits (sections 6.1,
  6.15).
- **The composite error.** Each core forms its own; the Nexus returns
  the OR over the group as NEXUS ERROR and status bit 31 (section 6.8).

**Host accesses** reach the cores of one group: the FEBI prepares each
operation with its host, and the sequencer resolves the group from the
route of committed R0 (section 7.2; `design-partitions.md` §6.3). Every
core of the machine is reached this way, so a machine of one sequencer
uses the same path with a group of one.

### 6.11 Control-store identity

Design §1.3 identifies a guest-loaded control store by the hash of all
its words. `seq_store_digest()` computes `cm2_microword_sha256()` over a
core's 65,536 raw words (`design-microword.md` §6.8), 0.43 ms with the
SHA-2 instructions (measured, host measurements §4).

**When.** Every write goes through `seq_store_write()`, which sets the
store's dirty flag (section 5.2). In the first slot a core runs while
its store is dirty, before it fetches a word, the scheduler hashes the
store `seq_core_store()` gives, identifies it and clears the flag with
`seq_core_store_identified()` (section 6.1, phase 1). The host
can write the store only while the core runs no slot
(`control-store-busy`, section 6.15), so this check meets every
transition to running after a write: a start after reset, RUN set again
without a reset, and CONTINUE from a breakpoint. A guest cannot run a
changed store unchecked. `cm2_machine_store_identity()` hashes on
request too, and changes nothing (section 7.3).

**Known contents.** A table, `src/seq/seq_known.c`, lists five digests
for each known image of the asset table and each layout: the layout as
`cm2-emu boot` and the loader write it, whose address 13 jumps to one of the
five dispatch cycles at addresses 14 to 18, and the layout with address
13 rewritten to jump to each of the other four (companion §6). The
rewrite replaces the word's literal, its second 32-bit word, with the
target, and sets the parity bit so that the 128 bits have odd parity,
as the loader corrects it. `seq_known_select_dispatch()` is the one
place the rewrite is written; the table's digests, `cm2-assets -K` and
the download of `cm2_machine_boot()` (section 7.4) all use it.
`seq_known_layout_digests()` computes a layout's five digests from the
words `cm2_layout_words()` gives (`design-microword.md` §7.5), and names
the cycle whose rewrite leaves address 13 as the image holds it, or
none when no rewrite does, as for a literal with bits besides the
target or an unused address 13. Identification returns the image entry,
the layout and the dispatch cycle. The digests are facts about the
images, kept as constants like the asset table's hashes (design §2.3);
`cm2-assets -K` computes them from the user's image for a maintainer to
commit (section 7.6).

**The outcome.** A known digest whose layout matches the configured FPU
population runs on silently; the loader chooses the layout from the
machine description that cm2 generates from the configuration (manual
§10.3; design §1.3), so on a consistent machine they agree. An unknown
digest, or a known layout that contradicts the configured FPUs, draws a
warning naming the core, the digest and, for a contradiction, both
layouts, and the run goes on (design §1.3). The warning goes to the
machine's warning log (section 7.3); a digest equal to the last one
warned about for the same core is not warned about again, so a guest
that restarts one store repeatedly adds one entry. Under the strict
switch the store is refused, the strict form of design §1.3's input
policy: a store arrives at run time, so its refusal is the stop
`unknown-control-store` before the slot executes anything, as an input
file outside the table is refused before it loads. The cores of a gang
receive the same download (`design-partitions.md` §6.3), and each is
identified when it next runs.

**The identification cache.** `seq_core_store_identified()` takes what
identification found, the digest and the identity and verdict of
`seq_known_identify()` (`seq_identified_t`, `design-panel-page.md`
§5.5), and keeps it in the core's observed record as it clears the dirty
flag, for the silent and the warned outcomes alike. It also empties the
core's ring of newest macroinstructions, keeping their count, so the
ring holds only calls made by the contents identified
(`design-panel-page.md` §5.5). A strict refusal stops before that call,
so the cache keeps its last value and the flag stays set.
`cm2_machine_store_identified()` serves the cache while the flag is
clear (section 7.3), so an observer names the microcode a core runs
without hashing 1 MiB at each look; a written store, a fresh machine and
a restored one, whose stores restore dirty, read as not identified until
their next identification. Nothing in the machine reads the cache, so it
changes no result.

**TMC's breakpoint utility** stops the sequencer, sets BREAKPOINT and the
matching parity bit in one word through UCCSA and UCCSD, and writes the
word back (companion §4.7). The store is then dirty and its digest
unknown, so the run that follows goes on with a warning naming the
changed store, and stops under the strict switch, which admits only
checked builds.

### 6.12 The scheduler

`src/core/machine.c` advances the machine. Its one entry is
`machine_advance(m, target_ns, result)`. The target is a stamp in
nanoseconds; the advance derives its cut tick from it and keeps both,
because slots are cut in ticks and FEBI events in nanoseconds
(`design-timing.md` §6.1, §6.6):

```text
machine_advance(m, target_ns, result):
    cut = cm2_time_tick_ceil(target_ns)
    env.advance += 1                           # the advance's serial (6.17)
    loop:
        s = timing.next_start                  # the next slot's start
        if no core runs, or s >= cut:  leave the loop
        apply every queued FEBI event whose stamp E has
            cm2_time_tick_ceil(E) <= s, in stamp order
        if a summary lives at its head, idle (seq-idle-skip, 6.9)
                or active (seq-active-skip, 6.17):
            skip up to K periods, every slot of them beginning before
                min(cut, cm2_time_tick_ceil(next event's E))
            if at least one period was skipped:  continue
        seq_slot(seq, env, slot)               # section 6.1; it keeps
                                               # or ends the summary
        if slot.lines_changed:  febi_sample(febi)
        trace the slot, if a sink is attached  # section 9
        if slot.outcome is STOPPED:  return STOPPED
    apply every queued FEBI event whose stamp E <= target_ns
    if no core runs:  cm2_timing_idle_until(cut)
    return REACHED
```

`slot` is the slot's result (section 7.1). A slot stopped before its
commit changed no line, so the sampling runs only after a slot that
committed, one the array stopped after its commit among them, and the
FEBI's latches always reflect the committed lines.

- **The advance's serial.** Each advance starts by incrementing
  `env.advance`, and the rig's loop in `tests/support/seq_loops.c` does
  the same at each of its advances. An active summary carries the serial
  of the advance in which its log ended, and `seq_skip_apply()` applies
  nothing for a summary from another advance (section 6.17). So no
  return of the advance, of which there are several, has to end the
  summary, and the argument for an application never has to consider
  what happens between two advances. A driver that forgot the increment
  would let a summary serve two advances, still guarded by the host
  generation and the array's token.

- **The access cut.** An access stamped T advances with target T: every
  slot that begins before `cm2_time_tick_ceil(T)` runs, whole even when
  it ends after T, and a slot that begins at the cut follows the access
  (`design-timing.md` §6.6; `design-febi.md` §6.1). Repeated accesses at
  one stamp run no further slot and see the operations before them at
  that stamp.
- **FEBI events.** An event keeps its exact stamp E, such as an EEPROM
  commit (`design-febi.md` §5.5). It runs before a slot exactly when it
  is due by the slot's start, E at or before it, which is the tick
  comparison above, and before an access at T exactly when E ≤ T. A slot
  that spans T therefore never exposes an event later than T, even when
  E and T share their first tick, and the same cutoff holds while no
  core runs. The skip stops before the next event's first tick, so an
  event between two skipped periods runs where stepping runs it.
- **Visibility.** A slot's effects, the FIFO changes and the conditions
  the FEBI samples after its commit among them, belong to the slot's
  start s (section 6.1, phase 4). An access sees them from the first
  integer stamp strictly after s, `cm2_time_ns_after(s)`: the ceiling of
  s for a start that is not a whole nanosecond, one more for one that is
  (`design-timing.md` §6.1). The next slot still starts at the end the
  cost model computed; visibility does not change a slot's length.
- **A waiting transfer.** The FEBI owns its waits (`design-febi.md`
  §6.1); the advance has no wait condition. A transfer that waits, a pop
  of an empty output FIFO (`design-febi.md` §6.2, `febi-fifo-wait`),
  asks `cm2_seq_next_change()` for the start s of the next slot that can
  change what it waits for. When s is before the first ticks of its HBUS
  expiry H and of its master deadline D, it takes the candidate C =
  `cm2_time_ns_after(s)`, the first stamp at which an access sees that
  slot's commit, which therefore lies at or before the earlier of H and
  D. It advances to C, samples and prepares again from the committed
  state there, as a fresh access at C does, and commits if the pop is
  accepted there under the acceptance rule of `design-febi.md` §6.1.
  When s is at or past either first tick, it advances to the earlier
  expiry and lets it win, which cancels the preparation before any
  target effect (`design-febi.md` §6.1). A push
  to a full input FIFO does not wait (`febi-ififo-full`). Each advance
  to a candidate runs exactly one slot: C lies within the first tick
  after s, since a tick lasts more than a nanosecond at every supported
  clock (`design-timing.md` §5.1), and the next slot starts at least 4
  ticks after s. While every core of the group is halted, held or in
  reset there is no next change, and the transfer advances straight to
  its expiry.
- **What a wait costs.** A wait steps every slot it spans, with one next
  change, one advance and one preparation each. Idle and active
  skipping run inside it only for a summary whose period is one slot,
  since an advance that admits a single slot can skip no longer period,
  and an active summary ends with each of those advances. A wait
  ends by the HBUS limit, at most 204,800 ns for code 15
  (`design-timing.md` §6.10), which is about 5,734 ticks at 7 MHz.
  Under cost-model version 1, whose shortest slot is 4 ticks, it
  therefore steps at most about 1,434 slots at 7 MHz (*estimated* from
  those numbers). The full cost falls on a read of an empty output
  FIFO while the microcode idles in a loop that idle skipping would
  otherwise cross in one jump; such a read runs to its limit, and the
  stepped slots are the same slots stepping would run.
- **The next change.** `cm2_seq_next_change()` returns the next slot's
  start while some core of the prepared operation's group runs, since
  only a slot's commit changes a core's lines or a FIFO's capacity
  between host operations, and "never" while every core of the group is
  halted, held or in reset (section 7.2). The FEBI turns it into the
  first stamp at which an access sees the change with
  `cm2_time_ns_after()`.
- **Budget.** Every slot, skipped ones included, draws one microcycle
  from the machine's microcycle limit, the budget resource for the
  instructions a machine executes (design §2.4,
  `CM2_RESOURCE_MICROCYCLES`). A stepped slot checks in phase 1, after
  the store's identity, that a microcycle is left, and charges it in
  phase 3 (section 6.1); the slot that finds none raises the modeled
  stop `budget` and does not execute. A skip, idle or active, draws its
  slots at once and never passes the slot at which stepping would stop
  (sections 6.9, 6.17).
- **Run-ahead.** Every return leaves no queued bundle that can stop: the
  slot that issued one drained the array through it before it returned
  (section 6.14). The advance does not drain the rest; any observer
  does.

### 6.13 Inference marks and recording

Every reading the execution of a word rests on is marked in that word's
section record and recorded by the array when it executes the bundle
(`design-microword.md` §6.5: "the producer marks; the executor records").
The marks are the bits of `seq_marks` (section 5.8); each is set in the
one place the core applies the reading, and only in the case the list
gives:

- **0, `seq-start-at-zero`:** the reset word executes.
- **1, `seq-branch-timing`:** a transfer leaves the sequential path
  (taken branch, JMAP, CJV, JZ, the reset word's among them, return,
  trap), whose target executes in the next slot.
- **2, `seq-alu-shift-ends`:** the word shifts the register file or Q,
  or tests condition 12 or 13.
- **3, `seq-alu-logic-carry`:** the word tests condition 9 after a logic
  function.
- **4, `seq-ififo-model`:** the word's ALU or Y bus uses an input-FIFO D
  source, tests condition 5, or pops; a refill latched a parity error.
- **5, `seq-ofifo-model`:** the word loads a half register, pushes while
  a half is loaded, pushes to full chips, which holds the word as the
  pending word, or forces output parity.
- **6, `seq-fifo-lines`:** the word tests condition 6.
- **7, `seq-trap-model`:** the word is trapped, or decides a trap.
- **8, `seq-composite-error`:** a latch other than the two parity errors
  and the forced trap raises the composite error.
- **9, `seq-bounds-model`:** a word with BOUND-CHK 0 that does not load
  MADDR (section 6.7).
- **10, `seq-maddr-line-18`:** a load under code 1 with p9 ≠ p18.
- **11, `seq-new-page-rows`:** the word signals NEW PAGE.
- **12, `seq-time-share-from-y`:** a time-sharing load whose D and Y bits
  2:0 differ.
- **13, `seq-dbus-layouts`:** the word reads the chip-select or the op
  and FP source.
- **14, `seq-scratch-model`:** the word writes the scratch RAM, wraps
  the counter, or forces scratch parity.
- **15, `seq-global-path`:** the word's SAVE-GLOBAL or SHIFT uses the
  returned global.
- **16, `seq-stack-model`:** a push leaves 33 entries.
- **17, `seq-breakpoint-hold`:** a released breakpoint word executes;
  the slot that takes vector 0 or 3 decides a hold on the vector's word,
  which keeps the trap's image (section 6.5).
- **18, `seq-cm-error-halves`:** a sampled CM error line latches.
- **19, `seq-rdata-parity`:** the word reads read data, D-bus source 5
  or 6.
- **20, `seq-pm-model`:** the word's PERF-MON is not NIL, or it reads the
  performance monitor; the reset word, when the one-slot count it keeps
  is not none (section 6.5).
- **21, `seq-spare-bits`:** the word sets a spare bit.
- **22, `page-mode-same-word`:** section 6.7's case.
- **23, `next-address-every-format`:** section 6.4's case.
- **24, `count-every-format`:** section 6.4's case.
- **25, `nexus-signal-path`:** the word tests condition 6 or 7, or uses
  the returned global.
- **26, `nexus-error-combine`:** the word's trap decision takes vector 0
  from NEXUS ERROR while the composite errors of the core's group differ
  (`design-partitions.md` §6.5).
- **27, `halted-section-unclocked`:** the slot samples the read data or
  global lines of a section whose core has `slots_running` below 3, a
  core in its first three slots since it was last not running or one
  that does not run: its own section, or the section of another member
  of its group whose global lines it samples for the returned global;
  or the word uses a returned global whose OR the group's non-executing
  members decide, `global_halted` (`design-partitions.md` §6.2, §6.6).
  The error lines need no mark: the halt sample records the reading
  when the core stops (section 6.14).
- **28, `seq-diagnostic-mode`:** the word executes with UCSR0 bit 3 set,
  its own record idle (section 6.5).
- **29, `io-ready-always`:** the word tests condition 4 or 11 under an
  instruction that uses the test (section 6.4).

`page-mode-same-word`, `next-address-every-format` and
`count-every-format` keep their owner, `design-microword.md`;
`nexus-signal-path`, `nexus-error-combine` and
`halted-section-unclocked` are `design-partitions.md`'s, and
`io-ready-always` is `design-framebuffer.md`'s. The array maps
each bit to the entry of its name (`design-array.md` §5.2), so no table
pairs bits with entries. `odd-before-change` is not a mark: whether a
word rests on it depends on what the array does with `odd` in that
cycle, which the core cannot see, so formation carries it as the
provenance of `odd` and the array's step driver records it when a reader
uses the value (`design-microword.md` §16.2; `design-array.md` §5.2).

Bit 27 holds the reading that a section is clocked only by its own
core's slots. With one sequencer it is what a sample across a halt rests
on: the first slots after the core runs again sample the bundles it
issued before it stopped, however much modeled time passed (section
6.14). The mark is a function of the word, the counts of the cores whose
sections the slot samples and the samples, never of the array's marks.
The error latch of those first slots needs no mark, and neither does a
running member's trap decision on a NEXUS ERROR that a halted member's
pending line stays out of: an error line is pending across a halt only
if it was pending when the core stopped, and the halt sample recorded
the entry then, or restore's halt sample did (section 6.14).

**Readings a host access rests on** are provenance bits of the prepared
operation (section 7.2). The FEBI records each one the access uses,
through the array's recorder `cm2_array_record_inference()`
(`design-array.md` §7.1), as it records its own readings
(`design-febi.md` §16.1):
`seq-uccsd-word-order` for a control-store data access,
`seq-host-registers` for a UCSR0, UCSR1 or micro-address read whose
value rests on it (the bank bits, the reserved bits, the read-back of
bits 30:29) and for the parity of any register read the FEBI checks,
`seq-reset-effects` for a write that sets RESET, `seq-registers-2-3` for
an access to register 2 or a read of register 3, `nexus-signal-path`
and `io-ready-always` for every UCSR0 read, whose bit 15 is an I/O
ready signal (section 5.4), and the readings of a group's operation
that `design-partitions.md` §6.3 lists:
`nexus-gang-read`, `nexus-read-arbitration`, `nexus-error-combine` and
`halted-section-unclocked`. The recorder never stops. It drains the
array first and records at the next cycle to issue, so the entry follows
every bundle issued before the access, in the record and in a trace, as
in lockstep, and the array lets nothing read the record while a bundle
is queued (`design-array.md` §§7.1, 7.4, invariant I16). The drain
cannot stop, because no bundle that can stop is queued when an advance
returns (section 6.14); a stop it met would fail the array with
`CM2_ERR_INTERNAL`. It may also be called on a stopped array while the
machine's record is open (`design-febi.md` §16.1). In
strict mode the FEBI checks before it commits the operation and stops
with the inference named instead, so the access changes nothing and the
inference is not exercised (`design-febi.md` §16.1).

**Over-records** (design D7): `seq-branch-timing` and
`seq-alu-shift-ends` are marked on every use, though a program whose
result does not depend on the timing of a particular branch exists;
`seq-dbus-layouts` is marked when a routine reads the chip-select source
and keeps only bits 12:0; `seq-ififo-model` is marked by words that read
the head word only once; `seq-maddr-line-18` is marked at the load,
whether or not line 18 is later read; every UCSR0 read carries
`nexus-signal-path`, since bits 22 to 24 and 31 are the Nexus's returned
lines, and `io-ready-always`, since bit 15 is an I/O ready signal,
whether or not the host looks at them; `nexus-error-combine` is
marked by a member whose own composite error is set, though that error
alone would trap it; `seq-rdata-parity` is marked by every read of read
data, though only a read of a bus nothing drove rests on it, because a
sample carries no flag that says whether anything drove the bus; and
`halted-section-unclocked` is marked by a read-data or global sample in
the first slots after a gap whose earlier bundles drove nothing the
sample sees, by any such sample after a gap in which no modeled time
passed, and by the global sample of another member whose lines decide
nothing the word uses, and recorded by a halt sample whose pending line
no later result depends on (section 6.14; `design-partitions.md` §6.2);
and `seq-breakpoint-hold` is marked by a hold on vector 0 or 3 whether
or not the host reads the trap image it keeps. Each errs toward naming
a reading no result needed, never toward missing one.

### 6.14 Sense samples, the error latch and run-ahead

**Samples.** A word executing in slot k samples through
`cm2_array_observe(array, k)` and `cm2_array_sample()`, which see every
bundle issued before k at the array's latencies (`design-array.md`
§6.10, §7.3). Each latency of a section counts the bundles that clocked
that section, so a section's sample sees its own bundles, however many
slots other partitions ran in between (`design-partitions.md` §6.11).
The scheduler takes a fresh view for every slot that samples and keeps
none across a return from the advance, so an observer's drain never
leaves the sequencer with a stale view (`design-panel.md` §6.6).

**The error latch.** Every slot a core executes latches its section's
error lines into status register 1: the lines of the section's
third-last bundle, the array's latency of 3 (`design-array.md` §6.10).
The latch does not consult the masks or the trap enable: the error
register latches CM errors whatever the masks say, which only gate the
composite (companion §4.7), so every asserted line changes status
register 1, which the host can read. An error the slot finds latches at
its commit and traps, if it does, a slot later through the composite
error (section 6.8).

**Where the latch's value comes from.** An error sample reads the
third-last bundle's lines and records `error-sense-path` whenever any
of the section's last three bundles asserted a line (`design-array.md`
§6.10). The scheduler keeps each section's error
marks, and each slot a core executes takes one of three courses:

1. **No mark set.** The slot latches zero and makes no array call. A
   bundle that asserts a line is always marked (`design-array.md`
   invariant I13), so none of the three did.
2. **A mark set, no line pending.** The slot makes an error inspection:
   it observes the array and reads the three bundles' error lines
   through `cm2_array_read()`, which records nothing (`design-array.md`
   §5.6, §7.1). Finding none asserted, it latches zero without a
   sample, as in the first course, and clears the section's error
   marks, whose bundles have executed and asserted nothing.
3. **A line pending.** The inspection finds a line that one of the
   three asserted. The slot takes an error sample through
   `cm2_array_sample()`, which records `error-sense-path`, and latches
   the value, the third-last bundle's lines; the sample is the effect
   `SEQ_FX_SAMPLE`.

Whether a slot samples is thus a fact of the issued bundles: it samples
exactly when a line is pending, and a bundle that asserts one is marked
whatever the array's queue held. Every error sample the sequencer takes
records `error-sense-path`, and the samples and the effects records are
the same however the marks fall. The array computes the marks against
what is queued, so they can differ between run-ahead and lockstep,
between a run and its restore, and between two visits to one loop; they
decide only whether the scheduler inspects, which changes when bundles
execute and nothing else (invariant S5). Inspecting for the third-last
bundle's mark alone would not do: a sample in a slot whose newer
bundles asserted a line records `error-sense-path`, so the inspection
covers all three. The marks stay out of canonical state, snapshots and
the slot environment (sections 5.7, 5.9); restore sets them all, which
costs each section one inspection.

A marked bundle therefore costs its section an inspection, and a drain
of the queue up to the slot, in the slot after it, and in the two slots
after that only when a line is pending. Floating-point and SPRINT code,
whose bundles are marked whenever SPRINT or the FPU can raise an error,
then runs close to lockstep; how often that happens under the masks cold
boot sets is what design §4.2 asks this document to measure, and
`cm2-bench seq-runahead-depth` measures it on floating-point workloads
(section 12). Narrowing the marks with SPRINT's error-reporting enable,
a fact of array state, belongs to `design-sprint-fpu.md`.

**A halted section.** A core that runs no slot clocks no cycle of its
section, so its sense pipeline and its error latch advance only with its
own slots: the first slots after it runs again sample the bundles it
issued before it stopped, however much modeled time a halt put between
them, and latch their error lines. This is the inference
`halted-section-unclocked` (`design-partitions.md` §6.2, §16.2), which
section 6.13's marks and the halt sample below record. The clock state
machine that makes the processor boards' low-speed clock takes RUN among
its inputs (SEQSCH sheet 20; research survey §16.3, finding 26), which
supports the reading; whether the board's error latch (SEQSCH sheet 34;
`design-array.md` §6.10), clocked by the constant clock, samples its
inputs while the sequencer runs no cycle is not known (companion §3.8).

**The halt sample.** For the error lines the reading is decided when the
core stops. A section clocked through the halt would latch the lines its
last three bundles asserted within the halt's first cycles; one that is
not clocked keeps them pending until its core runs again, and nothing
can change them meanwhile, because only the core's own slots clock its
section (`design-partitions.md` invariant M4). So the stop transition
of section 6.5, which ends every commit, takes a halt sample of the
section of each core that stopped, through `cm2_array_sample()`: the
OR, half by half, of the error lines of the section's last three
bundles, which the array records as `halted-section-unclocked` when it
is nonzero (`design-array.md` §6.10). The sample falls at the next
cycle to issue after the commit that stopped the core, so where that
commit happens decides when it is taken. Two causes show it:

- **A host write** that clears RUN or sets RESET for a running core
  commits at its cut, so the sample follows the write there.
- **A breakpoint hold** commits with its slot, so the sample follows
  the slot's commit and its `may_stop` drain, and covers the slot's own
  bundle (section 6.1, phase 4).

Restore ends in the stop transition too, with every core counted as
running before it, so each core it restores not running takes its halt
sample at the restored machine's next cycle to issue (section 5.9). The
record keeps the earliest cycle, so a restored record that holds the
entry keeps it unchanged, and a restore without one gains it: the record
covers a restored halt whatever the snapshot carried.

The record consults neither the masks nor the trap enable: status
register 1 latches CM errors whatever the masks say, a host can read it
during the halt, and a host write can change the masks before the core
runs again. One record thus covers every result that rests on the
pending line: a host's read of status register 1 during the halt; the
composite error, and with it NEXUS ERROR, status bit 31, the host's
exception and its interrupt, and a running gang member's trap decision;
and the latches of the core's first slots after it runs again. None of
them records the reading, and none needs to know whether a halted
section has a line pending. The halt sample records more than a result
needs when nothing depends on the line before the core's own slots latch
it: status register 1 already holds it, RESET ERROR holds the latches
clear meanwhile, no modeled time passes before the core runs again, or
nothing reads status register 1 or a value formed from it. A strict-mode
stop the array raises at a halt sample comes before the halt has any
consequence: right after the commit that stopped the core, which stays
committed, before any modeled time passes. When one transition stops
several cores, it takes every halt sample, in ascending core order, and
the stop the array reports is the first, the lowest core's
(`design-array.md` §7.1).

**The `may_stop` bound.** A slot that issues a bundle marked `may_stop`
drains the array through it at its own end, in `seq_commit_end()` after
its commit (section 6.1, phase 4), before anything else happens: the
next slot, the advance's return, or a host operation. A stop the bundle
raises therefore halts the machine with every core at its state after
the slot that issued it, as lockstep leaves it (`design-array.md` §16.3,
question 1), and the stopping bundle's slot is committed and timed. So
no bundle that can stop is ever queued when the scheduler returns, which
keeps what a host operation sees of the machine as lockstep leaves it
(invariant S5), and lets the FEBI's recorder drain without stopping
(section 6.13).
In strict mode every bundle is so marked (`design-array.md` §7.3), and
the scheduler runs in lockstep.

**Idle bundles.** An idle bundle decodes to idle cycles only
(`design-array.md` §6.15), so the array has nothing in it to refuse, and
outside strict mode its marks only record: it cannot stop, and the
array does not mark it `may_stop`. In strict mode every mark stops, so
a period the skipper observed without a stop carried no mark, and its
skipped copies cannot stop either (section 6.9).

**Run-ahead and lockstep.** With the fast path `seq-run-ahead` on, the
scheduler drains only for samples, the error inspections the marks call
for, the `may_stop` bound and the slots of a log that runs under the
array's audit (section 6.17), and the array batches the rest. With it
off, the reference, the scheduler drains the array through every
bundle at the same point, the end of the slot that issued it, after the
commit, so every bundle executes before the next slot computes.
Invariant S5 states their equality: every slot receives the same inputs
and leaves the same effects record on both paths. The marks, and so
which slots inspect, may differ, but an inspection that finds no line
pending has no effect, and every sample is taken on both paths alike.

### 6.15 Modeled stops

A modeled stop halts the machine where no source says what the hardware
does (design D7). Each entry gives the stop, when it is raised and why
it is a stop:

- **`undefined-microword`:** a word with an undefined code, a reserved
  bit or a broken constraint would execute. The sources do not say what
  it does (`design-microword.md` §6.3).
- **`diagnostics-register`:** a word reads D-bus source 13. No layout is
  recovered, and no word of the image reads it (section 12).
- **`maddr-code-3`:** a word loads MADDR under memory-size code 3. No
  source describes the PALs under code 3 (manual §5.3).
- **`stack-empty`:** an instruction takes the top of an empty stack as
  its next address. The 2910 puts unknown data on the address (IDT410
  p. 5).
- **`ram-end-undefined`:** a word tests condition 12 or 13 after a word
  that did not shift the register file. The shift-end pins float.
- **`counter-conflict`:** a word loads the scratch counter and steps it.
  No source orders the two, and no word of the image or of TMC's
  diagnostic microcode does both (section 12; research survey §32, §33).
- **`shift-conflict`:** a word loads the shift register from the Y bus
  and shifts it with ENC-FLD-B SHIFT. No source orders the two, and no
  word of the image or of TMC's diagnostic microcode does both (section
  12; research survey §32, §33).
- **`monitor-conflict`:** a word loads the performance monitor's count
  from the Y bus and clears it with ENC-FLD-A
  CLEAR-PERFORMANCE-MONITOR. No source orders the two, and no word of
  the image or of TMC's diagnostic microcode does both (section 12;
  research survey §32, §33).
- **`ofifo-overrun`:** a word loads the output FIFO's registers
  (YBUS-DEST-SEL OFIFO, OFIFO-LO or OFIFO-HI) while a word pushed to full
  chips is pending (section 6.6). No source says what the load does to
  the pending word: TMC's 1991 diagnostics push only one word into a full
  output FIFO, and U216's equations are not drawn (companion §2.10;
  research survey §31, finding 4).
- **`diagnostic-mode`:** a word's own record is not idle by the array's
  test, `cm2_array_record_idle()`, while UCSR0 bit 3 is set. No source
  says what the 1991 board sends the array in this mode; TMC's 1991
  diagnostics run the sequencer's own units in it (section 6.5; research
  survey §33).
- **`register-mode-3`:** a UCCSA access under register mode 3. Its
  meaning is unknown (`design-febi.md` §6.2).
- **`nvm-access`:** a UCCSA write under register mode 2, which reaches
  register 3, or a write of register 2 that sets bit 11, NVM write.
  Register 3 drives the sequencer EEPROM, whose write cycle and contents
  no source gives, and what writing bit 11 does is unknown (manual
  §10.3; section 5.3). A read of register 3 is not a stop: TMC's
  hard-error report makes one on every hard error, and it returns the
  reading's 0xFFFFFFFF (section 5.3).
- **`control-store-busy`:** a host write of UCCSA in mode 0, or any
  UCCSD access, while a core of the access's group runs. The host's
  address takes the address lines only when the sequencer stops
  (companion §2.2), and no program writes the store while it runs.
- **`push-in-reset`:** a host push to the input FIFO while the core is
  in reset. A 7201A requires its write enable inactive around the end of
  a reset, and its data sheet does not say what a write then does
  (IDT7201 pp. 4, 5); when the board's reset ends is unknown (manual
  §10.2).
- **`gang-skew`:** a slot would leave a group's members out of step,
  with unequal FIFO lines or a pending output word on some members and
  not others, or an R0 write would join cores that are.
  No source gives the lines the Nexus returns for a gang whose FIFOs
  differ, and TMC wished for a Nexus check of the sequencers' step that
  the hardware lacked (`design-partitions.md` §6.7; manual §22, question
  18).
- **`unknown-control-store`:** under the strict switch, a core would run
  a store whose digest is outside the table or whose layout contradicts
  the configuration (section 6.11). The strict switch admits only known
  builds (design §1.3, D7); without it the case is a warning that names
  the digest.
- **`budget`:** the slot would exceed the microcycle limit (design
  §2.4).

`ram-end-undefined` is raised only by a word that tests the condition,
under an instruction that uses the test (section 6.4); a word under JZ,
JMAP, RFCT, RPCT, LDCT or CONT, and a trapped word, does not raise it.
No stop concerns the I/O ready line, which reads 1 on every machine
(decision D34); `io-absent` is a retired entry of the stop list, which
no slot raises (section 9).

A stop records the reason, the core, the slot's cycle, the executing
address and the raw word; `gang-skew` records also the group, the
two cores, the first line that differs and each core's value, and an R0
write's `gang-skew` names the write and its host (`design-partitions.md`
§9). A slot's computation does not see the array, so it leaves the cycle
0, and the scheduler fills it in (section 9). The computation formats a
stop's message only into a text sink its caller supplies, and a slot
supplies none: the scheduler reruns the one core whose stop it raises
with a sink, and the helper that found the stop writes the message,
for an undefined word `microword_explain()`'s explanation of its
faults (section 9).

A stop a slot raises halts the machine at the slot's start: the stopping
slot takes no sample, issues no bundle, is not timed and commits nothing
(section 6.1, phase 2), and the scheduler drains the array through the
previous slot's bundle, which cannot stop (section 6.14), so the trace
shows the stop after every bundle issued before it. A stop met by a host
operation, `register-mode-3`, `nvm-access`, `control-store-busy` or
`push-in-reset` from the sequencer or, through the FEBI's stop path, an
R0 write's `gang-skew`, halts the machine before the operation commits,
which then changes nothing: no member of the group changes, and R0 keeps
its value (section 7.2). A stop the array raises for a bundle marked
`may_stop` is the array's, not one of these: the slot that issued the
bundle is committed and timed, and the machine halts after it (section
6.14).

### 6.16 Worked examples

**From address 0 into the dispatch wait.** A machine after `cm2-emu boot`
(section 7.4): the start writes reset and then RUN. The first slot
executes the reset word, a jump to 0; address 0 does nothing; address 1
loads register 63 with 0xFFFF; address 2 jumps to 6; 6 loads register 40
with 0xFFFFF; 7 to 11 continue; 12 is a LOOP whose test always passes, so
it pops the empty stack and continues; 13 jumps to 16 in the image's
layout, and 16 to the diagnostic dispatch cycle. Its first word pops the
stack again and sets the page mode normal, its second writes 1 to the
time-sharing register, and the next two are the wait: one calls the
FIFO-drain handler when condition 14 holds, the other loads register 59
and the dispatch register with the head word's top bits and loops while
IFOR is false (the decoded image: addresses 0 to 16 and the diagnostic
cycle's first four words; companion §4.4). The idle skipper finds a
period of two slots with no counter and skips to the next host access. Section 11.5's boot test
checks this path.

**`IF-TO-OF-FOREVER`.** A host trap 6 sends the core to 0xFFF6, which
jumps to the routine. Its first word branches to itself while IFOR is
false; the second passes the head word through the bypass onto the Y
bus, pushes it to the output FIFO, pops the input FIFO and jumps back
(the decoded image, the routine's two words; companion §3.5, §4.7).
With the core waiting at the first word, a host word pushed at T is
moved into the holding register by the first slot at or after T's cut,
seen by the second, whose test of IFOR passes, and pushed to the output
FIFO and popped by the third. A host pop finds it from `cm2_time_ns_after()` of the third
slot's start (section 6.12). The microcode source defines the routine
as this copy loop (ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`), and the decoded
words match it in both layouts and both images (research survey §28,
finding 3). The routine also has a dispatch code, so one FIFO word with
argument 0 enters it through the dispatch cycle. Neither word tests for
room in the output FIFO. A push to a full one becomes the pending word,
and the next push before the host reads stops the machine with
`ofifo-overrun` (sections 6.6, 6.15). Section 11.5 checks it.

**A forced trap.** A word at address a issues FORCE-TRAP in slot c. Slot
c latches status bit 18, decides vector 3 and keeps a in `trap_address`.
In slot c+1 the word at a + 1 executes with its sequencing replaced; the
bank bits become ones; traps become disabled; the trap image saves a and
its word. In slot c+2 the word at 0xFFF3 jumps to itself through its
literal, which reloads the bank bits with 0, so the host reads the
micro-address 0xFFF3, as the 1991 diagnostic expects (companion §4.7).
Bit 18 raised the composite error at c's commit, but vector 3 cleared
the trap enable in time for c+1's decision, so no vector 0 follows.

**Cold boot's memory probe on a 262,144-bit machine.** Register 2 holds
the 1-Mbit code. The probe writes at 0xE0000, 0x60000 and 0x20000 and
reads 0xE0000 (manual §16.4). Under code 2 the three addresses become the
lines 0xA8000, 0x28000 and 0x08000. The array's 18-bit memory takes its
row from lines 8-15 and 17 and its column from lines 0-7 and 16, ignoring
lines 18 and 19: the first two give row 0x180 and column 0, the same
cell, and the third row 0x080, another. The read finds the second write,
0x100, and cold boot sizes the machine at 262,144 bits, as the hardware
does (research survey §23, finding 6). A 65,536-bit memory decodes lines
0-15, so all three meet and the read finds 0x40; a 1,048,576-bit memory
keeps all three apart and finds 0x400.

**The blinking wait.** With the counting register at 120,000 when the
wait begins, the first pass runs before any backward branch names a head
and leaves 119,999. The second pass is stepped and logged: three slots,
idle bundles, the register 119,998 after it. The summary has δ = −1 and
K = 119,997. At the next host yield, one millisecond of modeled time
later, the advance covers about 2,250 periods, 54 slots between two
refreshes, in about 125 jumps of the period advance, subtracts that
count from the register and adds three times it to the array's cycle
count. When K is reached, the last period runs through the reference
path, its third word falls through, and the routine scans for the next
plane: active skipping crosses its passes over rows that hold zero
(section 6.17), and the scheduler steps the pass that shows the plane.

### 6.17 Active skipping

Idle skipping leaves to stepping every loop whose bundles are active or
that samples the array (section 6.9). Some of those loops leave the
array as they find it: their bundles reload latches, flags and memory
with the values they already hold, and only the address they work at
moves. The blinking display's address scan over memory that holds zero
is one, and it is where an idle machine spends nearly all the slots it
steps (research survey §65, findings 5 to 7). Active skipping applies
further periods of such a loop without stepping them, with the results
stepping gives. It is the fast path `seq-active-skip`, whose reference
is stepping every slot; the array's half is the quiet repeat, the fast
path `array-quiet-repeat` (`design-array.md` §6.17).

**The idea.** The reference path executes one period while the array
audits it. If the audit finds that the period's bundles changed
nothing in the array but its counters, leaving its sense pipelines with
the outputs they began with in the same order, and the period's slots
changed nothing in the cores but one register per core, then each
further period can differ from the observed one only through that
register and through MADDR lines computed from it. Active skipping does
not try to prove from the words where those values can go. It evaluates
each further period from the observed period's log: a slot that reads
what differs is computed again by `seq_compute()`, the reference
computation, and everything it produces must equal what the observed
slot produced, the register, the lines and the record's lines aside;
every other slot reads what the observed slot read, so it computes what
that slot computed. A record whose lines differ passes only when the
array's row match finds that the row they reach holds what the observed
row held. The periods that pass are applied as idle skipping applies
its periods: their time through the cost model's period advance, their
bundles through the array's quiet repeat, which advances the array's
counters, and their monitor counts through `seq_pm_advance()`.

**The argument in brief.** Five facts carry it:

1. The reference path executed the observed period. Its slots had no
   effect but their bundles and samples, none of them an error sample,
   and the array's audit found its bundles quiet: they passed the owner
   test, no commit changed an element of the array's canonical state but
   the counters and the sense pipelines, and every sense pipeline ended
   with the form it began with (`design-array.md` §§5.6, 6.17).
2. The memories the period read hold still, and so does the array: no
   slot since wrote them, and an active summary is applied only in the
   advance in which its log ended, while no host operation has committed
   since and while the array's token for the audited window is valid
   ("Lifetime").
3. Each further period is evaluated slot by slot. A slot taken from the
   log reads exactly what the observed slot read, and a computed slot
   is the reference computation of the environment stepping would
   present, compared in full ("Evaluating a period").
4. A record whose lines differ reaches a row that holds what the
   observed row held, so the array's execution of the copy reads,
   writes, samples and records what the observed bundle did
   (`design-array.md` invariant I18), and every sample a further period
   takes equals the observed one.
5. Time, the array's counters and the monitors' counts advance through
   functions defined as equal to stepping: the period advance, the
   quiet repeat and `seq_pm_advance()` ("Applying it").

"Why it equals stepping" joins the five.

**The scan.** Between two planes the display routine examines memory
addresses one at a time (manual §11.4; research survey §25, finding 8;
common `blinking.lisp`). For each address it increments its address
register and keeps it within the ranges the routine examines, loads the
address's bit in every processor (LOADB, then LOADA), stores the result
at a fixed sink row (STORE), samples the global line two words later,
and goes on to the next address when no processor held a one. Otherwise
a second test, the same three cycles with the complementary ALU
function, goes on when every processor held a one, and a row whose bit
differs between processors is shown: a third STORE latches the lights,
and the routine returns to its counted wait. A pass over a row that
holds zero in every processor is a loop of 25 words in user memory and
23 in the self-address field; it issues three active bundles, samples
the global once and changes one register, by 1 (research survey §65,
findings 1 to 3). Idle skipping refuses it three times over: its
bundles are active, it samples, and seven of its words read the
register. Active skipping covers these passes; in memory that holds
zero they are every pass but those at the ranges' boundaries, which
run words the others do not.

A pass over a row that holds one in every processor, 31 words in user
memory and 29 in the self-address field, is stepped. Its two tests
store complementary values at the sink row, so the row changes and
changes back within the pass (research survey §65, findings 1 and 2),
and the audit, which compares at each commit, refuses it. Covering such
passes would need an audit that compares the window's end with its
start, and so a copy of every element a window may touch; the cold-boot
replays meet almost no such row (section 12, an inference), so the
simpler audit is kept (section 15).

**Finding a period.** Active skipping finds its periods with idle
skipping's heads, log and back-off (section 6.9), which run when either
fast path is on. A log is a candidate for two kinds of summary at once:
for an idle one while `log_idle` holds and for an active one while
`auditing` does (`src/seq/seq_skip.c`). `seq_skip_open_log()` makes it
a candidate for an idle summary when `seq-idle-skip` is on, and for an
active one when `seq-active-skip` is on and every running core branched
back in the slot that named the head; a head that leaves it a
candidate for neither opens no log (section 6.9, "Finding a period").
Each logged slot first passes the clauses every log has (no host operation
since the head, the same running cores); then `narrow_candidacy()`
drops each candidacy the slot refuses, and the log ends when it is a
candidate for neither:

- the idle candidacy ends at a slot with an effect besides its bundle
  or with an active bundle, as section 6.9's log does;
- the active candidacy ends at a slot whose effects record holds a
  `kinds` bit besides `SEQ_FX_BUNDLE` and `SEQ_FX_SAMPLE`, at a slot in
  which a core took an error sample (`SEQ_SAMPLE_ERRORS`; a slot takes
  one only when a line is pending, and a period must have none), and
  at the first refusal of the array's audit.

While the log is an active candidate it keeps, for each slot, the
environment the slot's commit left, each executing core's effects
record and samples, and the `may_raise_error` mark the array gave the
slot's bundle (section 5.7). It opens the array's audit with
`cm2_array_audit_begin()` where it captures the head's environment, so
that the window's first bundle is the one the first logged slot
issues; while the audit is open, each slot's batch drains the slot's
bundle, as lockstep does, so that after each logged slot
`cm2_array_audit_refusal()` covers its bundle. Whatever ends the active
candidacy closes the audit with `cm2_array_audit_end()`, and so does
the end of the log; a log that goes on as an idle candidate drains no
bundle for the audit. An array trace sink therefore costs active
skipping every period but leaves idle skipping as it is without one.

A log that ends without a summary names one clause: the clause that
ended its active candidacy, the broader summary's, when it had one, and
otherwise the clause that ended its idle candidacy or refused its idle
summary. The test of the summaries' clauses at the end of a period
(below and section 6.9) follows the same rule.

A period holds at most `CM2_ARRAY_PERIOD_MAX` (32) slots, which holds
the zero-row pass's 25 with room for a loop a few words longer.

**Eligibility.** A period that is not eligible for an idle summary, or
any period while `seq-idle-skip` is off, becomes an active summary
when all of these hold, for every running core:

1. **Effects.** Every logged slot's record has no `kinds` bit but
   `SEQ_FX_BUNDLE` and `SEQ_FX_SAMPLE`, and no slot took an error
   sample.
2. **Environment.** `seq_environment_matches()` finds the environment
   after the period equal to the head's in every member but, in each
   core, at most one register of the register file, the core's
   *varying register* c, and the monitor's count.
3. **The monitor.** No word of the period uses the performance monitor
   (the read sets of section 6.9), so its count changes only through
   `seq_pm_advance()`, as item 4 of section 6.9 argues.
4. **The array.** The audit found the period quiet: the window's first
   bundle was the one the first logged slot issued, and the window held
   the period's p bundles (`design-array.md` §6.17). An audit is never
   quiet while a trace sink is attached, since a sink receives every
   bundle.

The summary keeps the audit's token and the serial of the advance in
which its log ended (section 5.7). Nothing else is asked of the words:
no allowlist and no form of the register's update. Where the varying
register's value goes is found by evaluating each period with the
reference computation, not by listing the paths it could take.

The window and the log cover the same slots by construction: the audit
opens where the log starts and closes where the log ends. A window whose
first cycle or count of bundles differs from the log's is therefore a
bug in cm2, which fails the sequencer (section 9). The check applies
only to a log that ends with a period while still an active candidate,
the one log whose verdict is used; a log whose active candidacy ended
earlier discarded its audit's verdict then.

**Evaluating a period.** The log holds, for slots 0 to p − 1, the
environment before each slot (the head's for slot 0, and otherwise the
one the previous slot's commit left), each core's address, effects
record and samples, and the observed MADDR lines before each slot. Each
covered core x has its varying register c_x, or none, and two current
values: the register's value v_x and the MADDR lines m_x, which at the
head are the core's committed values. A further period is evaluated
slot by slot:

```text
evaluate_period():                     # true when the period repeats
    for j in 0 .. p-1:
        computed = some covered core x reads c_x in slot j, by
                       microword_reads() of its word,
                   or some covered core x has m_x different from its
                       observed lines before slot j
        if not computed:
            m_x = core x's observed lines after slot j, for every x
            continue                    # the slot is the observed one
        in the logged environment before slot j, set register c_x to
            v_x and the lines to m_x, for every covered core x
        for each covered core x:
            w = the decoded word at core x's logged address
            require seq_samples_needed(environment, x, w) equal to
                the samples the observed slot took
            seq_compute(environment, x, memories, w,
                        seq_own_idle(array, core x, w),
                        observed samples, &delta, &fx)
            in the logged environment after slot j, set register c_x
                and the lines to delta's; v_x, m_x = delta's
            require delta.next equal to that logged core in every
                member but the monitor's count
            require seq_effects_equal_but_lines(&fx, the observed
                effects record)
            if fx.record.fields.maddr differs from the observed
                    record's:
                require cm2_array_quiet_row_matches(array, token, j,
                    x, fx.record.fields.maddr)
            keep fx.record.fields.maddr for the quiet repeat
    require m_x equal to the observed lines at the head, for every x
    keep each v_x as the varying register after the period
    return true                         # a failed require: false
```

A slot is computed again, in every covered core, when some core's word
in it reads that core's varying register, which the generated read set
reports (`microword_reads()`; DP-A and DP-B are the register file's only
addresses, section 6.9), or when some core's lines differ from the
lines that core had before the observed slot. Every other slot is taken
from the log. The evaluation reads the log and never writes it. A
computed slot reads a working copy of the logged cores before the slot,
the machine's sequencers' only, with every covered core's current
varying register and lines written in, so every computed slot sees
every core's current values. Its result is compared with a copy of the
observed core after the slot, with the computed varying register and
lines written in.

The core comparison is `seq_core_differs_exempt()` with the monitor's
count exempt, the comparison the environment uses. The effects
comparison, `seq_effects_equal_but_lines()`, compares member by member,
never bytes, since a record's padding is no part of its value: the
`kinds` bits; the section record through `cm2_section_record_equal()`,
with its MADDR lines exempt, and the timing record through
`cm2_timing_record_equal()`, both generated from the field table
(`design-microword.md` §5.5), so a member the table gains is compared
without an edit; and the lines after the slot through
`seq_lines_equal()`. A member that only another `kinds` bit gives
meaning, such as the output word of `SEQ_FX_OFIFO_PUSH`, the scratch
write of `SEQ_FX_SCRATCH_WRITE` or the stop of `SEQ_FX_STOP`, is not
compared: the logged records hold no such bit, and equal `kinds` keep
the computed record from holding one. `seq_effects_equal_but_lines()`
is declared beside `seq_effects_t`, so a member the record gains is
added to it where the member is declared. The evaluation reads the
machine only through the memories view, `seq_own_idle()` and the
array's pure row match, and writes only its working copies and its own
buffers, so a period that fails leaves nothing behind.

**Why a slot taken from the log computes what the observed slot did.**
By induction over the slots of the period. A slot's computation reads
nothing but the environment, the memories and its samples (invariant
S2). The memories are those the observed period read (fact 2). Its
samples are the observed slot's (fact 4): a sense output depends only
on earlier bundles, and every earlier bundle of a further period is an
observed bundle or a matched copy of one, in a run of quiet periods.
Its environment equals the observed slot's in every member but each
core's varying register and MADDR lines: before the first slot because
the head's environment does (eligibility item 2 and the period-end
test), and after each slot because a computed slot's delta and effects
record were compared and a slot taken from the log produced the
observed ones. The pending records are the previous slot's timing
records, which the effects comparison covers. And the slot reads
neither member that differs. No core's word in it reads that core's
varying register, and a core's register file is read only through its
own word's DP-A and DP-B; every core's lines equal the observed ones,
or the slot would be computed. A core reads another core only through
the lines the Nexus combines over its group (`design-partitions.md`
M3): `form_nexus_in()` (`src/seq/seq_step.c`) reads each group member's
committed composite error, its `global_from_sr` flag, its shift
register and its global sample, never a register of the register file
or MADDR. So the slot receives the observed slot's inputs and produces
its delta and effects record.

**Why the varying register holds still across a slot taken from the
log.** A slot's one write to the register file goes to the register
`microword_written_register()` names, its word's DP-B (`run_alu()`,
`src/seq/seq_step.c`), and the microword generator requires that field
to be in the word's read set (`microword_reads()`, `design-microword.md`
§6.1). A word that writes core x's varying register therefore reads it,
and its slot is computed. A slot taken from the log leaves v_x as it
found it, which is why the evaluation updates v_x only at computed
slots, and it ends with the observed lines, since it produced the
observed delta.

**Why a computed slot is the slot stepping would run.** It runs
`seq_compute()`, the reference itself, on an environment that equals the
observed slot's in every member but the varying registers and lines,
which hold their current values: by the same induction, the environment
stepping would present. It takes the observed samples, which are
stepping's by fact 4, after checking that the word needs those samples
there. Its result is therefore stepping's. Where it differs from the
observed slot's in anything but the varying register, the lines and
the record's lines (a status, a branch, an effect, a timing record, a
mark, a stop), the period does not repeat, and stepping runs it.

**Applying it.** `seq_skip_apply()` applies an active summary at the
head, with position 0, as it applies an idle one (section 6.9). Before
anything changes it checks that the summary carries the current
advance's serial (`env->advance`), that the host generation is the one
the log recorded, and that `cm2_array_quiet_valid()` accepts the
summary's token. If one check fails it ends the summary, applies
nothing and names the check in its result (section 7.1); that is no
failure. Then:

1. It bounds the periods to evaluate, K: by the budget, ⌊m / p⌋ with m
   the microcycles left, and by the array's cycle limit, as in section
   6.9; by `SEQ_ACTIVE_CHUNK`, the periods one application evaluates at
   most; and by ⌈(L − s) / D⌉ + 1, with L the earlier of the advance's
   cut and the next event's first tick, s the next slot's start and D
   the observed period's length in ticks, so that it evaluates about as
   many periods as the time allows. The scheduler calls it only with
   s < L, since it leaves its loop at s ≥ cut and runs every event due
   by s first (section 6.12), so L − s is positive and the bound is at
   least 2; a call with `limit_tick` at or before s applies nothing.
2. It evaluates periods until one fails or K pass. A periods passed.
   The row matches it asks number at most K · p times the covered
   sections (`design-array.md` §6.17).
3. With A = 0 it applies nothing, ends the summary, and counts a
   failure of the head toward its back-off, so a loop whose next period
   never repeats is not logged at every pass.
4. Otherwise it asks the cost model to advance over up to A periods of
   the logged timing records, with the period's clocked mask, without
   starting a slot at or after L (`design-timing.md` §6.5), which
   returns k ≤ A and the events of those slots. With k = 0 it applies
   nothing.
5. It draws k·p microcycles from the budget; applies the k periods to
   the array with `cm2_array_quiet_repeat()`, given the token and each
   period's record lines; enters into each covered section's error
   marks, through `seq_error_marks_shift()`, the one way a bundle enters
   them, the logged marks of the last three bundles the skip applied,
   oldest first; and installs, through `seq_skip_batch()`, each covered
   core's varying register at its value after period k and its monitor
   count at `seq_pm_advance()` of the core and the events.

Every application ends the summary, and a log opens at the head, where
the last applied period's loop-back left the cores, as at any
loop-back. A run that only the chunk bounds therefore steps one logged
period after every `SEQ_ACTIVE_CHUNK` periods it applies, about 3 to 5%
of the skip's cost (*estimate*, section 12), which buys a summary with
one use and no state to carry between uses. Nothing is rolled back once
the cost model has advanced, so a failure of the quiet repeat or of the
batch fails
the sequencer for good, as for an idle skip; the checks before the
advance make a summary whose array has moved on a refusal, never such
a failure. The error marks steer only inspections: the copies are
quiet, so they drive no error line, every inspection after the skip
finds none, and every slot latches zero as stepping's slots do
(section 6.14).

**Lifetime.** An active summary is made at the end of an eligible
observed period and lives until its application or the next stepped
slot, whichever comes first. While it lives no slot runs, so the cores
stay at the head. Each of the three checks an application makes stands
for something the log cannot show: the advance's serial for whatever
happens between two advances; the host generation for a host operation
within the advance, an FEBI event the scheduler runs before the
application among them; and the array's token for any change of the
array since the audit, an issued bundle, a restore or an attached trace
sink. A summary that fails one is never applied, so no event has to end
it. The log of the next period may span the advance's return, as idle
skipping's does: its summary carries the serial of the advance in which
the log ended, a host commit between the two advances changes the host
generation, which the environment comparison at the log's end sees,
and a restore of the array between them closes the audit's window, so
the audit reports it not quiet.

**Why it equals stepping.** By induction over the periods after the
observed one. Suppose a period starts at the head from an environment
that equals the observed head's but in the varying registers and the
monitors' counts, with the memories the observed period read and the
array alike its state at the observed period's start: equal but for its
counters and where its sense pipelines keep their outputs, with each
pipeline's form the same (`design-array.md` §6.17). The
evaluation shows, slot by slot, that stepping the period computes the
observed slots' deltas and effects records but in the varying
registers, the lines and the matched records' lines, that it ends with
the lines the observed period ended with, and that it leaves each
varying register at the value the evaluation keeps. The quiet repeat's
invariant (`design-array.md` I18) gives that executing the period's
bundles, matched copies included, leaves the array's state alike,
drives the observed sense outputs, records no
inference the record does not already hold, and raises no stop. The
next period therefore starts from an environment of the same kind. The
cost model's period advance over the logged timing records is defined
as equal to timing the slots, whose timing records the comparison made
equal to the observed ones; `seq_pm_advance()` over the periods' events
equals counting them slot by slot; every slot latches zero errors. Every
FEBI access at or after the skip therefore finds the state stepping
leaves, at the same modeled time.

**The lights.** Active skipping ends before every strobe and lets the
strobe run on the normal path. A strobe is a STORE that holds LATCH-LED,
a code the lights own, so its cycle fails the owner test, which every
bundle of a quiet window must pass (`design-array.md` §6.14, §6.17); a
period that holds one is never summarized, and the scan's strobe lies on
the path that leaves the loop. Between strobes no light's stored state
changes and each lit-cycle total grows in closed form, so a view at any
cycle, one inside a skipped stretch included, reads what stepping gives
(`design-panel.md` P6, §6.2); views are taken at delivery points, after
the skip has advanced the array's counters. A skip changes no core's
run state: its periods have no `SEQ_FX_HOLD` and no `SEQ_FX_STOP`, and
its batch's stop transition finds every core running before and after.
So any view of whether a sequencer runs reads the same with active
skipping on and off, and a sequencer inside a skipped stretch is
running.

**What it leaves to stepping.**

- A loop that pops, refills or pushes a FIFO, writes the scratch RAM,
  changes a line the FEBI reads, latches an error, takes a trap or finds
  an error line pending.
- A loop whose state changes in two registers of one core, or in any
  member but one register of the register file and the monitor's count,
  as the eight shift-register loops of section 6.9 and the RPCT loops
  do.
- A loop that uses the monitor.
- A loop longer than `CM2_ARRAY_PERIOD_MAX` slots, as the blink-sync
  scan is, whose in-step check alone shifts the shift register 32 times
  for each address (common `blinking.lisp`, BLINK-LIGHTS-WITH-SYNCH).
- A loop whose array work is not quiet: a STORE that writes a value
  other than the one it overwrites, an element changed and changed back
  within the period, a cycle that uses a part, or a strobe.
- Any loop while an array trace sink is attached.
- Each period whose computed slots differ from the observed ones, or
  whose records reach rows that do not match.

In the scan these are the passes over a row of ones, the passes at the
memory limit, the pass into 0x600, the first pass in the self-address
field, whose NEW PAGE differs (research survey §65, finding 3), and the
pass that finds a row to show.

**What a refused attempt costs.** With `seq-active-skip` on, a log runs
at every head the back-off allows and named where every running core
branched back, active loops included, and each runs under an audit. A log on a loop that is not quiet ends at its first
refusal: the first effect besides bundles and samples, the first bundle
that changes the array, which `cm2_array_audit_refusal()` reports at the
end of its slot, or 32 slots without a return to the head. Beyond the
idle log's bookkeeping it costs the audit's drain, which executes the
bundles already queued earlier than run-ahead would but adds none, and
the window's bundles up to the refusal, each drained at the end of its
slot and executed on the serial path, without run-ahead's batching,
fusion or sharding. The back-off bounds how often a head pays: the n-th
consecutive failure at a head waits 2^n loop-backs, so a loop is
attempted about log2 N + 1 times over its first N passes, and once
every 65,536 passes after its sixteenth failure. Eight heads are
remembered; a workload that cycles through more loops than that forgets
the oldest and pays again when it returns to them. Section 12 estimates
the cost and names the measurements that bound it.

**A worked example.** On 8,192 processors over memory that holds
zero (research survey §65), the scan reaches its head, the word that
increments the address register, by a forward branch, so its first pass
runs before any head is named. The jump back at the end of the first
test names the head, and the second pass, at address a, is logged and
audited. Its 25 slots take one global sample and have no other effect;
register 39 goes from a − 1 to a; the audit finds the LOADB and LOADA
reloading latches and flags with what they held and the STORE writing
row 0x173 and flag 7 with what they held, and no refusal ends the log.
The period samples and its bundles are active, so it is no idle
summary; it becomes an active summary with c = 39. Evaluating the next
period, slot 0, the increment, which reads register 39, is computed with
register 39 = a, and its delta holds a + 1 with the status the observed
slot latched. Slots 1, 7, 14 and 16, the words that compare register 39
with the range bounds, latch the observed statuses while a + 1 stays
within them. Slot 18, the LOADB, loads MADDR with a + 1's lines; its
record differs from the observed one in its lines alone, and the row
match accepts it, since row a + 1, like row a, holds zero in every
processor, has neither its written bit nor its may-deviate bit set and
is reached without a reduction. Slot 19, the LOADA, is computed and
matched for the same reasons. Slot 20, the STORE, is computed because
MADDR differs before it; it loads row 0x173's lines again with the
observed NEW PAGE, and after it the lines equal the observed ones. The
other 17 slots come from the log: per period, 8 slots computed and 2
records matched. Periods pass until the time bound, about 230 in a
modeled millisecond at 4.296 µs a period; the cost model applies them,
the array adds 25 cycles a period to its count, register 39 advances by
the number of periods, and the summary ends. The log opens at the head
at once, the period that straddles the yield is logged across it, and
the next advance, in which that log ends, applies the summary made from
it. Near the memory limit, the period whose comparison in slot 7 finds
register 39 equal to the limit latches a zero status the observed slot
did not and fails; stepping runs it, and the next pass, whose comparison
borrows, wraps the address to 0x105 through the two words of the wrap,
which only such a pass runs (research survey §65, findings 1 and 2).

## 7. Interfaces

### 7.1 The sequencer's internal interface

`src/seq/seq.h` is the interface between the sequencer and the rest of
libcm2: the scheduler in `src/core/machine.c`, the FEBI in `src/febi/`,
snapshots and the native API. No header outside libcm2 includes it.

```c
/* The machine's sequencers: cores, stores, FIFOs, the skipper. */
typedef struct seq seq_t;

typedef struct seq_params {
	cm2_fastpath_set_t	 fastpaths;	/* the sets of section 7.6 */
	cm2_warning_log_t	*warnings;	/* the machine's (7.3) */
	uint32_t		 cores;		/* 1, 2 or 4 (design 9.4) */
	uint32_t		 scratch_words;	/* 16,384 on a rev-4 board */
	uint32_t		 clock_hz;	/* the CM clock (design 9.4) */
	cm2_layout_t		 layout;	/* the configured FPU's */
	uint32_t		 section_chips;	/* a power of two to 4,096 */
	bool			 strict;	/* an unknown store stops */
} seq_params_t;

/* A slot's per-core hook, for tests and traces (below). */
typedef struct seq_slot_observer seq_slot_observer_t;

/*
 * What a slot reaches outside the sequencer, lent by the scheduler.
 * advance is the serial of the scheduler's current advance, which the
 * scheduler increments each time it starts one (6.12, 6.17).
 */
typedef struct seq_env {
	cm2_array_t			*array;
	cm2_timing_state_t		*timing;
	const cm2_timing_profile_t	*profile;
	const cm2_nexus_route_t		*route;	/* of committed R0 */
	cm2_budget_t			*budget;
	const seq_slot_observer_t	*observer;	/* NULL in a machine */
	uint64_t			 advance;	/* the advance's serial */
} seq_env_t;

typedef enum seq_outcome {
	SEQ_RAN,		/* the slot committed */
	SEQ_HALTED,		/* no core runs: nothing happened */
	SEQ_STOPPED		/* a modeled stop; seq_stop_record() has it */
} seq_outcome_t;

/* What one slot did, for the scheduler and the machine trace (6.12, 9). */
typedef struct seq_slot_result {
	seq_outcome_t	 outcome;
	uint64_t	 cycle;		/* the slot's issue cycle */
	uint64_t	 start_tick;	/* the slot's start */
	uint64_t	 end_tick;	/* the next slot's start */
	uint8_t		 executed;	/* the clocked mask */
	uint8_t		 reset_word;	/* those that ran the reset word */
	bool		 lines_changed;	/* the FEBI samples after the slot */
	bool		 summary_made;	/* an eligible period ended here */
	const char	*summary_ended;	/* static: the lifetime rule, or NULL */
	const char	*period_refused; /* static: the clause, or NULL */
	uint32_t	 address[CM2_ARRAY_MAX_SECTIONS];	/* 18 bits */
} seq_slot_result_t;

/* The array samples one core's slot takes (section 6.1). */
#define SEQ_SAMPLE_READ_DATA	0x1u	/* read_data: its section's RDATA */
#define SEQ_SAMPLE_ERRORS	0x2u	/* cm_errors: observed (6.14) */
#define SEQ_SAMPLE_GLOBAL	0x4u	/* global_lines: the group's (6.10) */

typedef struct seq_samples {
	uint32_t	taken;		/* SEQ_SAMPLE_ bits; 0: none */
	uint16_t	read_data;
	uint8_t		cm_errors;	/* error lines of halves 1:0 */
	uint8_t		global_lines[CM2_ARRAY_MAX_SECTIONS];	/* 1:0 */
} seq_samples_t;

/*
 * Called once for each core that executes a slot the scheduler commits,
 * in ascending core order, after phase 3 and before phase 4 opens the
 * slot's batch (6.1): samples are those the core's computation received
 * (taken 0 when it took none), and delta and fx are what the commit
 * installs. It may read committed state, and it changes nothing.
 */
struct seq_slot_observer {
	void	*self;
	void	(*core_slot)(void *self, uint32_t core,
		    const seq_samples_t *samples, const seq_delta_t *delta,
		    const seq_effects_t *fx);
};

cm2_status_t	seq_create(const seq_params_t *params, cm2_budget_t *budget,
		    seq_t **seqp, cm2_error_t *error);
void		seq_destroy(seq_t *seq, cm2_budget_t *budget);

/* Run one slot of every running core (section 6.1). */
cm2_status_t	seq_slot(seq_t *seq, const seq_env_t *env,
		    seq_slot_result_t *result, cm2_error_t *error);

/* The cores that run: RUN set, RESET clear, not held (6.5). Pure. */
uint8_t		seq_running_mask(const seq_t *seq);

/* Core core's committed registers; core below the core count. */
const seq_core_t *seq_core(const seq_t *seq, uint32_t core);

/*
 * Fill *view with core core's memories as a slot's computation reads
 * them: const pointers, made on each call from the one record (5.3).
 */
void		seq_memories_view(const seq_t *seq, uint32_t core,
		    seq_memories_view_t *view);

/* Core core's control store, for reading (5.2). */
const seq_store_t *seq_core_store(const seq_t *seq, uint32_t core);

/*
 * Mark core's store identified, as found: its digest, and the identity
 * and verdict seq_known_identify() gave. Keeps them for
 * cm2_machine_store_identified(), empties the core's ring of newest
 * macroinstructions and clears the store's dirty flag.
 */
void		seq_core_store_identified(seq_t *seq, uint32_t core,
		    const seq_identified_t *found);

/* Whether a batch is open. Pure. */
bool		seq_batch_is_open(const seq_t *seq);

/* The sequencer's first failure, or NULL while it has not failed. Pure. */
const cm2_error_t *seq_failure(const seq_t *seq);

/*
 * What a host push into core's input chips does: CM2_SEQ_STOP for a
 * core in reset (push-in-reset), CM2_SEQ_DROPPED for full chips,
 * otherwise CM2_SEQ_ACCEPTED (6.6). Pure.
 */
cm2_seq_outcome_t seq_ififo_push_outcome(const seq_t *seq, uint32_t core);

/*
 * Restore every core's registers and memories and the host generation
 * from their saved form, seq_save()'s, into a machine fresh from
 * seq_create(), which no entry point has entered since, in one batch
 * keyed 0 and expecting every core (5.9): the generated parse checks
 * each element and installs it through its one writer, then
 * seq_restore_transition() refuses a core whose registers and memories
 * break a relation of 5.9, and every core restored not running takes its
 * halt sample. *stopped tells that a strict-mode halt sample raised a
 * stop. Returns with no batch open.
 */
cm2_status_t	seq_restore_state(seq_t *seq, const seq_env_t *env,
		    const uint8_t *bytes, size_t length, bool *stopped,
		    cm2_error_t *error);

/*
 * Write the sequencer's saved form, the generated seq_encode() of its
 * saved set (5.9), to writer. Refuses a failed sequencer and an open
 * batch with CM2_ERR_INTERNAL, and a stopped one, whose stop record no
 * saved form holds, with CM2_ERR_INVALID, writing nothing.
 */
cm2_status_t	seq_save(const seq_t *seq, const cm2_schema_writer_t *writer,
		    cm2_error_t *error);

/*
 * The longest saved form seq_save() writes for seq's machine: the
 * generated seq_max_bytes() for the sequencer's context, which is
 * private to seq.c (design-state-schema.md 7.2). A snapshot reader
 * sizes its buffer by it before it reads the form (design-snapshot.md
 * 6.2). Pure.
 */
size_t		seq_saved_max_bytes(const seq_t *seq);

/*
 * The layout text of the sequencer's saved form, the generated
 * seq_layout(), for the snapshot layout digest (design-snapshot.md 5.5).
 * A property of the build: it reads no machine.
 */
void		seq_saved_layout(const cm2_schema_writer_t *out);

/*
 * The digest of the generated saved form, then seq_stop_digest() of
 * the stop record (11.4). Pure.
 */
uint64_t	seq_state_digest(const seq_t *seq);

/*
 * Whether a and b differ in the fields of set (design-state-schema.md
 * 6.4), the first difference in *difference. For tests. Pure.
 */
bool		seq_state_differs(const seq_t *a, const seq_t *b,
		    uint32_t set, cm2_schema_difference_t *difference);

/*
 * One core's slot: pure. It reads the machine through env and mem, its
 * word and its samples, and writes only *delta and *fx (section 6.1).
 */
void		seq_compute(const seq_environment_view_t *env, uint32_t core,
		    const seq_memories_view_t *mem, const microword_t *w,
		    bool own_idle, const seq_samples_t *samples,
		    seq_delta_t *delta, seq_effects_t *fx);

/*
 * seq_compute() that also writes the message of the stop it raises into
 * text; the scheduler reruns the one core whose stop it raises through
 * it (section 9).
 */
void		seq_compute_stop(const seq_environment_view_t *env,
		    uint32_t core, const seq_memories_view_t *mem,
		    const microword_t *w, bool own_idle,
		    const seq_samples_t *samples, seq_delta_t *delta,
		    seq_effects_t *fx, char *text, size_t size);

/*
 * The monitor's count after slots with these events: core's count plus
 * what its mode and one-slot count count, modulo 2^40 (section 6.2).
 */
uint64_t	seq_pm_advance(const seq_core_t *core,
		    const cm2_timing_events_t *events, uint32_t section);

/* What one application of a summary did, for the machine trace (9). */
typedef struct seq_skip_result {
	bool		 active;	/* an active summary (6.17) */
	uint64_t	 periods;	/* periods applied */
	uint64_t	 slots;		/* periods times the period */
	uint64_t	 computed;	/* active: slots computed, over the
					   periods applied */
	const char	*refused;	/* active: static, why nothing or
					   no further period was applied,
					   or NULL */
	uint32_t	 refused_slot;	/* the failed period's slot */
} seq_skip_result_t;

/*
 * Apply the living summary's periods, idle (6.9) or active (6.17),
 * ending before limit_tick, in a skip's batch of its own.
 */
cm2_status_t	seq_skip_apply(seq_t *seq, const seq_env_t *env,
		    uint64_t limit_tick, seq_skip_result_t *result,
		    cm2_error_t *error);

/* The one writer of a control store; seq.c alone calls it (5.2). */
void		seq_store_write(seq_store_t *store, uint16_t address,
		    const cm2_microword_t *raw);

/* The stop record of section 9, or NULL while no stop was raised. */
const cm2_seq_stop_t	*seq_stop_record(const seq_t *seq);

/* The stop record's message (section 9), or NULL while no stop was. */
const char		*seq_stop_text(const seq_t *seq);
```

The sequencer's own files share a few steps that no caller outside
`src/seq/` may take, declared in its private header `seq_units.h`:

```c
/* What an entry point requires of the sequencer it enters (7.1). */
typedef enum seq_entry {
	SEQ_ENTRY_RUN,		/* a slot, host operation or skip: no batch */
	SEQ_ENTRY_RESTORE	/* seq_restore_state(): fresh, no batch */
} seq_entry_t;

/*
 * The first step of every entry point (7.1). Refuses with
 * CM2_ERR_INTERNAL a failed sequencer, naming its first failure; and,
 * failing the sequencer, a call inside another entry point, as from the
 * slot observer, whose batch it leaves to the outer entry point, and for
 * SEQ_ENTRY_RESTORE a sequencer any entry point has entered since its
 * creation. Otherwise marks the sequencer used (5.9) and inside an entry
 * point, and changes nothing else. A batch opens only inside an entry
 * point seq_enter() admitted, and none survives it, so a batch open at
 * an entry is a bug in seq.c that stops through cm2_fatal().
 */
cm2_status_t	seq_enter(seq_t *seq, seq_entry_t entry, cm2_error_t *error);

/*
 * The last step of every entry point seq_enter() admitted; returns
 * status and ends the entry point. Any status but CM2_OK fails the
 * sequencer: a batch still open is discarded without its end, and
 * *error becomes the first failure unless the sequencer has one. After
 * CM2_OK no batch may be open; one is a bug in seq.c that stops through
 * cm2_fatal().
 */
cm2_status_t	seq_leave(seq_t *seq, cm2_status_t status,
		    const cm2_error_t *error);

/* One executing core's slot, as the slot's batch commits it. */
typedef struct seq_slot_commit {
	const seq_delta_t	*delta;
	const seq_effects_t	*fx;
} seq_slot_commit_t;

/*
 * The slot's batch, phase 4 of seq_slot() (6.1): open it keyed by
 * start_tick and expecting executed, commit each executing core's memory
 * effects and delta from commits[core], and end it in seq_commit_end(),
 * draining the array with drain set. *stopped tells that the bundle or a
 * strict-mode halt sample raised a stop. Returns with no batch open.
 */
cm2_status_t	seq_slot_batch(seq_t *seq, const seq_env_t *env,
		    uint64_t start_tick, uint8_t executed,
		    const seq_slot_commit_t commits[], bool drain,
		    bool *stopped, cm2_error_t *error);

/* A control-store word a host commit stores: a fourth UCCSD write's. */
typedef struct seq_store_word {
	cm2_microword_t	raw;
	uint16_t	address;
} seq_store_word_t;

/* One host operation, as its batch commits it on every member (7.2). */
typedef struct seq_host_batch {
	cm2_seq_op_kind_t	 kind;
	uint8_t			 cores;		/* the members; 0 for a STOP */
	int8_t			 source;	/* a POP's: prepared->source */
	seq_core_t		 registers[CM2_ARRAY_MAX_SECTIONS]; /* R, W */
	const seq_store_word_t	*store;		/* a fourth UCCSD write's */
	cm2_seq_word_t		 word;		/* a PUSH's */
} seq_host_batch_t;

/* What a host batch did: the source's pop, the members' push outcome. */
typedef struct seq_host_done {
	cm2_seq_word_t		 word;
	bool			 popped;
	cm2_seq_outcome_t	 outcome;
} seq_host_done_t;

/*
 * The host operation's batch, which cm2_seq_commit() makes after its
 * refusals (7.2): open it keyed by the host generation plus one, advance
 * the generation, commit every member once as kind says, and end it in
 * seq_commit_end(). *stopped tells that a strict-mode halt sample raised
 * a stop. Returns with no batch open.
 */
cm2_status_t	seq_host_batch(seq_t *seq, const seq_env_t *env,
		    const seq_host_batch_t *batch, seq_host_done_t *done,
		    bool *stopped, cm2_error_t *error);

/*
 * The skip's batch, which seq_skip_apply() makes (6.9, 6.17): open it
 * keyed by key, the first skipped slot's start, expecting cores;
 * install each covered core's counting or varying register and monitor
 * count from registers[core]; and end it in seq_commit_end() with no
 * drain. Returns with no batch open.
 */
cm2_status_t	seq_skip_batch(seq_t *seq, const seq_env_t *env,
		    uint64_t key, uint8_t cores,
		    const seq_core_t registers[], cm2_error_t *error);

/*
 * Advance the host generation by one and return it: the identity of the
 * host operation whose batch seq_host_batch() has just opened, or of an
 * R0 commit. Only seq_host_batch() and cm2_seq_route_changed() call it.
 */
uint64_t	seq_host_generation_advance(seq_t *seq);

/*
 * The registers a reset leaves core with (6.5): a copy of core reset
 * with the schema's host rules, seq_core_reset(SEQ_CORE_RESET_HOST), so
 * each member a reset sets takes its reset value and every other member
 * keeps core's. The one definition of what a reset does to the
 * registers. Pure.
 */
void		seq_reset_image(const seq_core_t *core, seq_core_t *image);

/*
 * The FIFO rings (5.6), the only code that names a ring's slots and
 * indices; each checks the count before it reads or writes a slot.
 * seq_fifo_create() (seq_fifo_alloc.c) makes an empty ring, or returns
 * NULL when memory runs out; seq_fifo_bytes() is the host memory one
 * ring takes.
 */
seq_fifo_t	*seq_fifo_create(void);
void		seq_fifo_destroy(seq_fifo_t *fifo);	/* NULL accepted */
size_t		seq_fifo_bytes(void);
uint32_t	seq_fifo_count(const seq_fifo_t *fifo);
/*
 * The word offset places after the oldest, 0 naming the oldest, without
 * removing it; false, writing nothing, when the ring holds no such word.
 */
bool		seq_fifo_peek(const seq_fifo_t *fifo, uint32_t offset,
		    cm2_seq_word_t *word);
/* Append a word; false, changing nothing, when the ring is full. */
bool		seq_fifo_push(seq_fifo_t *fifo, const cm2_seq_word_t *word);
/* Remove the oldest word into *word; false when the ring is empty. */
bool		seq_fifo_pop(seq_fifo_t *fifo, cm2_seq_word_t *word);
void		seq_fifo_clear(seq_fifo_t *fifo);

/*
 * The output ring: the same functions over seq_ofifo_t, each word with
 * its quarter tag, which enters and leaves the ring with the word.
 * seq_ofifo_create() is in seq_fifo_alloc.c too.
 */
seq_ofifo_t	*seq_ofifo_create(void);
void		seq_ofifo_destroy(seq_ofifo_t *ofifo);	/* NULL accepted */
size_t		seq_ofifo_bytes(void);
uint32_t	seq_ofifo_count(const seq_ofifo_t *ofifo);
bool		seq_ofifo_peek(const seq_ofifo_t *ofifo, uint32_t offset,
		    seq_ofifo_word_t *word);
bool		seq_ofifo_push(seq_ofifo_t *ofifo,
		    const seq_ofifo_word_t *word);
bool		seq_ofifo_pop(seq_ofifo_t *ofifo, seq_ofifo_word_t *word);
void		seq_ofifo_clear(seq_ofifo_t *ofifo);

/*
 * The quarter tag of a word pushed while the chip-select register holds
 * chip_select: the number, modulo 4, of the section of 2^section_shift
 * chips that holds the chip or board chip_select addresses.
 */
uint8_t		seq_quarter_tag(uint16_t chip_select, uint8_t section_shift);
```

The primitives that open a batch, commit in one and end one are
`static` in `seq.c`, and only its batch operations above call them
("Batches inside four entry points", below):

```c
/* In seq.c, each static there. */

/* The kinds of commit batch, each with the key that names one. */
typedef enum seq_batch_kind {
	SEQ_BATCH_SLOT,		/* one slot; key: its start tick */
	SEQ_BATCH_HOST,		/* one host operation; key: its identity */
	SEQ_BATCH_SKIP,		/* one skip; key: its first slot's start */
	SEQ_BATCH_RESTORE	/* one restore; key: 0 */
} seq_batch_kind_t;

/*
 * Open a batch of kind for key before its first change, taking the
 * running mask then; expected is the mask of the cores that must commit
 * in it.
 */
cm2_status_t	seq_batch_open(seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, uint8_t expected, cm2_error_t *error);

/*
 * Commit one core's slot in the slot's batch, keyed by start_tick: apply
 * the record's refill, output push and scratch-RAM write, install
 * delta->next, and count the input and output words and the
 * macroinstruction the record carries in the core's observed record. It
 * decides nothing; the computation checked every effect.
 */
cm2_status_t	seq_commit_slot(seq_t *seq, uint32_t core,
		    uint64_t start_tick, const seq_delta_t *delta,
		    const seq_effects_t *fx, cm2_error_t *error);

/*
 * Commit a host read or write of core's registers in the batch of the
 * host operation whose identity is operation, and store *store unless
 * it is NULL. Registers with RESET set are installed as their reset
 * image, both FIFOs emptied. It keeps slots_running, which the stop
 * transition clears for a core the write stops.
 */
cm2_status_t	seq_host_commit_core(seq_t *seq, uint32_t core,
		    uint64_t operation, const seq_core_t *registers,
		    const seq_store_word_t *store, cm2_error_t *error);

/*
 * The host's pop of core's output FIFO, in the host operation's batch:
 * the oldest chip word into *word with *popped true, then a pending word
 * moves in behind every word before it; *popped false and nothing
 * changed while the chips are empty (6.6).
 */
cm2_status_t	seq_ofifo_host_pop(seq_t *seq, uint32_t core,
		    uint64_t operation, cm2_seq_word_t *word, bool *popped,
		    cm2_error_t *error);

/*
 * The one host push, in the host operation's batch: *outcome is
 * seq_ififo_push_outcome()'s, and only an accepted push appends word to
 * the input chips.
 */
cm2_status_t	seq_ififo_host_push(seq_t *seq, uint32_t core,
		    uint64_t operation, const cm2_seq_word_t *word,
		    cm2_seq_outcome_t *outcome, cm2_error_t *error);

/*
 * End the open batch, a slot's, a host operation's or a skip's, which
 * must be of kind and key (6.5): seq_stop_transition(), then, with drain
 * set, the array runs through the slot's bundle; then every core that
 * stopped gives its section's halt sample at the next cycle to issue, in
 * ascending order (6.14). *stopped tells that the bundle or, in strict
 * mode, a halt sample raised a stop.
 */
cm2_status_t	seq_commit_end(seq_t *seq, const seq_env_t *env,
		    seq_batch_kind_t kind, uint64_t key, bool drain,
		    bool *stopped, cm2_error_t *error);

/*
 * End the open batch, which must be a slot's, a host operation's or a
 * skip's of kind and key, with every core of its expected mask
 * committed: each core that ran when the batch opened and no longer
 * runs gets slots_running 0, and *stopped is the mask of those cores. A
 * core the batch changed whose state breaks a relation of 5.9 is a bug
 * in cm2 and stops through cm2_fatal(). Another batch
 * or none open, or a core of the mask not committed: CM2_ERR_INTERNAL,
 * nothing changed, *stopped 0. Only seq_commit_end() calls it.
 */
cm2_status_t	seq_stop_transition(seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, const cm2_timing_state_t *timing,
		    uint8_t *stopped, cm2_error_t *error);

/*
 * End the open restore's batch, as a stop transition from every core
 * running: *stopped is the mask of the cores restored not running. A
 * core whose state breaks a relation of 5.9 is refused
 * with CM2_ERR_INVALID naming the core and the relation; no restore's
 * batch open, another or none, or a core whose registers the restore
 * did not install, with CM2_ERR_INTERNAL. Either refusal leaves
 * *stopped 0.
 * Only seq_restore_state() calls it.
 */
cm2_status_t	seq_restore_transition(seq_t *seq,
		    const cm2_timing_state_t *timing, uint8_t *stopped,
		    cm2_error_t *error);

/*
 * Install core's registers in the open skip's batch, keyed by key: the
 * counting register and the monitor's count a skip advances (6.9). The
 * batch must be a skip's with that key, and core one of its expected
 * cores not yet committed; otherwise CM2_ERR_INTERNAL, nothing changed.
 * Only seq_skip_batch() calls it.
 */
cm2_status_t	seq_skip_commit_core(seq_t *seq, uint32_t core, uint64_t key,
		    const seq_core_t *registers, cm2_error_t *error);
```

**The batch rule.** Every change to a core's registers or memories
belongs to a commit batch: one slot's commits, one host operation's, one
skip's or one restore's. A batch opens explicitly, before its first
change, through `seq_batch_open()`, which takes the running mask then,
so no caller hands the sequencer a mask it could take too late, and
records the cores that must commit in the batch. It ends in
`seq_commit_end()`, or `seq_restore_transition()` for a restore. Only `seq.c`
opens one, in four places, each inside the batch operation of one entry
point and with the key that names it:

- `seq_slot_batch()`, phase 4 of a slot, before its first commit: the
  slot's start tick, with the executed mask (section 6.1);
- `seq_host_batch()`, which `cm2_seq_commit()` calls after every
  refusal, just before it advances the host generation: the operation's
  identity, the generation it is about to commit, with the group's mask
  for an ACCEPTED operation and no core for a STOP (section 7.2). Every
  operation opens one, one that changes nothing included;
- `seq_skip_batch()`, which `seq_skip_apply()` calls: the start tick of
  the first slot it skips, with the cores the summary covers (sections
  6.9, 6.17);
- `seq_restore_state()`, at the start of a restore: 0, with every core
  (section 5.9).

`seq_create()` writes each core's starting registers in a batch it opens
and ends itself, before it returns the machine.

**What the batch checks.** Two private functions of `seq.c` are the only
code that changes a core once it is created: the register writer, the
only code that writes a core's registers, and the memory funnel, the
only code that hands out a core's memories for writing, through which
every ring push, pop and clear, every scratch-RAM write and every
control-store write passes. Each requires the core to have entered the
open batch, and a write to a core that has not is a bug in `seq.c` that
stops through `cm2_fatal()`. A commit, or a restore's install of a core,
enters its core after its refusals and before its first change, so a
function that forgot to enter fails at its first write, and the batch's
end, which checks the relations of every core that entered, cannot miss
a core whose registers or memories changed. Every commit and every
restore write requires the open batch of its own kind and key: a slot's
commit the slot's batch with its start tick, a skip's commit the skip's
with its first slot's start, a host commit, pop or push the host
operation's with its identity, a restore's install and memory writes the
restore's. A batch takes one commit of each core of its expected mask; a
restore installs each core once, then writes its memories any number of
times. Each of the following fails with `CM2_ERR_INTERNAL`, changes no
core and fails the sequencer, through its entry point's `seq_leave()`:

- an open while a batch is open;
- a write with no batch open, or with another kind or key;
- a second commit of a core, or a commit of a core outside the mask;
- an end whose kind or key is not the open batch's, or that finds a core
  of the mask not committed.

A skipped end inside `seq.c` is therefore found at the next open, and an
omitted member at the end of its own batch, as an internal error rather
than a `gang-skew` blamed on the guest. `seq_stop_transition()` takes no
mask: it compares the mask taken when the batch opened with the run
states after it.

**Batches inside four entry points.** The primitives that open a batch,
commit in one and end one are `static` in `seq.c`, so no other file can
call them, and `seq.c` calls them only inside its batch operations, one
for each entry point: `seq_slot_batch()` for phase 4 of `seq_slot()`,
`seq_host_batch()` for `cm2_seq_commit()`, `seq_skip_batch()` for
`seq_skip_apply()`, and `seq_restore_state()` for a restore. Each opens
its batch, commits every expected core exactly once, from data indexed by
core or, for a restore, parsed from the saved form, and ends the batch
before it returns. As its postcondition it checks that no batch is
open: after a success an open batch is a bug in
`seq.c` that stops through `cm2_fatal()`, and after a refusal it
discards its batch, the sequencer having failed (below). The check is
one comparison and is always compiled, in tests and releases alike. So
nothing returns to its caller with a batch open, refused or not, no
batch spans calls, and a double commit, an omitted member or a skipped
end cannot be expressed outside `seq.c`. The checks above stay as a
backstop for `seq.c`'s own code. Snapshot save refuses a
failed sequencer, through `seq_failure()`, an open batch, through
`seq_batch_is_open()`, and a stopped sequencer, through
`seq_stop_record()`; the return of the scheduler's advance refuses an
open batch.

**A failed sequencer.** The entry points are the functions that return a
status and can change the sequencer: `seq_slot()`, `cm2_seq_commit()`,
`cm2_seq_route_changed()`, `seq_skip_apply()` and `seq_restore_state()`.
Each begins with `seq_enter()`, naming what it requires, and returns
through `seq_leave()`. An entry point that returns
any status but `CM2_OK` leaves the sequencer failed, whatever the
status: an internal error, a failed array drain or repeat, or a
restore's refusal of its input. `seq_leave()` discards a batch still
open, without its end: no transition, no relation check, no drain and no
halt sample, each commit already made staying as it is. It then keeps
the error as the first failure. Failure is sticky: `seq_enter()` refuses
every later entry point with `CM2_ERR_INTERNAL` naming the first
failure, before anything changes in the sequencer or beyond it, a slot's
bundle or a skip's repeat included; snapshot save refuses through
`seq_failure()`; and `seq_destroy()` works.

`seq_enter()` makes the refusals that concern the sequencer as a whole
before the entry point acts, each leaving the sequencer failed: a failed
sequencer; a call inside another entry point, as from the slot observer;
and a restore on a used sequencer, one any entry point has entered since
`seq_create()` (section 5.9). The batch open and every write require an
entry point `seq_enter()` admitted, a missing one being a bug in `seq.c`
that stops through `cm2_fatal()`; since no batch outlives its entry
point, a batch open when an entry point begins is such a bug too, and
stops the same way. The open refuses a failed sequencer, so an entry
point that a nested call failed commits nothing more. A refused restore
thus ends with its batch discarded and the power-up state installed
again, and only `seq_destroy()` remains for the machine being built. The readers,
`seq_core()`, `seq_running_mask()`, the views, `cm2_seq_lines()` and
inspection, keep working on a failed sequencer, for diagnosis: each core
holds its last committed state, canonical member by member, although a
discarded batch can leave the members of a gang apart. The rule needs no
list of failure sites, since every return of an entry point passes
`seq_leave()`.

**The relations beyond the registers.** Three relations tie a core's
registers to state beyond them (section 5.9): a pending output word
requires 512 words in the output chips; a core with RESET set equals its
reset image, `seq_reset_image()`, with both FIFO chips empty; and such a
core's section has the reset word's record pending, which the end asks
of `env->timing` through `cm2_timing_reset_word_pending()`, timing's one
definition of that record (`design-timing.md` §7.2). Every batch end
checks them, for the cores that entered the batch and, at a restore's
end, for every core. Since the register writer and the memory funnel
write only a core that entered the open batch, that is the one point
every change passes. A slot, a skip or a host operation cannot break
them: a slot's push becomes pending only at full chips, the host's pop
moves the pending word in, a host push into a core in reset is the stop
`push-in-reset`, and the host reset commit installs a reset core's image
with both chips emptied and returns its section's pending record to the
reset word's, which no slot replaces while the core is held. A break at
their end is a bug in cm2 and stops through `cm2_fatal()`. A restore's
input can break them, and `seq_restore_transition()` refuses it with
`CM2_ERR_INVALID`.

**Host commits.** `cm2_seq_commit()` forms every member's registers and
checks them with `seq_core_check()` before it opens the batch (section
7.2). The preparation keeps only the bits a register holds of every
value the guest writes (section 5.1), so no guest write forms a register
the check refuses: the check is a backstop that no guest reaches, and a
register it refuses is a bug in cm2, `CM2_ERR_INTERNAL`. Registers that
reach `seq_host_commit_core()` and would not be canonical as the
transition leaves them, with `slots_running` 0 for a core the write
stops, are a bug for the same reason: it refuses them with
`CM2_ERR_INTERNAL` naming the register and changes nothing, and the
machine has failed. It keeps the core's `slots_running`, which no host
write sets. A run state cannot change outside a batch at all: `seq_t`
is opaque, its cores reach other files only as `const` registers
through `seq_core()`, and the private writer is the only code that
writes them. The rule needs no list of callers. It costs a comparison
per commit, and at a batch end one comparison per changed core, with an
image comparison only for a changed core left in reset.

`seq_fifo_count()`, `seq_ofifo_count()` and `seq_fifo_peek()` only
read, and they are the ring functions the slot's computation calls,
through the memories view: the counts for the lines and the refill's
test, the peek at offset 0 for the refill's word. `seq_ofifo_peek()`
only reads too: host preparation takes a POP's reply and, through
`seq_tag_source()`, the oldest tag with it, and inspection and the
schema's hooks read the output words. The others write, and only
`seq.c` calls them, on a ring the memory funnel handed out, or at
creation and destruction.

`seq_nexus_in_t` is declared in `seq.h` as `design-partitions.md` §5.3
gives it: NEXUS ERROR and whether the group's composite errors differ,
from `seq_group_error()`, and the returned global and whether only
non-executing members set it. `seq_compute()` forms it from the
environment's cores and route and its samples' global lines (section
6.1). A core's FIFO conditions read its own committed lines (section
6.10).

The contracts:

- **`seq_create`** charges every core's raw store, decoded copy, scratch
  RAM and FIFOs to the budget's host-memory resource before allocating
  them, and fails with `CM2_ERR_BUDGET` or `CM2_ERR_NOMEM` leaving
  nothing allocated or charged. A core at creation is the core after a
  reset released with RUN clear: halted, `reset_word_next` set,
  `slots_running` 0, every register, FIFO and control-store word zero,
  every scratch word's data zero with good parity, as the scratch word's
  power-up reset gives it (section 5.9), and its store dirty, so the
  first slot it runs identifies the store (section 6.11). It writes each
  core's starting registers through the register writer, in a batch it
  opens and ends itself with no core running before it, so the batch
  stops nothing and owes no halt sample. A count of cores that the
  configuration accepts but the build does not support is refused with
  `CM2_ERR_UNSUPPORTED`, naming the count, and nothing is allocated.
  `cores` other than 1, 2 or 4, a scratch size other than a power of two
  up to 65,536, a `section_chips` other than a power of two up to
  4,096, and a NULL
  `warnings` are bugs in the caller and stop through `cm2_fatal()`; the
  configuration has refused such machines already (design §9.4; section
  6.10). The machine sets `section_chips` to `cm2_array_section_chips()`
  of the array it has created, the value by which the array places
  chips in sections, so the quarter tag and the placement share one
  value (`design-partitions.md` §5.4, invariant M8). `clock_hz` is the
  configured clock, which `cm2_timing_init()` has accepted for the
  machine's cost-model version (`design-timing.md` §7.2).
- **`seq_destroy`** releases every core's memories and returns their
  charge to the budget; NULL is accepted. It works on any sequencer, a
  failed one included. No entry point returns with a batch open, so it
  finds none. A discarded machine owes no halt sample.
- **`seq_failure`** is pure: the first failure's status and message, or
  NULL while the sequencer has not failed (above).
- **The slot observer**, `env->observer`, is NULL in a machine; a test,
  or a trace that wants each core's slot, sets it. `seq_slot()` calls
  its `core_slot` once for each core that executes a slot it commits, in
  ascending core order, after phase 3 and before phase 4 opens the
  slot's batch, with the core's samples, its delta and its effects
  record, the values the commit installs. It may read those and
  committed state through this header's `const` readers: no core has
  changed yet, so committed state is the state the slot computed from.
  It changes nothing: its arguments are `const`, the readers are the
  only other way into the sequencer, and an entry point it calls is
  refused and fails the sequencer. A slot that stops at its start, or
  that its decision pass ends, calls it for no core.
- **`seq_slot`** fills `*result` and returns `CM2_OK`, or the status of
  a failed array drain (`CM2_ERR_NOMEM`, `CM2_ERR_INTERNAL`), after which
  the machine has failed. The drains of the array's audit are among
  them: `seq_skip_watch()`, which the slot calls after its commit,
  returns the status of `cm2_array_audit_begin()` or
  `cm2_array_audit_end()` when one fails, and the slot returns it with
  the slot committed and the sequencer failed (section 6.17). A stop is
  an outcome, not an error. A core
  whose store is dirty is identified first (section 6.11): an unknown or
  contradicting store adds an entry to `warnings` naming its digest, or,
  with `strict`, is the outcome `SEQ_STOPPED` with
  `unknown-control-store`. The microcycle limit is checked next, and a
  slot that finds none left is `SEQ_STOPPED` with `budget` (section
  6.12). `env->route` is the route of committed R0
  (`design-partitions.md` §5.2), which no slot changes. With
  `SEQ_HALTED` no other member is set. With `SEQ_STOPPED`, `cycle` and
  `start_tick` name the slot: one stopped at its start has `executed` 0
  and `lines_changed` clear, and one the array or a strict halt sample
  stopped after its commit has them as a slot that ran. For a slot that
  committed, `executed` is the clocked mask, `address[x]` the 18-bit
  micro-address core x executed for each core of `executed` and 0 for
  the others, `reset_word` the cores that executed the reset word, whose
  address is 0, and `lines_changed` set when an executing core's record
  has `SEQ_FX_LINES`. `summary_made`, `summary_ended` and
  `period_refused` are the skipper's notes for the trace:
  `summary_made` is set when a summary, idle or active, was made at the
  end of the slot; `summary_ended` names the lifetime rule of section
  5.7 or 6.17 that ended one at the slot, and `period_refused` the
  eligibility clause of section 6.9 or 6.17 that refused the period the
  slot completed or the log it ended, the audit's reason among them,
  each a static string, or NULL.
- **`seq_running_mask`** derives the mask from UCSR0's RUN and RESET and
  `breakpoint_held`, so it cannot disagree with them (section 5.1).
- **`seq_core`**, **`seq_memories_view`**, **`seq_core_store`** and
  **`seq_core_store_identified`** take a core below the core count;
  another is a bug in the caller and stops through `cm2_fatal()`.
  `seq_memories_view()` fills `*view` from the one record of the core's
  memories, which only `seq.c` defines, each time it is called, so no
  copy of its pointers outlives a change (section 5.3).
  `seq_core_store()` hands readers a `const` store, for the digest
  of the identity check and for `cm2_machine_store_identity()`, so no
  file but `seq.c` holds a store it could write (section 5.2).
  `seq_core_store_identified()` clears the dirty flag, which is not
  canonical and belongs to no batch, keeps what identification found
  in the core's observed record and empties its ring of newest
  macroinstructions (section 6.11).
- **`seq_batch_open`**, static in `seq.c` like the commit calls and the
  ends below, opens the batch, taking the running mask and
  recording `expected`, the cores that must commit in it. A batch
  already open, or a failed sequencer, fails with `CM2_ERR_INTERNAL` and
  changes nothing, and its entry point fails the sequencer; an open
  outside an entry point `seq_enter()` admitted is a bug in `seq.c` that
  stops through `cm2_fatal()`. For `SEQ_BATCH_HOST` the key must be the host
  generation plus one, the identity the operation is about to commit,
  and for `SEQ_BATCH_RESTORE` it must be 0; another key is a bug in the
  caller and stops through `cm2_fatal()`. **`seq_batch_is_open`** is
  pure.
- **`seq_commit_slot`** requires the open slot's batch with
  `start_tick` as its key, and a core of its expected mask that has not
  committed in it; otherwise it fails with `CM2_ERR_INTERNAL` and
  changes nothing. A record with a stop, a core that is not running, or
  an effect the memories cannot take is a bug in the caller and stops
  through `cm2_fatal()`.
- **`seq_host_commit_core`**, **`seq_ofifo_host_pop`** and
  **`seq_ififo_host_push`** each require the open host operation's
  batch with `operation` as its key, and a member of its expected mask
  that has not committed in it; otherwise they fail with
  `CM2_ERR_INTERNAL` and change nothing. Each call is the member's one
  commit, whatever it changes, a pop of empty chips or a refused push
  included. `seq_host_commit_core()` refuses registers that would not be
  canonical as it installs them, the reset image for a reset core, with
  `slots_running` as the transition leaves it, with `CM2_ERR_INTERNAL`
  naming the register: `cm2_seq_commit()` checked them before it opened
  the batch, so they are a bug in cm2. It is also the host reset commit:
  registers whose RESET bit is set are installed as `seq_reset_image()`
  of them, and both of the core's FIFO chips are emptied, so a write
  that sets RESET, or any write to a core held in reset, leaves the core
  equal to its image (section 6.5). A `store` word is written through
  `seq_store_write()`, which marks the store dirty (section 6.11).
- **`seq_ififo_push_outcome`** and **`seq_ififo_host_push`** hold the
  one rule for a host push: `push-in-reset` for a core in reset,
  DROPPED for chips holding 512 words, otherwise ACCEPTED (section 6.6).
  The preparation takes a push's outcome from the first, and the commit
  pushes through the second, which applies the same function, so the
  two cannot disagree; only an ACCEPTED push appends the word, with its
  parity flag as given.
- **`seq_commit_end`** ends every slot's, host operation's and skip's
  batch, and nothing else ends one: `seq_slot_batch()` calls it once,
  with `drain` set when the slot's bundle is marked `may_stop` or
  `seq-run-ahead` is off; `seq_host_batch()` once, after its changes on
  every member, with `drain` clear (section 7.2); and `seq_skip_batch()`
  once, with `drain` clear (section 6.9). It first calls
  `seq_stop_transition()` with `kind` and `key`, which refuses a batch
  of another kind or key, or none, and an expected core that has not
  committed, with `CM2_ERR_INTERNAL`, no drain or halt sample being
  taken and the machine having failed; checks the relations of section
  5.9 for the cores the batch changed, a break being a bug that stops
  through `cm2_fatal()`; and ends the batch. Unless the drain stopped
  the machine, which then halts with the commit applied and takes no
  halt sample, it takes the halt sample of every core that stopped, in
  ascending core order, whatever an earlier one raised, so the inference
  record is a function of the issued bundles in both modes; in strict
  mode the stop it reports is the first the samples raised, the lowest
  core's, and the machine halts with the commit applied once every
  sample is taken (`design-array.md` §7.1). It returns the status of a
  failed array drain, after which the machine has failed.
- **`seq_slot_batch`**, **`seq_host_batch`** and **`seq_skip_batch`**
  each run one batch whole: the open, one commit of every expected core,
  from `commits[core]`, the members of `batch` or `registers[core]`, and
  the end, and they fail as those steps fail. Each returns with no batch
  open: after a success an open batch is a bug in `seq.c` that stops
  through `cm2_fatal()`, and after a refusal it discards its batch.
  Called while a restore's batch is open, each fails at its open with
  `CM2_ERR_INTERNAL` and changes nothing. `seq_host_batch()` fills
  `*done` with the word and flag the source's pop removed, the source
  being `batch->source`, and whether it popped, and with a PUSH's
  outcome, the lowest member's, which every member's equals while the
  group is in step (`design-partitions.md` invariant M6); for a STOP,
  `cores` is 0, and the batch opens and ends with no commit.
- **`seq_restore_state`** takes a sequencer fresh from `seq_create()`,
  one no entry point has entered since: no slot, host operation, skip or
  restore has run on it, not even one that changed nothing.
  `seq_enter()` refuses a used sequencer or an open batch with
  `CM2_ERR_INTERNAL`, which changes no core and fails the sequencer;
  tests make a fresh machine for each restore. It opens the restore's
  batch and parses `bytes` with the generated `seq_parse()`
  (`design-state-schema.md` §6.3), which refuses with `CM2_ERR_INVALID`,
  naming the element, a malformed form and every value of a single core
  that section 5.9 lists, and installs each core and each memory word
  through the hooks that reach its one writer (above, "The restore's
  hooks"). The cores precede their memories in the form, so no memory
  write can reach a core not yet installed. It then calls
  `seq_restore_transition()`, which checks the relations of section 5.9
  for every core and refuses a break with `CM2_ERR_INVALID`, naming the
  core and the relation, and otherwise ends the restore's batch and
  returns every core the snapshot holds not running; it takes those
  cores' halt samples as `seq_commit_end()` takes its own, such a core's
  `slots_running` being 0 already, as the core's check requires. Any
  refusal discards the restore's batch and fails the sequencer, and the
  caller destroys the machine it was building. A strict-mode stop at a
  halt sample halts the restored machine, its state restored. It returns
  the status of a failed array drain, after which the machine has
  failed. A restore's batch needs no key: one restore builds one fresh
  machine, so the batch's kind names it. The caller makes the in-step
  check once the Nexus has derived the route (section 5.9).
- **`seq_compute`** cannot fail: every input is canonical, and a word
  whose execution has no source becomes a stop in `fx` (section 6.15),
  whose `cycle` it leaves 0 for the scheduler to fill (section 9).
  `core` is a running core; `samples->taken` holds the samples phase 1
  found its word needs, or 0 in the decision pass, where every sample
  reads 0 (section 6.1). `own_idle` is what phase 1 found:
  `cm2_array_record_idle()` of the word's own record with UCSR0 bit 3
  set, and true otherwise. Its only writable arguments are `delta` and
  `fx`.
- **`seq_pm_advance`** is pure. `events` are those of one slot, or of
  skipped periods during which the mode stayed fixed and the one-slot
  count was none (section 6.9); a one-slot count with more than one slot
  in `events` is a bug in the caller and stops through `cm2_fatal()`.
- **`seq_skip_apply`** applies the summary that lives at the cores'
  heads, idle (section 6.9) or active (section 6.17), and fills
  `*result`. It applies nothing, opens no batch and reports 0 periods
  when no summary lives at the heads; for an idle summary, when the
  head re-check fails or a tested count allows no period; for an
  active summary, when it carries another advance's serial than
  `env->advance`, when the host generation differs from the log's, when
  `cm2_array_quiet_valid()` refuses its token, or when no period passes
  the evaluation, each checked before anything changes; and for either,
  when `limit_tick` is at or before the next slot's start, when the
  budget or the array's cycle limit allows no period, or when the cost
  model's advance allows none. Otherwise it installs the advances through
  `seq_skip_batch()`, keyed by the start tick of the first slot it skips,
  with the cores the summary covers, whose transition finds no core
  stopped, since a skip changes no run state. Its failures are the
  funnel's refusals, `CM2_ERR_INTERNAL` for a call after the run
  stopped, for repeated bundles the array did not find idle or for a
  quiet repeat the array refuses after the cost model advanced, and
  those of the array's repeat or quiet repeat and of the batch; each
  leaves the sequencer failed. A refused period of an active summary,
  and a summary that one of the three checks refuses, is no failure:
  `result->refused` names the comparison or the check.
  It times the periods through `cm2_timing_advance_periods()` with
  `env->profile`, the parameters' `clock_hz`, which the advance needs
  for its implicit limit (`design-timing.md` §6.5), `env->timing` and
  `limit_tick`.

The longest period is the array's `CM2_ARRAY_PERIOD_MAX`, 32
(`design-array.md` §7.1), the one name for it: the summaries' arrays,
the array's repeat and quiet repeat, and the cost model's period
advance (`design-timing.md` §7.2) all use it, so no two limits can
disagree. It holds both shapes of the blinking display's pass over a
row that holds zero, 25 and 23 slots, the passes active skipping covers
(research survey §65, finding 2).

**The register list.** Section 6.9 compares whole cores, section 5.9
checks every register on restore, snapshots and the inspection of
section 7.3 walk them. A walk written by hand is a list, and a register
missing from it fails nothing. `src/seq/state.schema` therefore declares
the registers once, as the fields of the state schema's owner `seq_core`
in the order of section 5.1, each with its width, its bounds and its
rules for the power-up and host resets, and the ALU status's seven flags
as the fields of `seq_alu_status` (section 5.9). The struct of section
5.1 is generated from it, so section 5.1 shows its result, not a second
declaration. The generated `seq_core_differs()` is the comparison of
section 6.9, made on a copy given the head's counting register and
monitor count; `seq_core_check()` checks each member's width or codes
and then, through its relation hook, the relations between members that
section 5.9 lists; the saved form, the reset image of section 6.5 and
the inspection table come from the same declaration. Every walk that
meets the `status` member descends into `seq_alu_status`, so its seven
flags, `carry_from_logic` among them, reach snapshots, the comparison
and restore like every register. A member exists only through the
schema, so no walk can miss one.

**The restore's hooks.** `seq.c` defines the hooks of its private owners
after including `src/seq/seq_state_gen.inc`, all `static`
(`design-state-schema.md` §§5.1, 7.2). `seq_set_core()` installs a
parsed core through `write_core()` and `seq_mut_memories()` hands out a
core's memories through `memories_to_write()`, the two writers the batch
rule guards; `seq_memories_set_store()` stores a raw word through
`seq_store_write()`, `seq_memories_set_ififo()` pushes a word through
`seq_fifo_push()` and `seq_memories_set_ofifo()` a word with its tag
through `seq_ofifo_push()`, and `seq_memories_set_scratch()` writes a
scratch word in place; `seq_set_host_generation()` sets the generation.
Each `set` hook of `seq` and the `mut` hook stop through `cm2_fatal()`
unless the restore's batch is open, which only `seq_restore_state()`
opens, and the memories' `set` hooks act only on memories
`seq_mut_memories()` handed out. The `get` and `ref` hooks read through
`seq_core()` and the memories view, and the live hook gives the
parameters' core count and scratch size. On these `seq.c` builds the
functions it exports: `seq_restore_state()`; `seq_save()`, which refuses
a failed sequencer and an open batch with `CM2_ERR_INTERNAL` and a
stopped one with `CM2_ERR_INVALID`, and otherwise writes the generated
`seq_encode()`; `seq_state_digest()`, the digest of the generated saved
form followed by the stop record's, `seq_stop_digest()` (section 11.4);
and `seq_state_differs()`, the generated comparison, for tests.

### 7.2 The FEBI interface

The FEBI reaches the sequencer through three functions: one that takes
the array samples an operation rests on at its cut, one that prepares
the operation from committed state and those samples without changing
anything, and one that commits a prepared operation; pure functions
beside them read lines and bound the next change. Every host operation,
a FIFO push or pop or a register read or write, names its host and goes
through the same sample, prepare and commit, so there is one place where
host operations change the sequencer. The sequencer resolves the cores
an operation reaches from the route the FEBI passes, which is the route
of committed R0 except in the in-step check before an R0 write
(`design-partitions.md` §6.3); a machine of one sequencer takes the same
path with a group of one.

**One header.** `src/seq/seq_port.h` declares everything the two sides
share: the word, the lines, their list and the skew of section 5.6; the
operation, its outcomes, its samples and the prepared and committed
operation; the provenance bits with the registry entry each names; the
stop reasons with their names and the stop record (section 9); and
`cm2_seq_port_ops_t`, the table of operations through which the FEBI
calls the sequencer. It includes cm2's public headers and the core's
`internal.h`, for `cm2_fatal()` and the route's type
(`design-partitions.md` §5.2), never a header of the sequencer's or the
FEBI's implementation, so the FEBI and its tests compile against it
alone. This header is the FEBI's adapter contract (`design-febi.md`
§7.2, §7.3). The FEBI declares no types of its own for these values, so
no second set exists to keep in agreement with this one. `seq_febi.c`
fills one table for a machine, `seq_febi_ops`: each operation calls the
function of its name in `seq.h` with the sequencer and the machine's
environment bound, and converts nothing. The build's import check
(`tests/imports.txt`) keeps it the one path: only `seq_febi.o`
references `cm2_seq_prepare()` and `cm2_seq_commit()`, and only
`src/core/machine.o`, which hands the table to the FEBI it builds,
references `seq_febi_ops` (`design-partitions.md` invariant M2). The
FEBI's rig fills another table with a scriptable stand-in
(`design-febi.md` §11.2).

In `seq_port.h`:

```c
/* A sequencer register as the FEBI decodes it (manual 10.2). */
typedef enum cm2_seq_reg {
	CM2_SEQ_REG_UCSR0,	/* control and status register 0 */
	CM2_SEQ_REG_UCSR1,	/* status register 1: reads only */
	CM2_SEQ_REG_UCCSA,	/* address register, or register 2 or 3 */
	CM2_SEQ_REG_UCCSD	/* control-store data, a word at a time */
} cm2_seq_reg_t;

typedef enum cm2_seq_op_kind {
	CM2_SEQ_PUSH,		/* a word into the input FIFO */
	CM2_SEQ_POP,		/* the oldest word out of the output FIFO */
	CM2_SEQ_READ,		/* a register's value */
	CM2_SEQ_WRITE		/* a register write */
} cm2_seq_op_kind_t;

/* One host operation, as the FEBI of host's unit decodes it. */
typedef struct cm2_seq_op {
	cm2_seq_word_t		word;	/* PUSH: word and parity; WRITE: data */
	cm2_seq_op_kind_t	kind;
	cm2_seq_reg_t		reg;	/* READ and WRITE */
	uint32_t		host;	/* the unit's Nexus host port, 0..3 */
} cm2_seq_op_t;

/*
 * How a prepared operation ends; cm2_seq_outcome_allowed() gives the
 * outcomes each operation can have.
 */
typedef enum cm2_seq_outcome {
	CM2_SEQ_ACCEPTED,	/* the commit performs it */
	CM2_SEQ_DROPPED,	/* PUSH to full chips: not committed */
	CM2_SEQ_WAIT,		/* POP: no word at this boundary */
	CM2_SEQ_STOP,		/* a modeled stop; the commit raises it */
	CM2_SEQ_NO_TARGET	/* the route gives the host no target */
} cm2_seq_outcome_t;

/*
 * Whether op can end in outcome, the one statement of the rule (7.2):
 * any operation ACCEPTED or NO_TARGET, only a PUSH DROPPED, only a POP
 * WAIT, and only a PUSH or a READ or WRITE of UCCSA or UCCSD STOP. Pure.
 */
static inline bool
cm2_seq_outcome_allowed(const cm2_seq_op_t *op, cm2_seq_outcome_t outcome)
{
	bool store_access = (op->kind == CM2_SEQ_READ ||
	    op->kind == CM2_SEQ_WRITE) && (op->reg == CM2_SEQ_REG_UCCSA ||
	    op->reg == CM2_SEQ_REG_UCCSD);

	switch (outcome) {
	case CM2_SEQ_ACCEPTED:
	case CM2_SEQ_NO_TARGET:
		return (true);
	case CM2_SEQ_DROPPED:
		return (op->kind == CM2_SEQ_PUSH);
	case CM2_SEQ_WAIT:
		return (op->kind == CM2_SEQ_POP);
	case CM2_SEQ_STOP:
		return (op->kind == CM2_SEQ_PUSH || store_access);
	}
	return (false);
}

/*
 * The provenance bits, as P(name, bit, entry): each names one exported
 * value or access and the registry entry CM2_INFERENCE_<entry>. The
 * constants and cm2_seq_provenance_inference() expand this one list.
 */
#define CM2_SEQ_PROVENANCE(P)						\
	P(IFIFO_READY,		0x0001u, SEQ_FIFO_LINES)		\
	P(IFIFO_EMPTY,		0x0002u, SEQ_IFIFO_MODEL)		\
	P(IFIFO_CAPACITY,	0x0004u, SEQ_IFIFO_MODEL)		\
	P(EXCEPTION,		0x0008u, SEQ_COMPOSITE_ERROR)		\
	P(HOST_VALUE,		0x0010u, SEQ_HOST_REGISTERS)		\
	P(READ_PARITY,		0x0020u, SEQ_HOST_REGISTERS)		\
	P(UCCSD_ORDER,		0x0040u, SEQ_UCCSD_WORD_ORDER)		\
	P(RESET,		0x0080u, SEQ_RESET_EFFECTS)		\
	P(REGISTERS_2_3,	0x0100u, SEQ_REGISTERS_2_3)		\
	P(GLOBAL,		0x0200u, SEQ_GLOBAL_PATH)		\
	P(NEXUS,		0x0400u, NEXUS_SIGNAL_PATH)		\
	P(GANG_READ,		0x0800u, NEXUS_GANG_READ)		\
	P(ARBITRATION,		0x1000u, NEXUS_READ_ARBITRATION)	\
	P(GROUP_ERROR,		0x2000u, NEXUS_ERROR_COMBINE)		\
	P(HALTED_SECTION,	0x4000u, HALTED_SECTION_UNCLOCKED)	\
	P(IO_READY,		0x8000u, IO_READY_ALWAYS)

/* CM2_SEQ_PROV_IFIFO_READY and the rest. */
enum {
#define P(name, bit, entry)	CM2_SEQ_PROV_##name = bit,
	CM2_SEQ_PROVENANCE(P)
#undef P
};

/* The registry entry a CM2_SEQ_PROV_ bit names; no other value. */
static inline cm2_inference_t
cm2_seq_provenance_inference(uint32_t bit)
{
	switch (bit) {
#define P(name, value, entry)	case value: return (CM2_INFERENCE_##entry);
	CM2_SEQ_PROVENANCE(P)
#undef P
	}
	cm2_fatal("0x%x is not one sequencer provenance bit",
	    (unsigned int)bit);
}

/* The array samples a host operation rests on, taken at its cut. */
typedef struct cm2_seq_samples {
	uint64_t	epoch;		/* the state they were taken in */
	uint8_t		taken;		/* bit x: section x's lines sampled */
	uint8_t		global_lines[CM2_ARRAY_MAX_SECTIONS];	/* 1:0 */
	bool		stopped;	/* a strict-mode stop at a sample */
} cm2_seq_samples_t;

/* A host operation, resolved against the route and committed state. */
typedef struct cm2_seq_prepared {
	cm2_seq_op_t		op;
	uint8_t			cores;		/* the group it acts on */
	int8_t			source;		/* accepted POP, READ: the
						   answering member; else -1 */
	bool			arbitrated;	/* source not by direct bit */
	cm2_seq_word_t		reply;		/* POP, READ: the whole reply */
	uint64_t		epoch;		/* derived (below) */
	struct {				/* CM2_SEQ_PROV_ bits */
		uint32_t	reply;		/* outcome, data, effect */
		uint32_t	parity;		/* reply.parity_ok */
	}			prov;
	cm2_seq_outcome_t	outcome;
	cm2_seq_stop_reason_t	stop;		/* with CM2_SEQ_STOP */
} cm2_seq_prepared_t;

/* What a commit did; the reply is the prepared operation's. */
typedef struct cm2_seq_committed {
	bool		lines_changed;	/* the FEBI samples after it */
	bool		stopped;	/* the commit ended in a modeled stop */
} cm2_seq_committed_t;

/*
 * The sequencer as the FEBI reaches it. seq is the context the table's
 * filler passes; each operation is the function of its name in seq.h
 * with the sequencer and the machine's environment bound.
 */
typedef struct cm2_seq_port_ops {
	cm2_status_t	(*sample)(void *seq, const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    cm2_seq_samples_t *samples, cm2_error_t *error);
	void		(*prepare)(const void *seq,
			    const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    const cm2_seq_samples_t *samples,
			    cm2_seq_prepared_t *prepared);
	cm2_status_t	(*commit)(void *seq,
			    const cm2_seq_prepared_t *prepared,
			    cm2_seq_committed_t *committed,
			    cm2_error_t *error);
	void		(*host_lines)(const void *seq,
			    const cm2_nexus_route_t *route, uint32_t host,
			    cm2_seq_lines_t *lines);
	bool		(*route_in_step)(const void *seq,
			    const cm2_nexus_route_t *route,
			    cm2_seq_skew_t *skew);
	cm2_status_t	(*route_changed)(void *seq, cm2_error_t *error);
	uint64_t	(*next_change)(const void *seq,
			    const cm2_seq_prepared_t *prepared);
} cm2_seq_port_ops_t;
```

In `seq.h`:

```c
/*
 * Take the samples op rests on, at the access cut and before its
 * preparation: for a UCSR0 READ, the global lines of each member of its
 * group whose global source is the array; for any other operation,
 * nothing. It observes the array only when such a member exists, and
 * the array records the readings the samples rest on. It changes no
 * sequencer state.
 */
cm2_status_t	cm2_seq_sample(const seq_t *seq, const seq_env_t *env,
		    const cm2_nexus_route_t *route, const cm2_seq_op_t *op,
		    cm2_seq_samples_t *samples, cm2_error_t *error);

/*
 * Resolve op's target from route and prepare the operation on every
 * core of it. Pure: reads committed state, route, timing, op and the
 * samples taken for op at this cut; writes only *prepared.
 */
void		cm2_seq_prepare(const seq_t *seq,
		    const cm2_nexus_route_t *route,
		    const cm2_timing_state_t *timing,
		    const cm2_seq_op_t *op, const cm2_seq_samples_t *samples,
		    cm2_seq_prepared_t *prepared);

/* Perform a prepared operation once, on every core of its group. */
cm2_status_t	cm2_seq_commit(seq_t *seq, const seq_env_t *env,
		    const cm2_seq_prepared_t *prepared,
		    cm2_seq_committed_t *committed, cm2_error_t *error);

/* The lines host's HSTAT, interrupts and credit read. Pure. */
void		cm2_seq_host_lines(const seq_t *seq,
		    const cm2_nexus_route_t *route, uint32_t host,
		    cm2_seq_lines_t *lines);

/* One core's lines and counts, for inspection (section 5.6). Pure. */
void		cm2_seq_lines(const seq_t *seq, uint32_t core,
		    cm2_seq_lines_t *lines);

/*
 * Whether every group of route is in step, by committed group states.
 * On false, *skew names the lowest group out of step. Pure.
 */
bool		cm2_seq_route_in_step(const seq_t *seq,
		    const cm2_nexus_route_t *route, cm2_seq_skew_t *skew);

/*
 * An R0 write committed: advance the host generation. An entry point
 * (7.1), refused with the first failure on a failed sequencer.
 */
cm2_status_t	cm2_seq_route_changed(seq_t *seq, cm2_error_t *error);

/* The next start tick while a core of the group runs; else UINT64_MAX. */
uint64_t	cm2_seq_next_change(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared,
		    const cm2_timing_state_t *timing);
```

**Lines.** `cm2_seq_lines()` reports section 6.6's lines of one core
from committed state. `ififo_capacity` is 512 minus the input chips'
count, and 0 while the core is in reset; `ofifo_words` is the output
chips' count. Each value carries its own bits, set only in the cases
in which the readings section 6.6 chose among give it another value:
`prov.ififo_ready` holds `IFIFO_READY` while the input chips hold 256 to
511 words; `prov.ififo_empty` holds `IFIFO_EMPTY` while they are empty
and the holding register is full; `prov.ififo_capacity` holds
`IFIFO_CAPACITY` while the holding register is full, the case in which a
FIFO without prefetch would accept one word fewer; and `prov.exception`
holds `EXCEPTION` while the composite error rests on a latch other than
the two parity errors and the forced trap (section 6.8). Every other
value carries none. `cm2_seq_host_lines()` gives the lines a host's
HSTAT, interrupts and posting credit read, formed from its groups as
`design-partitions.md` §6.4 gives them, each value with the OR of that
value's bits over the members it comes from, and with the values of an
absent target, which carry none, when the host has none; with one
sequencer they are the core's lines while the route reaches it.

**Samples.** `cm2_seq_sample()` is the one place where the preparation
of a host operation reaches the array's sense outputs; the halt samples
that follow a commit are the stop transition's (section 6.5). It runs
at the access cut, before preparation, resolves the read group from the
route as preparation does, and takes what the operation needs:

- **A UCSR0 READ whose group has a member whose source latch selects the
  array.** Bit 26 is the returned global of the read's source, and such
  a member sends its section's lines (section 6.10;
  `design-partitions.md` §6.6). The function observes the array at the
  next cycle to issue and samples, through `cm2_array_sample()`, the
  global lines of every such member, members that are not running
  included; the array records the readings the values rest on
  (`design-array.md` §6.10).
- **Every other operation** takes nothing and makes no array call: a
  UCSR0 READ whose members all send their shift registers, and every
  operation but a READ of UCSR0. A write that stops a member takes its
  halt sample in its commit's stop transition, after the write (section
  6.5).

For a PUSH the call takes nothing, changes nothing, cannot stop and
cannot fail, whatever the state: no reply bit of a push rests on the
array. The FEBI relies on that when it prepares a push outside any
access, to compute its posting credit (`design-febi.md` §6.5); the push
is never committed there, so the preparation leaves nothing behind.

The FEBI calls it for every sequencer operation it prepares, so which
operations need samples is decided here and nowhere else. A READ of
UCSR0 never waits, so its samples are taken once per access, and every
inference they record belongs to an access that completes, or to the
strict-mode stop that ends it there: such a stop sets `stopped`, and the
FEBI ends the access before preparation as a stopped run, returning no
value. The samples carry the epoch of the state they were taken in, the
derived epoch of the commit rule below, and nothing runs between them
and the preparation (`design-febi.md` P3). Every preparation needs
samples of its own: an operation that waits takes fresh samples at each
cut at which the FEBI prepares it again, since samples from an earlier
cut carry an older epoch. A drain that fails returns the array's status,
after which the machine has failed.

**Prepare.** `cm2_seq_prepare()` reads committed state and its
arguments only, writes only `*prepared`, and reserves nothing, so
dropping a preparation is a complete cancellation. `op->host` is below
4. `samples` are those
`cm2_seq_sample()` took for `op` at this cut: samples whose epoch is not
the current one are a bug in the caller and stop through `cm2_fatal()`.
The prepared reply is the whole reply, UCSR0's bit 26 included, so the
provenance the FEBI checks in strict mode is complete before the
commit. It resolves the target from the route
(`design-partitions.md` §6.3). `route` is the route of committed R0 for
every operation the FEBI prepares; the in-step check alone takes the
route an R0 write would leave (below).

- **PUSH and WRITE** act on the host's write group W(u): `cores` is its
  mask and `source` is −1. The outcome is NO_TARGET when W(u) is empty.
- **POP and READ** act on the group of the host's read source r(u):
  `cores` is that group's mask. When the outcome is ACCEPTED, `source`
  is the answering member that `design-partitions.md` §6.3's rule
  names; for a POP without the direct bit, preparation finds it through
  `seq_tag_source()`, which reads the lowest member's oldest word and
  tag with `seq_ofifo_peek()`. Any other outcome leaves `source` at −1.
  The outcome is NO_TARGET when the host has no read source.
  `arbitrated` is set when `source` is a member and the direct bit is
  clear.

It then prepares the operation on each core of `cores` and combines
their outcomes. Each core's outcome:

- **PUSH:** STOP with `push-in-reset` while the core is in reset;
  otherwise ACCEPTED while `ififo_capacity` > 0, and DROPPED while the
  input chips hold 512 words (section 6.6).
- **POP:** ACCEPTED while `ofifo_words` > 0, with `reply` the answering
  member's oldest word and its parity flag; otherwise WAIT.
- **READ and WRITE:** ACCEPTED, except for the stops below.

`cm2_seq_outcome_allowed()` in `seq_port.h` states which outcomes each
operation can have, and the stops below are what makes STOP possible
for an operation; no other passage restates the rule. The FEBI's switch
over the outcome treats one the function refuses as an internal error,
`CM2_ERR_INTERNAL`, and the tests of section 11.2 check every
preparation against it.

The stops are `register-mode-3` for UCCSA under register mode 3,
`nvm-access` for a UCCSA write under register mode 2 and for a write of
register 2 that sets bit 11, `control-store-busy` for a UCCSA write under
register mode 0 or any UCCSD access while the core runs, and
`push-in-reset` for a PUSH while the core is in reset (section 6.15). A
read of UCCSA while the core runs is not a store access: it returns the
micro-address, which the driver reads to suspend a process (companion
§6). The group's outcome is STOP when any core stops, with the reason of
the lowest stopping core, so a group in mixed run states cannot have its
store written; otherwise DROPPED when any core drops a PUSH, WAIT when
any core waits on a POP; otherwise ACCEPTED. A group in step drops or
waits on every member or on none (`design-partitions.md` invariant M6).

The provenance has two parts, so that the FEBI records each reading
only where a result uses it. `prov.parity` holds what the reply's
`parity_ok` rests on: `READ_PARITY` for a register read (below), and
nothing for a POP, whose word carries no provenance. `prov.reply` holds
what the outcome, the reply's data and the operation's effect rest on.
It is the OR of each member's own bits; for a PUSH, of the bits of the
capacity, which decides its outcome, and for a POP, of those of the
word count, as `cm2_seq_host_lines()` gives them for the host; and of
the group bits of `design-partitions.md` §6.3: `GANG_READ` for a POP or
a UCCSD read on a group of two or more, `ARBITRATION` for an arbitrated
read on such a group whose members' replies differ, `GROUP_ERROR` for a
UCSR1 read whose bit 31 comes from members whose composite errors
differ, and `HALTED_SECTION` for a UCSR0 read whose bit 26 the members
that are not running decide.

An operation whose kind or register is out of range, or whose host is 4
or more, is a bug in the FEBI and stops through `cm2_fatal()`; the
FEBI's decode makes one impossible, and a UCSR1 write never arrives
(`design-febi.md` §6.3).

**What the registers do.** Section 5.4 gives the bits; the operations
add these rules:

- **UCSR0.** A READ returns section 5.4's composition, with bits 22 to
  24 and 31 from the source's own lines and bit 26 the source's returned
  global, which preparation forms from the samples: each member's output
  is bit 0 of its shift register when its source latch selects the shift
  register, and otherwise the OR of its section's sampled lines, and the
  returned global is the OR of the members' outputs, an inference
  (section 6.10). A WRITE stores the written bits, and RESET, RUN and
  CONTINUE act (section 6.5), and so does a trap request (section 6.8).
- **UCSR1.** A READ returns section 5.4's composition, with bit 31
  NEXUS ERROR over the source's group (section 6.8). A WRITE never
  arrives.
- **UCCSA in mode 0.** A READ returns, with UCSR0 bit 9, the saved trap
  address, and otherwise the micro-address the board drives: the host
  address while the core is halted, held or in reset, the bank bits and
  next address while it runs. A WRITE sets the host address, 18 bits,
  and the UCCSD cursor to 0.
- **UCCSA in mode 1.** Register 2, read or written as section 5.3
  gives it; a WRITE that sets bit 11 is the stop `nvm-access`.
- **UCCSA in mode 2.** Register 3: a READ returns 0xFFFFFFFF and
  changes nothing; a WRITE is the stop `nvm-access` (section 5.3).
- **UCCSD.** A READ returns word `cursor` of the microword at the host
  address, or of the saved word with UCSR0 bit 9, and steps the cursor.
  A WRITE sets word `cursor` of the word being assembled, and the
  fourth write stores the word through `seq_store_write()`; the cursor
  steps.

The cursor counts 0 to 3 and wraps: the loader writes the address again
before each microword (companion §6), and the board's order of the four
words is the reading `seq-uccsd-word-order`. The FEBI resolves a
register write's parity before the commit: a checked bad write is
rejected before it reaches the sequencer, and an unchecked write is
permitted (`design-febi.md` §6.3). The register operation therefore
receives data only, while an input push keeps its parity flag for the
sequencer's FIFO check (section 6.6). A register read returns
`parity_ok` true under `seq-host-registers`, with `READ_PARITY` in
`prov.parity`, so that the FEBI records the reading only when its parity
check uses the flag. The bits that follow are `prov.reply`'s.
`HOST_VALUE` is set for a read whose value rests on that reading (the
bank bits, the reserved bits of UCSR1, bits 30:29 of UCSR0),
`UCCSD_ORDER` for every UCCSD access, `RESET` for a write that sets
RESET, `REGISTERS_2_3` for an access to register 2 or a read of
register 3, `GLOBAL` for a UCSR0 read when bit 26 comes from the array,
`NEXUS` for every UCSR0 read, whose bits 22 to 24 and 31 are the Nexus's
returned lines and whose bit 26 is the returned global, and `IO_READY`
for every UCSR0 read, whose bit 15 is an I/O ready signal of decision
D34. A UCSR0 read also takes the source's `prov.ififo_empty`, which
holds `IFIFO_EMPTY` when its chips are empty and its holding register
full: bit 22 is the Nexus's input-empty line, which by the inference of
section 6.6 carries U140's GBUS IF EMPTY, as HSTAT's input-empty bit
does. Bit 18 takes nothing: it is LOCAL IF EMPTY H, whose value in that
case TMC's 1991 test reads (section 6.6), so UCSR0 rests on the reading
only through bit 22.

**Commit.** `cm2_seq_commit()` makes every refusal before it changes
anything. It compares the preparation's epoch with the current one
(below), refuses an outcome it cannot commit, and, for an ACCEPTED
READ or WRITE, forms every member's registers and checks them with
`seq_core_check()`. Each refusal fails with `CM2_ERR_INTERNAL` and
changes nothing; a register the check refuses is a bug in cm2, since
the preparation keeps only the bits each register holds (section 7.1).
It then hands the operation to `seq_host_batch()` (section 7.1), which
opens the operation's batch with `seq_batch_open()`, keyed by the
identity the operation is about to commit, the host generation plus one,
and expecting every core of `cores` for an ACCEPTED operation and no
core for a STOP, and advances the host generation once, through
`seq_host_generation_advance()`, to that identity. A refusal after the
advance is a bug in cm2, and the machine has failed. It performs the
prepared operation on every core of `cores`, in ascending order, which
is immaterial because each touches only its own core, and nothing else.
Each member commits once in the batch, through one call that carries
the identity (section 7.1):

- PUSH appends the word to each member's input chips through
  `seq_ififo_host_push()`, with its parity flag as given, so a push
  whose parity the FEBI forced keeps `parity_ok` false and latches the
  input-FIFO parity error at its refill (section 6.6). The batch reports
  the lowest member's outcome, which every member's equals while the
  group is in step, and the commit checks that it is ACCEPTED; a failed
  check is a bug in cm2, `CM2_ERR_INTERNAL`, which fails the sequencer
  (section 7.1).
- POP removes the oldest output word of every member through
  `seq_ofifo_host_pop()`, and then writes a member's pending word, if it
  holds one, to that member's chips (section 6.6). The batch reports the
  word and flag the source's pop removed, the source being
  `prepared->source`, the answering member that preparation chose, which
  need not be the group's lowest member (`design-partitions.md` §6.3);
  the epoch keeps that choice valid, since preparation made it from the
  committed words the commit pops. The commit checks that the source
  popped and that word and flag are the prepared reply's, as for a push.
  The removal happens whatever the FEBI's parity check of that word
  finds, so a bad word never sticks at the head.
- READ commits every member's registers through
  `seq_host_commit_core()`, unchanged but, for UCCSD, for the cursor,
  which steps; its reply is the prepared one.
- WRITE applies the register's rule to every member through
  `seq_host_commit_core()`, which also stores the assembled word of a
  fourth UCCSD write. A write that sets RESET installs each member's
  reset image there, both FIFO chips emptied (section 6.5), and also
  returns the pending records of the members' sections to the reset
  word's through `cm2_timing_reset_pending()` with their mask
  (`design-timing.md` §7.2).
- STOP records the stop in the sequencer's stop record, naming the
  lowest stopping core, the host and that core's next micro-address, at
  the next cycle to issue, and sets `stopped`, changing no core or
  FIFO. The commit does not halt the machine itself: the caller does,
  the FEBI ending the access as a stopped run on `stopped`
  (`design-febi.md` §7.1), which halts it at that cycle.
- The operation ends in one `seq_commit_end()`, after every member's
  commit, whose stop transition checks the batch-end relations of
  section 5.9 and compares the run states with those the batch took when
  it opened (sections 6.5, 7.1). A write that clears RUN or sets RESET
  for running members is followed there by each such member's halt
  sample, in ascending order, at the write's cut. An operation that
  changed no register ends there too, and its transition does nothing. A
  strict-mode stop at a halt sample sets `stopped` once every sample is
  taken, reporting the lowest core's; the operation stays committed on
  every member, and the FEBI ends the access as a stopped run
  (`design-febi.md` §16.1).
- Before the batch opens, every member's group state must equal the
  lowest member's (invariant M6, `design-partitions.md` §4), and after
  the batch has ended, each member's group state, formed from its
  committed core and lines, must equal the one prediction, which the
  operation's shape step gives from the lowest member's group state: the
  outcome and the group state after are functions of the operation and
  that state alone (`design-state-schema.md` §6.6). A difference is a
  bug in cm2, `CM2_ERR_INTERNAL` naming the operation, the member and
  the first difference, and the machine has failed. The batch end's
  relations
  guard each core alone and stop the process first when one breaks; the
  prediction check guards the operation's effect on the group state,
  which keeps the members in step.
- The advance of the host generation ends every loop summary (section
  5.7), and `lines_changed`, derived by comparing each member's lines
  before and after the commit, values and provenance, tells the FEBI to
  sample its conditions after the commit, as the scheduler has it do
  after a slot whose lines changed (section 6.1).
- The preparation must describe the state the commit acts on. Its
  `epoch` is derived, never maintained: the timing state's
  `next_start_tick` plus the host generation. Every slot, stepped or
  skipped, moves the next start later, and no host operation moves it;
  every host commit and every R0 commit advances the host generation,
  and no slot does. Neither decreases, so the sum changes at every
  change of committed state and a preparation's epoch matches only the
  state it was prepared from. The commit compares it with the current
  sum before it opens the batch. A stale preparation, a second
  commit of one preparation, or a DROPPED, WAIT or NO_TARGET committed
  is a bug in the caller and fails with `CM2_ERR_INTERNAL`, changing
  nothing. Committing once is therefore enforced, not assumed, and no
  list of the operations that change the sequencer has to advance a
  counter. A DROPPED push changes no sequencer state, so it has no
  commit: the FEBI completes the write at its stamp (`design-febi.md`
  §6.2, `febi-ififo-full`).

**In step and regrouping.** `cm2_seq_route_in_step()` compares the
committed group states of every group of `route`, each member's FIFO
lines and whether it holds a pending output word, with
`seq_group_states_in_step()`, the comparison the slot's check uses
(section 5.6; `design-partitions.md` §1.3, invariant M6). A group POP
moves a pending word into each member's chips, so members that agree on
the lines but not on the pending word would not change alike; the
pending word's value does not count. The FEBI calls it with the
route an R0 write would leave before the write commits, and raises
`gang-skew` instead of committing when it fails; restore calls it after
deriving the route (section 5.9). `cm2_seq_route_changed()` is called by
the Nexus after every committed R0 write and at no other time; the
host generation it advances ends every summary and every preparation
made under the old route (`design-partitions.md` §6.12). The
generation is the sequencer's state, so the call is an entry point
like every other change to it (section 7.1): it passes `seq_enter()`,
which places it outside every batch and refuses it on a failed
sequencer, and the FEBI ends the run in the sequencer's failure when
it returns one.

**Next change.** `cm2_seq_next_change()` returns the next slot's start
tick while some core of the prepared operation's group runs and
`UINT64_MAX` while every one is halted, held or in reset (section
6.12). Lines and counts change only at a commit, and a slot's commit is
visible from `cm2_time_ns_after()` of its start, so no change is
visible sooner; the FEBI makes that conversion.

**How the requirements of `design-febi.md` are met.** Section 7.2 of
that document states requirements on this interface; its sections 7.1,
7.3 and 16.1 add more. Each is met:

- **§7.2: committed input-ready, input-empty, output-ready and other
  Nexus-facing signals, with canonical senses and provenance; the
  sequencer owns depth, thresholds, prefetch and whether a prefetched
  head consumes capacity.** `cm2_seq_lines()` and
  `cm2_seq_host_lines()` from committed state; every line true when its
  condition holds; per-value `CM2_SEQ_PROV_` bits, carried where the
  readings differ (section 6.6); 512 words, ready at 256 free words, a
  prefetching holding register outside the capacity (sections 5.6, 6.6).
- **§7.2: guaranteed acceptance capacity, the words the host can enqueue
  without loss: 512 minus the input chips' count, the holding register's
  place not counted.** `ififo_capacity`, 0 in reset: only the microcode
  pops the input FIFO, so between two host operations the capacity can
  only grow and every counted push succeeds, also while the core is
  halted (section 5.6); a group in step has one capacity
  (`design-partitions.md` invariant M6).
- **§7.2: prepare one push of a word and `parity_ok` without mutation
  or reservation; commit it once without an intervening slot.**
  `cm2_seq_prepare()` is pure; the access cut runs no slot between
  preparation and commit (section 6.12); the commit keeps the parity
  flag as given; the derived epoch makes a second commit fail.
- **§7.2: prepare one pop with its word and parity, without removal;
  commit the removal once, a checked parity-error pop included; FIFO
  words carry no provenance, and each producer records at production.**
  The preparation carries the source's oldest word and its flag and
  nothing else; the commit removes the word whatever the FEBI's check
  finds; a microword whose push rests on `seq-ofifo-model` marks it in
  its bundle (section 6.13), and the FEBI records its own parity policy
  when it corrupts a push.
- **§7.2: host and microcode FIFO operations totally ordered by the
  access cut, with no same-edge case.** A slot that began before the
  access's first tick has committed, its pops and pushes included; one
  that begins at or after it has not started (`design-timing.md` §6.6);
  no result depends on a call order.
- **§7.2: a canceled preparation leaves nothing behind, and a retry is a
  new transfer.** Preparation writes nothing; the FEBI drops the
  structure, and a retry prepares again from the state at its own stamp.
- **§7.2: the earliest possible readiness or capacity change; reset as a
  prepared operation; the sequencer resets its FIFOs.**
  `cm2_seq_next_change()`, which the FEBI converts with
  `cm2_time_ns_after()`; a UCSR0 write that sets RESET is an ordinary
  prepared WRITE, whose commit empties the FIFOs (section 6.5).
- **§7.2: a push accepted, or dropped with nothing changed when the
  chips are full, which the FEBI completes under `febi-ififo-full`; a
  push in reset the stop `push-in-reset`; a pop accepted or waiting;
  the outcomes `cm2_seq_outcome_allowed()` admits, any other an internal
  error; sampling a push takes nothing, changes nothing and never stops;
  no unchecked pointer or index; HSTAT and interrupts record the
  sequencer's provenance, value by value; status reads do not pop.**
  A push to full chips is DROPPED and never committed, a push in reset
  STOP with `push-in-reset`, a pop of an empty FIFO WAIT, and every
  preparation's outcome is one `cm2_seq_outcome_allowed()` admits
  (section 11.2); NO_TARGET for a host the route gives no target, which
  the FEBI leaves unacknowledged; `cm2_seq_sample()` takes nothing for
  a push; words, enumerations, masks and counts cross, and ring indices
  never leave `seq_fifo.c`; each line carries its own `CM2_SEQ_PROV_`
  bits, and every bit maps to an entry of section 16.2 through
  `cm2_seq_provenance_inference()`, which `seq_port.h` expands from the
  bits' list; no READ changes a FIFO.
- **§7.2, §7.3: the adapter contract.** `seq_port.h` is the contract:
  the FEBI uses its types and calls the sequencer only through
  `cm2_seq_port_ops_t`, and includes no other header of `src/seq/`.
- **§7.3: error and FIFO lines; typed register preparation with data,
  parity and parity-valid information; the control bits, masks, trap
  requests, register mode and word order are the sequencer's.** The
  composite error and the FIFO lines are lines; `cm2_seq_reg_t`, READ
  and WRITE; a write takes data whose parity the FEBI has resolved, and
  a read returns good parity under `seq-host-registers`; sections 5.4,
  6.5 and 6.8 and the UCCSD cursor own the rest.
- **§7.1: conversions and durations; advance and next-event services
  under the cut and the expiry order, sampling after each slot,
  nanosecond events also while halted, a bounded skip.**
  `design-timing.md`'s conversions and durations; `machine_advance()`
  (section 6.12) cuts slots in ticks and runs events by their nanosecond
  stamps, also while the cores are halted, runs exactly one slot when a
  waiting transfer advances to its next candidate, has the FEBI sample
  after every slot whose lines changed, and skips only to the target's
  cut and the next event, reading no host clock.
- **§16.1: the recorder is `cm2_array_record_inference()`, which never
  stops and drains the array first; the caller checks strict mode
  before the action.** The FEBI records the sequencer's provenance
  through it (section 6.13); no bundle that can stop is queued when the
  scheduler returns (section 6.14), so its drain cannot stop; the
  samples a read rests on are taken before
  preparation, so the prepared provenance is complete when the FEBI
  checks it; and a halt sample's strict-mode stop comes right after the
  commit that stops a core, before any result rests on its reading
  (section 6.5).

### 7.3 The native API

`include/cm2/machine.h` is the native API of design §9.3: a machine
built from a configuration, driven through FEBI registers like any front
end, and inspected. Its register calls name a FEBI unit and enter the
front-end contract's funnel, `fe_access()`, in one stream with no
quantum, no bus timer and posting off, stamped with the machine's
current time, so a native access is checked, recorded and routed by R0
like any other
(`design-frontend.md` §7.2; `design-partitions.md` §7.9).

```c
typedef struct cm2_machine cm2_machine_t;	/* opaque */

/*
 * The FEBI EEPROM's initial contents and their SHA-256, as the bounded
 * input loader read and hashed them (design-febi.md 5.5). Declared in
 * the FEBI's public header.
 */
typedef struct cm2_febi_eeprom_image {
	uint8_t			bytes[2048];
	cm2_sha256_digest_t	digest;
} cm2_febi_eeprom_image_t;

typedef struct cm2_machine_params {
	cm2_budget_limits_t		 limits;	/* budget limits */
	cm2_fastpath_set_t		 fastpaths;	/* those that may run */
	const cm2_febi_eeprom_image_t	*febi_eeprom;	/* NULL: empty log */
	uint32_t			 cost_model;	/* 0: the newest */
	bool				 strict;	/* strict switch (D7) */
} cm2_machine_params_t;

/* How a call that ran the machine ended. */
typedef enum cm2_machine_run {
	CM2_MACHINE_REACHED,	/* the time or slot count it was asked for */
	CM2_MACHINE_STOPPED,	/* a modeled stop: cm2_machine_stop() */
	CM2_MACHINE_HALTED	/* step only: no core runs */
} cm2_machine_run_t;

/* The reply to one register access of a FEBI unit. */
typedef struct cm2_machine_reply {
	uint64_t		completion_ns;
	uint32_t		value;		/* the word a read returns */
	uint8_t			bus;		/* FE_OK, FE_BERR, FE_TIMEOUT */
	cm2_machine_run_t	run;		/* STOPPED when the run ended */
} cm2_machine_reply_t;

/* What the known-contents table says about a control store (6.11). */
typedef struct cm2_seq_identity {
	cm2_sha256_digest_t	 digest;	/* cm2_microword_sha256() */
	const char		*image;		/* asset table name, or NULL */
	cm2_layout_t		 layout;	/* with image */
	uint16_t		 dispatch;	/* where 13 jumps, 14 to 18 */
} cm2_seq_identity_t;

/*
 * The subsystem whose enumeration names a modeled stop, the top byte of
 * its code (design D26). The values are persistent.
 */
typedef enum cm2_stop_source {
	CM2_STOP_SEQUENCER = 0x01,	/* cm2_seq_stop_reason_t (section 9) */
	CM2_STOP_ARRAY = 0x02,		/* design-array.md 9.2 */
	CM2_STOP_FEBI = 0x03,		/* FEBI, Nexus: design-febi.md 10.4 */
	CM2_STOP_FRONTEND = 0xfe	/* the funnel's (design-frontend.md) */
} cm2_stop_source_t;

/* A stop code: the source in bits 31:24, its reason in bits 23:0. */
#define CM2_STOP_CODE(source, reason)					\
	(((uint32_t)(source) << 24) | ((uint32_t)(reason) & 0xffffffu))

/* The reason, under any source, of a failure: no list assigns it. */
#define CM2_STOP_FAILED		0xffffffu

/* The run's modeled stop, whichever subsystem raised it. */
typedef struct cm2_machine_stop {
	cm2_stop_source_t	source;
	uint32_t		reason;		/* the source's enumeration */
	uint64_t		cycle;		/* the array cycle */
	uint64_t		time_ns;	/* the stamp first showing it */
	cm2_error_t		explanation;	/* status and one line */
} cm2_machine_stop_t;

/* The stop's code, derived from its source and reason (design D26). */
static inline uint32_t
cm2_machine_stop_code(const cm2_machine_stop_t *stop)
{
	return (CM2_STOP_CODE(stop->source, stop->reason));
}

/* The inputs a machine was built with, besides its configuration. */
typedef struct cm2_machine_identity {
	cm2_sha256_digest_t	febi_eeprom_digest;	/* initial contents */
	uint32_t		cost_model;		/* version in use */
} cm2_machine_identity_t;

/* One entry of the machine's warning log (section 6.11). */
#define CM2_MACHINE_WARNINGS_MAX	64	/* entries kept */
#define CM2_MACHINE_WARNING_TEXT	160	/* one line, NUL included */

typedef struct cm2_machine_warning {
	uint64_t		cycle;		/* the slot's issue cycle */
	cm2_sha256_digest_t	digest;		/* the store's or file's */
	uint32_t		core;
	char			text[CM2_MACHINE_WARNING_TEXT];
} cm2_machine_warning_t;

cm2_status_t	cm2_machine_create(const cm2_config_t *config,
		    const cm2_machine_params_t *params,
		    cm2_machine_t **machinep, cm2_error_t *error);
void		cm2_machine_destroy(cm2_machine_t *machine);

/* A 32-bit access at a byte offset in a FEBI unit's window. */
cm2_status_t	cm2_machine_read(cm2_machine_t *m, uint32_t unit,
		    uint32_t offset, cm2_machine_reply_t *reply,
		    cm2_error_t *error);
cm2_status_t	cm2_machine_write(cm2_machine_t *m, uint32_t unit,
		    uint32_t offset, uint32_t value,
		    cm2_machine_reply_t *reply, cm2_error_t *error);

/* Push a macroinstruction: the named routine's dispatch code, then args. */
cm2_status_t	cm2_machine_issue(cm2_machine_t *m, uint32_t unit,
		    const cm2_symbols_t *symbols, const char *name,
		    const uint32_t *args, size_t nargs, size_t *pushed,
		    bool *dropped, cm2_machine_reply_t *reply,
		    cm2_error_t *error);

/* Advance modeled time by ns, or run up to slots slots. */
cm2_status_t	cm2_machine_run(cm2_machine_t *m, uint64_t ns,
		    cm2_machine_run_t *run, cm2_error_t *error);
cm2_status_t	cm2_machine_step(cm2_machine_t *m, uint64_t slots,
		    uint64_t *ran, cm2_machine_run_t *run, cm2_error_t *error);

/* Inspection: records nothing and changes no result. */
uint64_t	cm2_machine_now_ns(const cm2_machine_t *m);
cm2_status_t	cm2_machine_seq_read(const cm2_machine_t *m, uint32_t core,
		    const char *name, uint32_t index, uint64_t *value,
		    cm2_error_t *error);
void		cm2_machine_identity(const cm2_machine_t *m,
		    cm2_machine_identity_t *identity);
cm2_status_t	cm2_machine_store_identity(cm2_machine_t *m, uint32_t core,
		    cm2_seq_identity_t *identity, cm2_error_t *error);
uint64_t	cm2_machine_warning_count(const cm2_machine_t *m);
cm2_status_t	cm2_machine_warning(const cm2_machine_t *m, uint64_t i,
		    cm2_machine_warning_t *warning, cm2_error_t *error);
cm2_status_t	cm2_machine_stop(const cm2_machine_t *m,
		    cm2_machine_stop_t *stop, cm2_error_t *error);
```

The contracts:

- **`cm2_machine_create`** validates the configuration's cross-field
  rules again, builds the array, the FEBI and Nexus, the sequencers and
  the cost model, charges them to a budget with `limits`, and begins the
  native stream at time 0. A NULL `febi_eeprom` selects the empty log,
  the inference `febi-eeprom-empty-log` (`design-febi.md` §5.5); a
  non-NULL one is copied, after creation checks that `digest` is the
  SHA-256 of `bytes`. It fails with `CM2_ERR_UNSUPPORTED`, naming the
  value, for a configuration the build does not support, with
  `CM2_ERR_INVALID` for an EEPROM image whose digest does not match its
  bytes, and with `CM2_ERR_BUDGET` or `CM2_ERR_NOMEM`. On failure
  `*machinep` is NULL and nothing is left allocated.
- **`cm2_machine_read`** and **`cm2_machine_write`** build one access
  for `unit` and call `fe_access()` at the machine's current time. A
  bus error or a FEBI timeout is a reply, not a failure. When the run
  has ended, by a modeled stop in this call or an earlier one, the call
  returns `CM2_OK` with `run` set to `CM2_MACHINE_STOPPED`, and performs
  nothing. A unit at or above the configured count of FEBI units, or an
  offset outside the unit's window or not a multiple of 4, fails with
  `CM2_ERR_INVALID` before any access; the window's layout is
  `design-febi.md` §5.1's. The machine's current time becomes the
  reply's completion. A fresh machine's CSR is zero, so its HBUS is
  disabled (`design-febi.md` §10.1): a caller that does not boot writes
  the CSR first, as step 2 of `cm2_machine_boot()` does (section 7.4).
- **`cm2_machine_issue`** pushes one macroinstruction into `unit`'s
  input FIFO:
  - *The words.* It finds `name` with `cm2_symbols_find()` and takes its
    dispatch code, so the pairing of names and codes comes from the
    user's symbol file at run time and none is compiled into cm2. It
    pushes the code in bits 31:20 with `args[0]` in bits 19:0, then
    `args[1]` to `args[nargs - 1]` as whole words, each through
    `cm2_machine_write()` to `unit` at the input FIFO's offset
    (companion §4.4, §7). The words the routine expects are the
    caller's to know, from the routine's host stub in the front-end
    software's `*-entrypoints.lisp` files (manual §12.1, appendix E).
  - *Refusals.* It fails with `CM2_ERR_INVALID`, pushing nothing, for a
    name the file lacks, a routine without a dispatch code, `nargs` of 0
    or `args[0]` above 20 bits.
  - *Where it ends.* It pushes the words in order and ends at the first
    word not delivered: a push whose reply is not `FE_OK`, one that
    finds the run ended, or one the FEBI acknowledged with `FE_OK`
    without delivering the word. It then returns `CM2_OK` with `*reply`
    describing that push, `*pushed` counting the words delivered before
    it, and `*dropped` true when that push was acknowledged and its word
    lost. On success `*pushed` is `nargs` and `*dropped` false. A caller
    is therefore never told that a lost word was delivered, and knows
    how much of the instruction the FIFO holds.
  - *What delivered means.* A word is delivered exactly when the
    guaranteed input capacity that `cm2_seq_host_lines()` gives the
    unit's host is lower after its write than before: only a host push
    lowers it, an accepted push completes at its stamp with no slot
    between, and slots only raise it. The comparison names no reason and
    rests on no reading, so it holds for every way a word is lost: a
    full input FIFO, whose push the FEBI acknowledges and whose chips
    ignore the word (`febi-ififo-full`), and an HBUS expiry answered
    with `FE_OK` because CSR bit 16 is clear (`design-febi.md` §6.3).
  - *Strict mode.* A push to a full FIFO stops the run before the FEBI
    acknowledges it (`febi-ififo-full`), so the call ends with the run
    stopped and `*dropped` false.
- **`cm2_machine_run`** delivers a yield at the current time plus `ns`
  through `fe_yield()`, which advances the machine to that stamp; the
  current time becomes the stamp. It fails with `CM2_ERR_INVALID`,
  running nothing, when the stamp would pass `CM2_TIME_MAX_NS` less the
  FEBI's reach: the native stream has no bus timeout, so that is the
  latest stamp at which the funnel admits an access
  (`design-frontend.md` §6.5), and the caller learns that its argument
  was wrong rather than meeting the funnel's protocol error at its next
  read or write.
- **`cm2_machine_step`** runs up to `slots` slots, one yield through
  `fe_yield()` per slot, each at `cm2_time_ns_after()` of the next
  slot's start, whose advance runs that slot and no other (section
  6.12). Every slot therefore runs inside a request the funnel has
  charged to the trace allowance and recorded, so replaying the yields
  runs the same slots, and a run that ends at a step ends with one code
  in the recording's END and in the machine stop record (design D26),
  also when the allowance runs out at the yield itself. It stops early
  at a modeled stop or when no core runs, and `*ran` is the number of
  slots that ran, stepped or skipped: an advance whose cut admits one
  slot skips it when a summary of a one-slot period lives at its head
  (section 6.9), and that slot counts as one. The current time becomes
  the last yield's stamp. A step whose next slot would start past the
  latest stamp `cm2_machine_run` allows fails with `CM2_ERR_INVALID`
  before that slot. A stamp after a slot's start is always within its
  first tick, since a tick lasts more than a nanosecond at every
  supported clock (`design-timing.md` §5.1), so no step runs a slot
  more than asked.
- **`cm2_machine_seq_read`** reads one register of section 5.1 by its
  member name, `index` selecting an array element, through the
  generated `seq_core_fields[]` (section 7.1), plus the
  pseudo-registers `micro-address`, `ififo-count`, `ofifo-count`,
  `run-state`, `ififo-words` and `ofifo-words`. `run-state` is derived,
  never stored: reset while UCSR0's RESET is set, otherwise held while a
  breakpoint holds the core, otherwise running while RUN is set, and
  otherwise halted (`cm2_seq_run_state_t`); `cm2-emu boot -u` reports
  it. `ififo-words` and `ofifo-words` are counted by cm2, not machine
  state (design D37): the words the core's committed slots popped from
  the input FIFO's holding register and pushed into the output chips
  (section 6.1, phase 4), whatever the host wrote. A core the machine
  lacks, an unknown name or an index out of range fails with
  `CM2_ERR_INVALID`. It reads sequencer state and the observed record
  only, and drains nothing.
- **`cm2_machine_identity`** reports the initial EEPROM digest, the
  empty log's included, and the cost-model version; it cannot fail.
- **`cm2_machine_store_identity`** hashes the core's store and looks it
  up (section 6.11), changing nothing, the store's dirty flag
  included; `image` is NULL for contents outside the table. It fails
  with `CM2_ERR_INVALID` for a core the machine lacks and otherwise
  only with `CM2_ERR_NOMEM`.
- **`cm2_machine_seq_macros`**, **`cm2_machine_store_identified`** and
  **`cm2_machine_store_word`** serve the front panel's glimpses without
  hashing, draining or recording: a core's count of macroinstructions
  and its newest codes since its store's last identification (sections
  6.4, 6.11), that identification, and one raw word of its store. All
  three are total: a core the machine lacks gives a zero answer, and the
  word's address is a `uint16_t`, so every address names one of the
  store's 65,536 words. The glimpse passes bits 15:0 of the
  micro-address, since the bank bits select no word. Their contracts are
  `design-panel-page.md` §7.3's.
- **`cm2_machine_warning_count`** and **`cm2_machine_warning`** read the
  warning log. The log keeps the first `CM2_MACHINE_WARNINGS_MAX`
  entries and counts the rest, so a guest that loads store after store
  cannot grow it; the count includes the entries not kept, and asking
  for an index at or above the number kept fails with `CM2_ERR_INVALID`.
  An entry's text names the core, the digest in hexadecimal and, for a
  contradiction, both layouts, and nothing else from the guest. The log
  is a diagnostic of the run, not machine state: snapshots do not carry
  it.
- **`cm2_machine_stop`** fills `*stop` with the run's machine stop
  record (section 9; design D26), whichever subsystem raised the stop,
  the funnel included, or a failure with `CM2_STOP_FAILED`; it fails
  with `CM2_ERR_INVALID` when the run has not ended in either. The
  funnel's end decides the code: when the funnel ended the run on a stop
  of its own at the request that met the record's stop, such as a
  recording that could not be written, the call reports the funnel's
  stop, so its code is always END's.

**Machines for other streams.** The full-system session, replay and the
posting pair of section 11.4 begin streams of their own, so they build
their machine through one private entry of `src/core/machine_impl.h`,
which `cm2_machine_create()` itself calls before it begins the native
stream:

```c
/*
 * Build a machine as cm2_machine_create() does, but begin no stream.
 * *funnel is the machine's funnel, which the machine owns and frees;
 * the caller starts any recording on it and then calls fe_begin().
 */
cm2_status_t	machine_create_unbegun(const cm2_config_t *config,
		    const cm2_machine_params_t *params,
		    cm2_machine_t **machine, fe_funnel_t **funnel,
		    cm2_error_t *error);
```

It fails as `cm2_machine_create()` does. A machine built this way is
driven only through its funnel: the native API's register, run and step
calls refuse it with `CM2_ERR_INVALID`, since their stream is the
native one, which it lacks; its inspection calls and `cm2_machine_stop()`
work as on any machine. So no stream can carry accesses of two
producers, and the native API posts nothing: posting is reachable only
through a stream whose producer began it with posting on
(`design-frontend.md` §5.1, §6.5).

The observers of `design-panel.md` do not use this API: they hold an
inspection handle (`design-panel.md` §7.2). Snapshots and trace sinks
are reached through `design-snapshot.md`'s calls and
`cm2_array_trace_attach()`, beside the machine trace of section 9.

### 7.4 `cm2-emu boot`, the native loader

```text
cm2-emu boot [-FI] [-D address] [-u ns] (-c config | -s key=value ...)
        image
```

Builds the configured machine, downloads the control-store image into
every core through FEBI unit 0's registers as `coldboot-paris` does,
starts the sequencers as the loader starts them, and reports what it
loaded.

- **`-D address`:** before the start, rewrite address 13 to jump to
  `address`, 14 to 18, as the loader's choice of dispatch cycle does
  (companion §6).
- **`-F`:** run with no fast paths, as `cm2-assets -F` does.
- **`-I`:** the strict switch (design D7): refuse an image that would
  draw an identity warning, and create the machine with `strict`, so
  every exercised inference stops, the boot's own among them (below), as
  `cm2-dis -I` refuses and `cm2-nano -I` stops.
- **`-c config`:** the cm2 configuration (design §9.4).
- **`-s key=value`:** one setting of the cm2 configuration, in place of
  `-c`, once per key; the settings give the same configuration as a file
  with those lines (`design-frontend.md` §5.7).
- **`-u ns`:** after the start, run `ns` nanoseconds of modeled time,
  then report each core's micro-address and run state. `-T` names a
  trace file in `cm2-nano`, and a letter keeps one meaning across the
  tools (`docs/style.md`).

The command is a thin wrapper over `cm2_machine_boot()` in
`src/core/boot.c`, on a machine created with the strict switch exactly
when `-I` is given; tests call the function too:

```c
typedef struct cm2_boot_options {
	const char	*image_path;	/* the .cs file */
	uint16_t	 dispatch;	/* 14 to 18; 0: the image's own */
} cm2_boot_options_t;

/*
 * Set up, download and start (section 7.4); *identity describes the
 * store, and is zeroed when a strict stop ends the boot.
 */
cm2_status_t	cm2_machine_boot(cm2_machine_t *m,
		    const cm2_boot_options_t *options,
		    cm2_seq_identity_t *identity, cm2_error_t *error);
```

`m` is a machine fresh from `cm2_machine_create()`: it has run no slot
and taken no access. `cm2_machine_boot()` performs these steps, its
register writes through `cm2_machine_write()` on unit 0, and stops at
the first that fails:

1. **Identify the image.** `cm2_input_load()` with the role
   `CM2_INPUT_CONTROL_STORE_IMAGE`, and `cm2_input_check_config()`. An
   unknown file, with the text of `cm2_input_unknown_warning()`, or a
   known one that contradicts the configuration, with the text of
   `cm2_input_check_config()`'s `CM2_ERR_MISMATCH`, draws a warning, an
   entry of the machine's warning log naming the file's hash and the
   contradiction, and the boot goes on; a machine created with `strict`
   refuses it with `CM2_ERR_UNKNOWN_INPUT` or `CM2_ERR_MISMATCH` (design
   §1.3). Then `cm2_cs_image_parse()`, whose structural errors fail the
   call either way, and the layout from `cm2_layout_for_fpu()` of the
   configured FPU (`design-microword.md` §6.8, §7.6).
2. **Set up the board.** The CSR written with the set-up word 0x001A00B2,
   which the SunOS driver writes after every reset of the board: HBUS
   enable, check parity, asynchronous HBUS and the master interrupt
   enable, time-limit code 2 and interrupt level 3, with every
   condition's enable clear (`design-febi.md` §5.2). A fresh machine's
   CSR is zero, so its HBUS is disabled, and without this write no access
   below would reach the Nexus or a sequencer (`design-febi.md` §10.1).
   The write records nothing (`design-febi.md` §5.2).
3. **Route.** R0 written with 0, the value CM:Power-Up writes (research
   survey §16.2, finding 19): every write port names host 0 with its
   disable bit clear, so host 0's write group holds every core and each
   write below reaches all of them (`design-partitions.md` §6.1). On a
   fresh machine R0 already holds that routing (`design-febi.md` §10.1),
   and the write leaves the route as it is.
4. **Halt.** UCSR0 0x1CE, 0x1CF, 0x1CE, then 0x1C8: the reset pulse
   with RESET ERROR, DIAGNOSTIC MODE and the three masks, then the
   halted state the loader downloads in (manual §10.3).
5. **Register 2.** For each core x in turn, R0 written so that write
   port x names host 0 with its disable bit clear and every other write
   port has its disable bit set, which leaves core x alone in host 0's
   write group (`design-febi.md` §8.2); then UCSR0 0x21C8, register mode
   1 with the halted state, core x's configuration value through UCCSA,
   and UCSR0 0x1C8 again (manual §10.3). After the last core, R0 is
   written with 0 again. Core x's value holds sequencer ID x and the
   codes manual §10.3 gives for the configured machine size, processors
   per sequencer and memory per processor; the loader builds it from the
   same values and writes it one sequencer at a time, through
   `_CMI_do_for_each_ucc_writing` (manual §10.3; `design-partitions.md`
   §6.12). The loader writes the 1-Mbit code here, which cold boot's
   probe replaces (manual §10.3, §16.4); `cm2_machine_boot()` runs no
   probe, so it writes the configured memory's code, the value a
   correctly configured machine holds after cold boot. Every R0 write
   here splits or rejoins cores whose FIFOs the reset emptied, so none
   meets `gang-skew`.
6. **Download.** For each address from 0 to 65,535: the address to
   UCCSA, then the four words of the layout's microword to UCCSD in file
   order, four zero words for an unused address (companion §6). With
   `dispatch` set, address 13's word 1 is replaced by the target and the
   parity bit corrected, as the loader does, by
   `seq_known_select_dispatch()` (section 6.11). Each write reaches
   every core, so one download fills every store.
7. **Start.** UCSR0 0x1CE, 0x1CF, 0x1CE, then 0x1C1: the reset pulse
   and RUN with the three masks set, the loader's start
   (manual §10.3). Every core starts in the same slot.
8. **Identify the stores.** `cm2_machine_store_identity()` for every
   core; `*identity` is core 0's. A core whose digest differs from core
   0's fails the call with `CM2_ERR_INTERNAL`, since every write of the
   download reached every core.

A FEBI reply other than `FE_OK` at any step fails the call with
`CM2_ERR_INTERNAL` naming the step, register and reply: once step 2 has
enabled the HBUS, the download's registers acknowledge on every
configuration the machine accepts, so another reply is a bug in cm2, not
a modeled condition. Without the strict switch no step can stop either,
and a run that ended at a step fails the call the same way. With it, a
step stops at its first access that rests on an inference the record
lacks, before that access changes anything (design D7): no later than
step 4's reset pulse, which rests on `seq-reset-effects`, as steps 5 and
6 rest on `seq-registers-2-3` and `seq-uccsd-word-order` (section 6.13).
The call then returns `CM2_OK` with `*identity` zeroed and the run
stopped, which `cm2_machine_stop()` reports. The start runs no slot: the
reset word, and with it the identity check of section 6.11 and its
warning, come with the first advance after the call, `-u` or the
caller's next access.

`cm2-emu boot` prints, on standard output, the store's digest and, for a
known store, the image's name, the layout and the dispatch target; with
`-u`, then each core's micro-address and run state and, after a stop,
the stop record. A boot that a strict stop ends prints the stop record
instead. The entries of the machine's warning log, the loader's
among them, go to standard error, one line each, prefixed
`cm2-emu: warning:`, after the program's name as Unix tools do. Its
exit status is 0 when the image loaded and no modeled stop ended the
run, and 1 otherwise; a warning does not change it. Other diagnostics
go to standard error through `warn(3)`.

### 7.5 Interaction with other subsystems

Each entry gives what the subsystem uses from this design, then what it
owes this design:

- **`design-microword.md`.** *Uses:* the datapath view filled once per
  core per slot; `seq_store_write()` as the one caller of
  `microword_decode()` for the store; faults acted on at execution.
  *Owes:* `microword_form()`; the field table's `seq_marks`, `new_page`
  and `io_select` members and its declarations of the view members each
  formation hook reads, which generate each hook's input and
  `microword_reads()` (`design-microword.md` §5.2, §6.5); the image and
  symbol parsers; `cm2_microword_sha256()`.
- **`design-array.md`.** *Uses:* one bundle per slot through
  `cm2_array_issue()`, with the clocked mask; samples through
  `cm2_array_observe()` and `cm2_array_sample()`; error inspections
  through `cm2_array_read()`; idle periods through `cm2_array_repeat()`;
  the audit of a logged period and the quiet repeat of its copies
  through `cm2_array_audit_begin()`, `cm2_array_audit_refusal()`,
  `cm2_array_audit_end()`, `cm2_array_quiet_valid()`,
  `cm2_array_quiet_row_matches()` and `cm2_array_quiet_repeat()`; the
  idle test of a word's own record under
  diagnostic mode through `cm2_array_record_idle()`. *Owes:* the twenty
  MADDR lines decoded by the board wiring; the `idle` mark; the periodic
  repeat; the audit, which sees every change of array state but its
  counters, the token that names a quiet window, and the quiet repeat
  with its row match, defined as equal to issuing the copies
  (`design-array.md` §6.17, I18); per-section
  counts of clocked bundles that index each section's sense pipeline;
  `cm2_array_record_inference()` (`design-array.md` §7.1).
- **`design-timing.md`.** *Uses:* timing records with NEW PAGE, one call
  of the slot function per slot with the clocked mask; the
  pending-record precondition of the period advance;
  `page-mode-same-word` marked where NEW PAGE is decided. *Owes:* the
  slot function; the period advance; halted time; the events the
  performance monitor counts; the conversions, `cm2_time_ns_after()`
  among them; the pending records as the one copy of the timing codes;
  `cm2_timing_reset_pending()` with a section mask, and
  `cm2_timing_reset_word_pending()`, the one test of a section's pending
  record against the reset word's.
- **`design-febi.md`.** *Uses:* the functions of section 7.2, through
  `seq_port.h` and its table of operations; the lines, each value with
  its provenance; next change. *Owes:* operations sampled, prepared and
  committed between slots only, each naming its host; the route of
  committed R0, the in-step check before every R0 write and
  `cm2_seq_route_changed()` after every R0 commit; the wait loop, one
  candidate and so one slot at a time; sampling right after each slot
  and commit whose lines changed; recording the provenance it uses
  through `cm2_array_record_inference()`, with the strict check before
  the action; parity resolved before a register write; the sequencer's
  stop code for a sequencer stop it raises (design D26).
- **`design-frontend.md`.** *Uses:* `machine_advance()` under the access
  cut, as the funnel's one advance; `machine_create_unbegun()` for
  streams other than the native one; the machine stop record's code as
  its stop code (design D26). *Owes:* the funnel, `fe_access()` and
  `fe_yield()`, for the native API's register calls of every unit, runs
  and steps, `fe_yield()` included on the native stream, which has no
  quantum and posting off; its own stops under the source 0xfe.
- **`design-partitions.md`.** *Uses:* the per-core state and the
  per-section arrays; the one prepare and commit, which act on a group;
  the exported FIFO lines and their list. *Owes:* the route and how it
  resolves a host's group; the lines the Nexus combines over a group and
  `seq_group_error()`; the clocked mask; the gang's FIFO invariant and
  `gang-skew`; the timing of a shared slot.
- **`design-panel.md`.** *Uses:* idle skipping of the display's wait
  (section 6.9) and active skipping of its scans, which ends before
  every strobe and changes no run state (section 6.17); no array view
  kept across a return to the route's loop (section 6.14). *Owes:*
  nothing: the lights read the array.
- **`design-snapshot.md`.** *Uses:* the canonical state of section 5.9,
  whose saved form `seq_save()` writes (section 7.1), with its bound and
  layout text (`seq_saved_max_bytes()`, `seq_saved_layout()`); restore,
  on a fresh machine and after the timing state's, the array's and the
  machine row's, whose inference record the halt samples record into,
  through `seq_restore_state()`, which parses and checks
  the form, checks the relations beyond the registers, ends the
  restore's batch and takes the halt samples of the cores restored not
  running; `seq_failure()`, which save checks. *Owes:* the framing of
  the saved form; the in-step check after the route is derived; the
  machine destroyed after a refused restore; snapshots taken with no
  bundle queued (design D13).
- **`design-sprint-fpu.md`.** *Uses:* the error inspections that its
  bundles' `may_raise_error` marks call for, and the error samples of
  the lines they assert. *Owes:* narrowing `may_raise_error` with
  SPRINT's reporting enable, if it chooses (section 6.14).
- **`design-framebuffer.md`.** *Uses:* the I/O select register's bits
  9:0 after the word's own load, as the view member `io_select`, with
  `CM2_PROVENANCE_IO_SELECT` among the load bits of a word that loads it
  (section 6.2); the I/O ready line read 1 by conditions 4 and 11 and
  UCSR0 bit 15, with `seq_marks` bit 29 and the host provenance bit
  `IO_READY` (sections 5.4, 6.4, 6.13). *Owes:* the registry entries
  `io-ready-always` and `io-select-same-word`; a register read's word
  through the array's read-data pipeline, two of the section's bundles
  after the READ-REG, as a READ's (`design-framebuffer.md` §6.3).

### 7.6 Configuration, fast paths and tools

**Configuration.** No configuration key is added. The sequencer reads
`sequencers` (the number of cores: 1, 2 or 4, with the processor counts
design §9.4 pairs them with), `microcontroller` (the scratch RAM's
16,384 words), `memory-bits` (`cm2-emu boot`'s register-2 code) and `fpu`
(the layout). A count of cores the build does not support is refused
at creation (section 7.1). `memory-bits` 262,144 is accepted: the MADDR
lines make its probe answer as the hardware's (section 6.7). The FEBI
EEPROM image is a parameter of machine creation, not a key: it is an
input file identified by its hash, like the control-store image, not a
property of the machine the configuration names (`design-febi.md`
§5.5).

**Fast paths.** Three are registered in `include/cm2/fastpath.h`, each with
the reference it must equal:

- **`seq-run-ahead`.** *Reference:* lockstep, the array drained after
  every issue. *Equality checked by:* the run-ahead pair (section
  11.4).
- **`seq-idle-skip`.** *Reference:* stepping every slot. *Equality
  checked by:* the idle-skipping pair (section 11.4).
- **`seq-active-skip`.** *Reference:* stepping every slot. *Equality
  checked by:* the active-skipping pair (section 11.4). Its array half,
  `array-quiet-repeat`, is `design-array.md`'s, and the pair runs with
  it on and off.

`microword-predecode` is `design-microword.md`'s and covers the decoded
store (invariant S1). If the interpreter gains the fast form of the
delta that section 5.5 allows, writing only the members a word touches,
it is a fourth fast path, `seq-touched-delta`, whose reference is the
whole-core copy, toggled by the harness like every other.

**Tools.** `cm2-assets [-FI] -K image` prints the five digests per
layout of section 6.11, for a maintainer to commit to
`src/seq/seq_known.c`. It takes exactly one image and none of `-c`,
`-l` and `-t`; any other use prints the usage and exits 1. The image is
identified as every input file is (design §1.3): a known file of
another kind is refused, and an unknown one draws the warning `not a
known input file` and is used, or refused under `-I`. A file that is
not a control-store image is then refused by the image parser
(`design-microword.md` §6.6). The output is five lines per layout, the
primary layout first and the addresses in order:

```text
output    = 5primary 5alternate    ; addresses 14 to 18 in order
primary   = "primary" SP address SP digest [ marker ] LF
alternate = "alternate" SP address SP digest [ marker ] LF
address   = "14" / "15" / "16" / "17" / "18"   ; the dispatch cycle
digest    = 64( DIGIT / %x61-66 )              ; SHA-256, lowercase hex
marker    = 2SP "(as written)"                 ; at most one per layout
```

Each line's digest is that of the layout's 65,536 words with address 13
rewritten to jump to the line's address. `(as written)` marks the line
whose rewrite gives the word the layout holds at address 13, so its
digest is the layout's own, the one `cm2-dis -H` prints. A layout whose
address 13 is none of the five rewrites has no marked line: after its
five lines, a warning names the layout and the SHA-256 of the layout as
written, and the run exits 1, since the table could not identify the
store `cm2-emu boot` writes from that image. `-F` hashes with the reference
code alone and prints the same digests; a failed write of standard
output exits 1. `cm2-dis` decodes words (`design-microword.md` §7.7);
the machine trace of section 9 names each slot's address.

## 8. Compatibility and migration

The sequencer keeps no persistent format of its own. A machine with a
sequencer persists only through snapshots and recordings, whose formats
are `design-snapshot.md`'s and `design-frontend.md`'s, and
a result recorded under one cost-model version is refused under another
(`design-timing.md` §6.11). One set of the sequencer's numbers is
persistent: a recording's END record carries the stop code
(`design-frontend.md` §5.3), whose low 24 bits are a
`cm2_seq_stop_reason_t` value when the sequencer stopped the run
(design D26). Those values are therefore append-only: a value is never
renumbered or reused, so a recording made by an earlier build names the
same stop in a later one. Array test programs and traces name the
bundle's members as the field table declares them (`design-microword.md`
§5.2), so a program that names a member the table lacks fails to parse
rather than meaning something else.

The design rests on interfaces that their owners specify:

- the field table's `seq_marks`, `new_page` and `io_select` members, its
  read-set attributes, the hook inputs generated from its lines, and the
  generated comparisons of section and timing records
  (`design-microword.md` §5.2, §5.5, §5.6, §6.5);
- the array's MADDR lines decoded by the board wiring, the `idle` mark,
  the periodic repeat, the audit and its token, the row match and the quiet
  repeat, the per-section counts of clocked bundles that index each
  sense pipeline, the clocked mask and `cm2_array_record_inference()`
  (`design-array.md` §5.5, §6.15, §6.17, §7.1; `design-partitions.md`
  §5.5, §6.11);
- the cost model's `cm2_time_ns_after()`, the clocked mask of the slot
  function and the period advance, and `cm2_timing_reset_pending()`
  (`design-timing.md` §7.2);
- the configuration's `memory-bits`, which accepts every size of design
  §9.4, and `sequencers` (design §9.4);
- the budget's microcycle limit, `CM2_RESOURCE_MICROCYCLES`, which every
  slot draws from (design §2.4; section 6.12);
- the fast-path registry's `seq-run-ahead`, `seq-idle-skip` and
  `seq-active-skip` (section 7.6) and the inference registry's entries
  of section 16.2.

Each is a generated type, a declared signature or a check at creation,
so a consumer that disagrees with one fails to build or refuses the
machine, and never runs differently.

No version detection is needed beyond what exists: the generated types
are checked at build time, snapshots carry `design-snapshot.md`'s layout
digest, which covers the sequencer's saved form (decision D28), and the
known-contents table changes only with the asset table, whose digests
it is computed from.

## 9. Failure handling, diagnostics and debuggability

Each failure is given with its kind, what detects it, the state it
leaves and what the user sees:

- **A configuration the build does not support.** Invalid
  configuration, detected by `cm2_machine_create()` and `seq_create()`;
  no machine. `CM2_ERR_UNSUPPORTED` naming the key and its value.
- **The host-memory budget cannot hold the stores.** Resource
  exhaustion, detected by `seq_create()`; nothing allocated or charged.
  `CM2_ERR_BUDGET` naming the resource, the need and the limit.
- **An allocation fails.** Resource exhaustion, detected by
  `seq_create()`; nothing allocated or charged. `CM2_ERR_NOMEM`.
- **A malformed image.** Invalid input, detected by `cm2_input_load()`
  and `cm2_cs_image_parse()`; the machine unchanged.
  `CM2_ERR_INVALID` naming the file and the part; `cm2-emu boot` exits 1.
- **An image outside the known table, or built for another machine.**
  Input outside the table, detected by `cm2_input_load()` and
  `cm2_input_check_config()`; loaded. A warning naming the file, its
  hash and the contradiction; under the strict switch
  `CM2_ERR_UNKNOWN_INPUT` or `CM2_ERR_MISMATCH`, and nothing loaded.
- **A store outside the known table, or in a layout the configured FPUs
  contradict.** Guest action or input, detected by the first slot after
  a store write (section 6.11); running. A warning-log entry naming the
  core and the digest; under the strict switch the stop
  `unknown-control-store`, before that slot.
- **An EEPROM image whose digest is not that of its bytes.** Bug in the
  caller, detected by `cm2_machine_create()`; no machine.
  `CM2_ERR_INVALID`.
- **A word or host operation with no source.** Guest action, detected
  by `seq_compute()`'s decision pass or `cm2_seq_prepare()`; stopped at
  the slot's start, before any sample, or before the access commits.
  The modeled stop of section 6.15 and its record, such as `nvm-access`
  for a write of register 3.
- **A gang out of step.** Guest action, detected by phase 2 of a slot or
  by `cm2_seq_route_in_step()` before an R0 write commits; stopped at
  the slot's start, or with R0 unchanged. The stop `gang-skew`, naming
  the cycle or the R0 write and its host, the group, the two cores, the
  first line that differs and each core's value
  (`design-partitions.md` §9).
- **Guest misbehavior the sources define.** Guest action, detected by
  the interpreter; running. A machine condition: a status-register-1
  bit, a trap, a FEBI wait or timeout.
- **A word both undefined and of even parity.** Guest action, detected
  by `seq_compute()`; stopped at the slot. `undefined-microword`: the
  parity error would trap only the next slot, so the word executes and
  stops (the order `design-microword.md` §6.3 recommends).
- **The microcycle limit is reached.** Resource exhaustion, detected by
  the scheduler; stopped at the slot that would exceed it. The stop
  `budget` naming the limit.
- **A strict-mode inference.** Modeled stop, detected by the array
  (marks and samples) or the FEBI (provenance); stopped before the work
  that rests on it. A stop naming the inference.
- **A restored register out of range, or a snapshot with a group out of
  step.** Invalid input, detected by the parse of `seq_restore_state()`
  or by the in-step check after the route is derived; no machine is
  built. `CM2_ERR_INVALID` naming the register and its bound, or the
  group and the line.
- **A sample that changed a slot's verdict:** a sampling core whose
  second computation stops, or leaves other FIFO lines, than its
  decision pass (section 6.1). Internal error, detected by the sampling
  pass; nothing committed, and the machine fails. `CM2_ERR_INTERNAL`
  naming the core, the address and the word.
- **A preparation committed when it must not be:** stale, committed a
  second time, or with the outcome DROPPED, WAIT or NO_TARGET. Internal
  error, detected by `cm2_seq_commit()`; unchanged, and the machine
  fails. `CM2_ERR_INTERNAL` naming the operation.
- **An outcome the operation cannot have:** one that
  `cm2_seq_outcome_allowed()` refuses for the operation. Internal error,
  detected by the FEBI's switch over the outcome (section 7.2); nothing
  committed, and the machine fails. `CM2_ERR_INTERNAL` naming the
  operation and the outcome.
- **A batch broken:** an open while a batch is open, because a commit
  skipped its `seq_commit_end()` or a restore its
  `seq_restore_transition()`; a commit or restore write with no batch open,
  or with another kind or key; a second commit of one core in a batch,
  or a commit of a core outside its expected mask; an end whose kind or
  key is not the open batch's, or that finds an expected core not
  committed. Internal error, detected by `seq_enter()` or the function
  the misuse reaches, which changes no core; the sequencer fails.
  `CM2_ERR_INTERNAL` naming the batches, or the core (sections 6.5,
  7.1). Outside `seq.c` only a restore's misuse can reach these: each
  batch operation commits every expected core once and ends in the same
  call. A write by the register writer or the memory funnel to a core
  that has not entered the open batch, a batch opened outside an entry
  point, and a batch operation that returns from a success with a batch
  open, are bugs in `seq.c`, which stop through `cm2_fatal()`.
- **A call after a failure:** any entry point once the sequencer has
  failed, or one called inside another, as from the slot observer.
  Internal error, detected by `seq_enter()` before anything changes; the
  sequencer stays failed. `CM2_ERR_INTERNAL` naming the first failure;
  snapshot save refuses the same way, and `seq_destroy()` works
  (section 7.1).
- **A relation beyond the registers broken:** a pending output word
  beside output chips holding fewer than 512 words, a core with RESET
  set that differs from its reset image or holds FIFO words, or one
  whose section's pending timing record is not the reset word's (section
  5.9). At a restore's end it is invalid input:
  `seq_restore_transition()` refuses the restore with `CM2_ERR_INVALID`
  naming the core and the relation, the sequencer fails, and the machine
  being built is destroyed. At the end of a slot's, a host operation's
  or a skip's batch it is a bug in cm2, which stops through
  `cm2_fatal()` naming the core and the relation (section 7.1).
- **Samples prepared against another state:** samples whose epoch is not
  the current one. Bug in cm2, detected by `cm2_seq_prepare()`; the
  process stops through `cm2_fatal()`, as for any broken contract.
- **An array drain fails.** Internal error or exhaustion, detected by
  `seq_slot()` or `cm2_seq_commit()`; the sequencer failed (section
  7.1). The array's status. The drains of `cm2_array_audit_begin()` and
  `cm2_array_audit_end()` are among them: `seq_skip_watch()` returns
  their status, and `seq_slot()` returns it after the slot's commit.
- **A period that active skipping cannot apply:** a log that an
  audit refusal ends, a log whose period is not eligible, an audit that
  finds the period not quiet, or a further period whose comparison
  fails. Not a failure: detected by the skipper and the evaluation,
  which change nothing outside the log; the period is stepped. The
  machine trace names the clause or the comparison and its slot
  (below), and an application that applies no period counts toward the
  head's back-off (section 6.17).
- **A summary that no longer applies:** an active summary from another
  advance, after a host commit, or whose window the array no longer
  keeps or no longer finds in the state it left (`cm2_array_quiet_valid()`
  false). Not a failure: detected by `seq_skip_apply()` before anything
  changes; nothing applied, the summary ended, and `result->refused`
  names the check.
- **An audit that saw other bundles than the period's:** a log that
  ends with a period whose audit window has another first cycle or count
  of bundles. Internal error, detected when the log ends; nothing
  applied, and the sequencer fails. `CM2_ERR_INTERNAL` naming the head
  and the two counts. A log that ends at a refusal discards its audit's
  verdict unread, so the check never applies to it.
- **A quiet repeat that changes the array:** with `array-quiet-repeat`
  off, a copy whose execution the audit finds not quiet, or that stops.
  Internal error, detected by `cm2_array_quiet_repeat()` after the cost
  model has advanced; the sequencer fails, as for any skip that fails
  part way (section 6.9). `CM2_ERR_INTERNAL` naming the copy, the
  bundle and the first element that changed. It means the evaluation or
  the row match passed a copy that stepping would not repeat: a bug in
  cm2, which the off switch exists to catch.
- **A broken contract:** a core index, a host of 4 or more, the period
  precondition, an operation out of range. Bug in cm2, detected by
  assertions; the process stops. `cm2_fatal()` with file, line and
  message. No input reaches one: the snapshot parser checks every core
  index it parses before any restore call (section 5.9).

The sequencer starts no subprocess and reads no file, so it has no
external-tool failure; `cm2-emu boot` reads the image through
`cm2_input_load()`, whose failures are listed above.

**The stop record.** Every modeled stop of section 6.15 has one entry of
one list, `CM2_SEQ_STOPS` in `seq_port.h`. The enumeration, the names
and the count are all expanded from it, so a stop without a name, or a
count that misses a stop, cannot be written; a unit test walks the list
and checks each name and message. Each entry's value is written in the
list and is append-only, because recordings carry it (section 8; design
D26).

```c
/*
 * Why the sequencer stopped the machine, as S(name, value, text): one
 * entry per stop a slot can raise, and the retired entries, which no
 * slot raises. Values are never renumbered or reused.
 */
#define CM2_SEQ_STOPS(S)						\
	S(UNDEFINED_MICROWORD,	 0, "undefined-microword")		\
	S(DIAGNOSTICS_REGISTER,	 1, "diagnostics-register")		\
	S(MADDR_CODE_3,		 2, "maddr-code-3")			\
	S(STACK_EMPTY,		 3, "stack-empty")			\
	S(RAM_END_UNDEFINED,	 4, "ram-end-undefined")		\
	S(IO_ABSENT,		 5, "io-absent")	/* retired */	\
	S(COUNTER_CONFLICT,	 6, "counter-conflict")			\
	S(SHIFT_CONFLICT,	 7, "shift-conflict")			\
	S(MONITOR_CONFLICT,	 8, "monitor-conflict")			\
	S(DIAGNOSTIC_MODE,	 9, "diagnostic-mode")			\
	S(REGISTER_MODE_3,	10, "register-mode-3")			\
	S(CONTROL_STORE_BUSY,	11, "control-store-busy")		\
	S(GANG_SKEW,		12, "gang-skew")			\
	S(UNKNOWN_CONTROL_STORE, 13, "unknown-control-store")		\
	S(BUDGET,		14, "budget")				\
	S(OFIFO_OVERRUN,	15, "ofifo-overrun")			\
	S(PUSH_IN_RESET,	16, "push-in-reset")			\
	S(NVM_ACCESS,		17, "nvm-access")

typedef enum cm2_seq_stop_reason {
#define S(name, value, text)	CM2_SEQ_STOP_##name = value,
	CM2_SEQ_STOPS(S)
#undef S
} cm2_seq_stop_reason_t;

/* The number of stops: one per entry of the list. */
enum {
#define S(name, value, text)	+ 1
	CM2_SEQ_STOP_COUNT = 0 CM2_SEQ_STOPS(S)
#undef S
};

/* Every value lies below the count (dense, with the distinct cases). */
#define S(name, value, text)						\
	_Static_assert(value < CM2_SEQ_STOP_COUNT, #name " beyond the count");
CM2_SEQ_STOPS(S)
#undef S

/*
 * The name of the stop whose value is code, such as "stack-empty", or
 * NULL when no stop has that value: for codes read from a recording or
 * a snapshot, which are untrusted.
 */
static inline const char *
cm2_seq_stop_name_lookup(uint32_t code)
{
	switch (code) {
#define S(name, value, text)	case value: return (text);
	CM2_SEQ_STOPS(S)
#undef S
	}
	return (NULL);
}

/* The name of a stop the model raised; any other value is a bug. */
static inline const char *
cm2_seq_stop_name(cm2_seq_stop_reason_t reason)
{
	const char *name = cm2_seq_stop_name_lookup((uint32_t)reason);

	if (name == NULL)
		cm2_fatal("%d is not a sequencer stop", (int)reason);
	return (name);
}

typedef struct cm2_seq_stop {
	cm2_microword_t		word;		/* the raw word, or zero */
	cm2_seq_skew_t		skew;		/* with GANG_SKEW (5.6) */
	uint64_t		cycle;		/* the slot's issue cycle */
	uint32_t		address;	/* the 18-bit micro-address */
	uint32_t		core;		/* the core that stopped */
	int32_t			host;		/* a host operation's, or -1 */
	cm2_seq_stop_reason_t	reason;
} cm2_seq_stop_t;
```

`CM2_SEQ_STOP_COUNT` counts the list's entries. The compiler keeps the
values dense, 0 to the count less one: the lookup's cases refuse two
entries with one value, and a static assertion per entry refuses a value
at or beyond the count. A retired stop, one no slot raises, keeps its
entry, its value and its name, so a code a recording carries keeps its
meaning: `io-absent`, 5, is retired, since the I/O ready line it names
reads 1 on every machine (decision D34). `cm2_seq_stop_name()` is for
values the model raised, and an unknown one is a bug;
`cm2_seq_stop_name_lookup()`
is for codes from outside, such as a recording's END record, and returns
NULL for one no stop has, so a bad code is a diagnostic, never an abort.
The list, the enumeration, both name functions and the record
`cm2_seq_stop_t` are in `seq_port.h`, which `seq_types.h` includes, so
the FEBI names and records a sequencer stop without the sequencer's
implementation.

A stop a slot raises has `host` −1 and the slot's cycle, which the
scheduler fills in: `seq_compute()` leaves `cycle` 0, since a slot's
computation does not see the array. One a host operation raises has the
operation's host and the next cycle to issue. An R0 write's `gang-skew`
is raised by the FEBI, which owns R0, through its own stop path with the
skew `cm2_seq_route_in_step()` returned (`design-partitions.md` §6.12);
a slot's is the sequencer's, with `core` the group's lowest member.
A stop's message is not in the record. Every slot clears its records,
which hold a stop per core, and a message of up to
`CM2_MICROWORD_TEXT_MAX` bytes in each would make clearing them the
slot's largest cost. So the record holds values only, and the message
is written once, when the stop is raised: `seq_stop_raise()` takes the
stop and its message together and keeps the message beside the one
stop record of the run, where
`seq_stop_text()` returns it, and NULL while no stop was raised, so no
reader can reach a message without its stop. A stop the scheduler or a
host operation raises formats its message where it is found. So does a
slot's computation, but only into a text sink its caller supplies: the
helper that finds the stop formats the message from the word as
fetched, and `seq_compute()`, which every slot runs, supplies none, so
a slot that stops formats nothing. The scheduler raises one stop, the
lowest stopping core's, and for it runs that core's pure computation
again on the same inputs through `seq_compute_stop()`, which supplies
the sink; a rerun that does not raise the same stop values is an
internal error, which also checks that the computation is pure. The
message thus has one source, the raise site, and no table maps a
reason to its text. The message is `microword_explain()`'s
explanation for an undefined word and one line otherwise, such as
"sequencer 0 takes the top of an empty stack at 0x00a3c" or "host 0:
READ UCCSD". A message names addresses, codes, line names and register
values; nothing else from the guest reaches it.

**The machine stop record.** A run ends in at most one modeled stop,
and the machine keeps it in one record, `cm2_machine_stop_t` (section
7.3), whatever raised it (design D26):

- *The code.* The record stores the stop's source, the subsystem whose
  enumeration names the stop, and its reason, that enumeration's value.
  Its code, `cm2_machine_stop_code()`, is derived from the two as
  `CM2_STOP_CODE(source, reason)`, so it cannot disagree with them; the
  codes of two sources cannot collide, and each source adds stops to its
  own list without a central one. A sequencer stop has source
  `CM2_STOP_SEQUENCER` and its `cm2_seq_stop_reason_t`, also when the
  FEBI raises it, as for an R0 write's `gang-skew`. An array stop has
  `CM2_STOP_ARRAY` and the value of the array's stop reason, which the
  array's public stop record carries (`design-array.md` §9.2). A FEBI or
  Nexus stop has `CM2_STOP_FEBI` and the FEBI's reason
  (`design-febi.md` §10.4). A stop the funnel raises itself, such as the
  posting stop, has `CM2_STOP_FRONTEND`, 0xfe, the top byte
  `frontend.h`'s codes carry (`design-frontend.md` §6.5).
- *A failure.* A `CM2_ERR_INTERNAL` or `CM2_ERR_NOMEM` from an
  operation inside an advance or an access ends the run through the
  same path and record, with the reason `CM2_STOP_FAILED`, 0xffffff,
  which no list assigns, under the source whose operation failed, and
  with the failure's status in its explanation. The machine is unusable
  after it.
- *The writer.* One function of `machine.c` writes the record, the
  first time a stop is raised, from the raising subsystem's own record:
  the cycle and its stamp, the `cm2_time_ns_after()` of the stopping
  slot's start, or the access's stamp for a stop at an access, and a
  one-line explanation built from that record and the subsystem's
  message (the sequencer's from `seq_stop_text()`), which names
  nothing from the guest but addresses, codes and values. The record
  and the recording's END share the code (design D26) but not the time:
  END's time is the stamp of the request that ended the stream, which
  is never earlier than the record's, and later when a slot stops
  before a run's target (`design-frontend.md` §5.3).
- *The funnel.* The port hands the funnel the code and the explanation
  as its stop (`design-frontend.md` §7.2), so the code in a recording's
  END record and the code `cm2_machine_stop()` reports are one value. A
  stop the funnel raises reaches the record through the funnel's end,
  with the machine's next cycle to issue and the access's stamp.

**The machine trace.** A sink attached to the machine receives, at its
place in the run, each slot (cycle, start and end tick, the clocked
mask, and each executing core's micro-address and raw word), each skip
(head, periods, slots and ticks, and for an active skip the slots
computed over the periods it applied and the comparison and slot that
refused the first period it did not apply), each failed skip attempt
with the eligibility clause of section 6.9 or 6.17 that refused it, the
audit's reason among them, each active summary an application refused
with the check that refused it (another advance, a host commit, a lost
window), each discarded summary with the lifetime rule that ended it
(sections 5.7, 6.17), each host operation (host, group, kind,
register, outcome, value), each route change and the stop. The text
sink writes one line per event. The scheduler writes a slot's line and
its idle-skipping notes from the
slot's result (section 7.1), so the trace reads no sequencer state, and
`seq_febi.c` writes each host operation, since every one passes through
it (section 7.2). Attaching drains the array, and an unattached sink
costs one pointer test per slot. This is the trace `design-timing.md`
§9 refers to for slot times; the array's trace beside it shows each
bundle with its mask, its partition groups and its `seq_marks`
(`design-array.md` §5.9). The run-ahead pair compares
two runs' machine traces byte for byte, which is how it compares idle
and active skipping's decisions (invariant S5, section 11.4); the
idle- and active-skipping pairs do not, since a skip writes one line
where stepping writes one per slot.

**Other aids.** `cm2-dis` decodes any word the trace names;
`cm2-emu boot -u` shows where a started machine waits; the warning log
names every store that ran unchecked (section 7.3);
`cm2_machine_seq_read()` reads any register by name; the native API's
inspection of state reads the route and each group's FIFO lines (design
§9.3; `design-partitions.md` §7.9); the idle-skipping, active-skipping
and run-ahead pairs report the first FEBI access at which their two runs
differ; with `array-quiet-repeat` off, a quiet repeat that would have
diverged fails at the copy and the element that changed (above).

## 10. Security

cm2 is an emulator for study, and this design adds no sandboxing or
hardening. It keeps the rule every subsystem keeps: no guest action and
no input causes host undefined behavior, a crash or an access outside
memory the model owns (design §2.4).

### 10.1 Trust boundaries and inputs

Each input is given with where it crosses from and the validation and
funnel it passes:

- **Control-store images,** from the user's files: `cm2_input_load()`'s
  identity and size limit, then `cm2_cs_image_parse()`
  (`design-microword.md` §10). Every word is data, decoded and acted on
  only when executed; an unknown image is a warning naming its hash,
  not a trust decision, and the strict switch refuses it.
- **Control-store words, FIFO words and register values,** from the
  guest through the FEBI: `cm2_seq_prepare()` is the one entry. Values
  are masked to their registers' widths; an undefined word or an
  unsourced action becomes a stop.
- **R0,** from the guest through the Nexus: every 32-bit value derives
  a valid route (`design-partitions.md` §6.1), whose groups are masks
  over the machine's cores, so no guest value indexes a core the machine
  lacks; a host with no target sees its operations time out.
- **Symbol files,** from the user's files in the native API:
  `cm2_symbols_parse()`; names are looked up, never executed.
- **Snapshots,** from files: `seq_restore_state()`, whose generated
  parse bounds the form's length, forms each `bool` only from a byte of
  0 or 1, takes the numbers of cores and scratch words from the
  machine's parameters, and checks each register's width, the chips'
  counts and the relations beyond the registers that
  `seq_restore_transition()` checks, then the in-step check (section
  5.9; `design-state-schema.md` §10). The restore runs on a fresh
  machine, and its first refusal fails the sequencer, which is then
  destroyed.
- **Configurations,** from the user's files: the configuration parser;
  the sequencer re-checks `cores` and the scratch size by assertion.
- **The FEBI EEPROM image,** from the user's file through the native
  API: read within its size by `cm2_input_load()`; creation checks the
  digest against the bytes (section 7.3).

### 10.2 Limits

- **Indices.** Invariant S4: the fetch index is 16 bits over 65,536
  words; register numbers are 6-bit fields over 64 registers; the stack
  pointer stays in 0 to 33 inside the push and pop functions; the scratch
  counter is masked to a power-of-two size; FIFO ring indices never
  leave `seq_fifo.c`; the CLK-CNTL table has 16 entries; a host
  operation's host is below 4 by the FEBI's decode and by assertion, and
  it reaches the cores of a mask the route derives over the machine's
  cores; a section index comes from a core index, below the machine's
  count of cores.
- **No recursion.** The interpreter, the skipper and the host interface
  are loops over bounded structures; the 2910's stack is a 33-entry
  array.
- **Time and work.** Every slot draws from the microcycle limit, so a
  guest loop ends in the `budget` stop when the configuration sets one
  (design §2.4). A skip's cost is bounded by the refresh requests
  in its interval (`design-timing.md` §6.5) and the array's repeat by a
  constant per period; K is a 64-bit value checked against the array's
  cycle limit before any repeat. An active skip evaluates at most
  `SEQ_ACTIVE_CHUNK` periods of at most 32 slots per application, each
  slot computed at most once per core, with at most one row match per
  slot and covered section, each reading two rows of one section; an
  application that applies nothing backs its head off, so a guest loop
  built to pass the eligibility and fail the evaluation costs at most
  one logged period and one evaluated period per 2^b loop-backs, about
  what stepping it costs. A loop built to fail the audit costs, per
  attempt, the bundles up to its first change on the serial path, under
  the same back-off. The active summary's buffers are fixed in size
  and allocated at creation; no guest action allocates.
- **Arithmetic.** Counters are unsigned and masked; the closed forms of
  section 6.9 compute modulo 2^32 in 64-bit unsigned arithmetic, and
  every tick and cycle addition goes through the checked helpers of
  `design-timing.md` §4 and the array.
- **Logs.** The warning log keeps at most `CM2_MACHINE_WARNINGS_MAX`
  entries and counts the rest, and repeats of one digest on one core add
  nothing (section 6.11), so no guest can grow it.

### 10.3 Leaks and residual risks

The sequencer holds no secret. Stop records and traces carry guest
addresses, words and register values, which are the run's own data, and
no host path or address. Accepted residual risks: a configuration
without a microcycle limit lets a guest loop until the user ends the
session, as design §2.4 allows for interactive use; a guest that pops
nothing makes the front end's input-FIFO writes beyond 512 words
acknowledged and lost (`febi-ififo-full`), which is the machine's
behavior, not a fault, and which strict mode turns into a stop; a guest
can stop
the machine with `gang-skew` by driving the members of a gang apart,
which is a diagnostic, not a fault. Active skipping reads no input of
its own: the words, rows and registers it compares are the machine's
state, read through the views and the array's pure row match, and
the indices it forms (slot, core, register) come from the bounded log;
a guest can only make it skip less.

## 11. Verification and testing

### 11.1 Map of requirements and invariants

Each requirement or invariant is given with the tests that check it:

- **F1, N6:** field tests (11.2); pinned tests citing their sources
  (11.5); the readability review.
- **F2, S1:** store, identity and warning tests (11.2, 11.5); the
  predecode toggle (11.4).
- **F3, S9:** FIFO unit tests (11.2); the FIFO property test (11.3).
- **F4, F5:** FEBI-interface and host-register tests (11.2);
  `design-febi.md` §11's fixtures.
- **F6:** MADDR, bounds and NEW PAGE tests (11.2); the probe tests
  (11.5).
- **F7:** trap and error tests (11.2); the diagnostics' expectations
  (11.5).
- **F8, S3, S8:** effects and formation tests (11.2).
- **F9, F10, S5:** sampling and error-latch tests (11.2); the run-ahead
  pair (11.4).
- **F11, S6:** summary and idle-skipping tests (11.2); the
  idle-skipping pair (11.4); the loop property test (11.3).
- **F17, S10:** active-skipping tests (11.2); the active-skipping pair,
  with the quiet repeat on and off (11.4); the active-loop property
  test (11.3); the blinking display and the cold-boot replay (11.5);
  `design-array.md` §11's audit and quiet-repeat tests.
- **F12, S7:** stop and recording tests (11.2); the import check.
- **F13:** scheduler tests (11.2); `design-febi.md` §11's completion
  fixtures.
- **F14, F15:** native-API tests (11.2); `cm2-emu boot` tests (11.5).
- **F16:** group and slot tests (11.2); the pairs on two and four
  cores, on the rig and on machines (11.4); `design-partitions.md` §11.
- **S2:** the pipeline-register snapshot test (11.2); the signature of
  `seq_compute()`.
- **N1:** the engine pairs (11.4).
- **N2, S4:** the fuzz target under ASan and UBSan (11.6).
- **N3:** `cm2-bench` (section 12).
- **N4:** two runs of each pair's workload compare equal.
- **N5:** the budget test (11.2).
- **N7:** the import check of `src/seq/`; the Linux build.
- **N8:** the suite's timing in `make check`.

### 11.2 Unit tests

In `tests/test_seq_*.c`, run by the harness under every fast-path set.
Each risky path has a named case:

- **ALU.** Every DP-ALU function with every DP-SOURCE against a 64-bit
  reference sum; the logic carries against a separate per-group
  implementation of the 2901's figure 9; A on the output for DFA, FDA
  and RAMA; zero fill on every shift; the shift ends after a down and an
  up shift; `ram-end-undefined` after a word that did not shift.
- **2910.** Every instruction with the test passing and failing; a push
  at depth 33 that overwrites the top and latches the stack-full error;
  a pop at depth 0; `stack-empty` for CRTN, RFCT, LOOP and TWB going to
  an empty top; RFCT and RPCT at R = 0 and 1; TWB's four cases; the bank
  bits after a trap, a literal transfer, a dispatch transfer and JZ.
- **Conditions and buses.** Each condition; INVT-BR; condition 14's
  choice of bit 29 or 30; condition 4 true and condition 11 false in
  random states, with `seq_marks` bit 29 set exactly by a word that
  tests either under an instruction that uses the test, and UCSR0 bit 15
  set with `IO_READY` in `prov.reply` for every UCSR0 read; no slot
  raises `io-absent`; each D-bus source, the empty holding register
  returning its last word; each Y destination, the I/O select's bits
  9:0 in the view's `io_select` with its load bit among them; the
  `seq-time-share-from-y` mark only when D and Y bits 2:0 differ; each
  ENC-FLD-A and ENC-FLD-B code; `counter-conflict`, `shift-conflict`
  (the shift register loaded from Y in a word that shifts it),
  `monitor-conflict` (the count loaded from Y in a word that clears it)
  and `ofifo-overrun` (an output-register load while a word is pending);
  `diagnostics-register`. A word under JZ, JMAP, RFCT, RPCT, LDCT or
  CONT, and a trapped word, that selects condition 4 or 11, or condition
  12 or 13 after a word that did not shift, raises no
  `ram-end-undefined` and marks nothing for the condition. A word that
  writes the scratch RAM and loads or steps the counter writes at the
  counter as it stood during the word, and the next word reads the moved
  counter.
- **MADDR.** The table of section 6.7 for codes 0 to 2 with walking ones
  and zeros; the line-18 mark only when p9 and p18 differ; `maddr-code-3`;
  bounds at ul − 1, ul, uh − 1, uh and the scratch window's edges, with
  BOUND-CHK 0 and 1; `bound_error` whatever BOUND-CHK says; NEW PAGE in
  each page mode, with a page-mode change in the same word.
- **Traps.** The priority of the composite error, the forced trap and a
  host request; a parity error trapping the next slot and another error
  the slot after; the forced-trap example of section 6.16; a host trap
  clearing its request in the slot that decides it, so the slot that
  takes it decides nothing and the core traps once, and saving nothing;
  vectors 0 and 3 keeping RUN; vector 3 taken in a slot whose word
  issues TRAP-ENABLE, after which traps stay disabled; a vector 0
  decided in the slot that holds the core at a breakpoint: while held,
  the image shows the held word, and after CONTINUE the trap is taken
  and the image shows the deciding slot's word, from `trap_address`; a
  vector 0 or 3 whose word sets BREAKPOINT holds the core in the slot
  that takes the vector, keeps the trapped word's image, which UCCSA and
  UCCSD read back with UCSR0 bit 9, saves nothing for the hold and marks
  `seq-breakpoint-hold`, while a breakpoint on a host vector's word
  saves that word;
  RESET ERROR holding the latches clear; in a gang, a member trapping
  through NEXUS ERROR on another member's error, marking
  `nexus-error-combine`, and status bit 31 reading the group's OR. In a
  gang of two whose member 1 is held at a breakpoint with an error line
  pending in its section, the hold's halt sample has recorded
  `halted-section-unclocked`; member 0's trap decisions read NEXUS ERROR
  as committed, take no vector 0, inspect no section but their own and
  mark nothing; when member 1 runs again and latches the line, the whole
  group traps through NEXUS ERROR.
- **Run states.** The reset word and the start at 0. The reset word's
  slot refills the holding register and pops nothing, latches its
  section's error lines, decides a host vector requested by the write
  that starts the core and never vector 0 or 3, keeps the ALU status and
  every register, and holds the core when the word at address 0 sets
  BREAKPOINT. When the last word before the reset has PERF-MON 2 or 4,
  the reset word's slot and the slot after it both count as the code
  says, and the reset word marks `seq-pm-model`, which it does after no
  other code. A halt and a resume without the reset word. With UCSR0
  bit 3 set, a word whose own record `cm2_array_record_idle()` finds idle
  executes as with the bit clear and marks `seq-diagnostic-mode`: a word
  that loads MADDR, since its own record holds no datapath value, and a
  word whose only action is ENC-FLD-A 15, which sends the array nothing;
  a word whose own record the test finds active, a write enable or a
  part's operation, stops with `diagnostic-mode` before it commits, in
  the decision pass, and takes no sample. A breakpoint's
  hold, trap image and release; `slots_running` counting 0 to 3 from a
  start, and set to 0 by a halt, a breakpoint hold and a reset.
- **Pipeline registers** (S2). The previous word's OP on D-bus source
  12 and the timing codes on source 4, read from the pending record by
  the first word after a halt, after a snapshot taken between the two
  words of companion §3.12's static-field test and restored, and after
  a reset, which returns them to the reset word's.
- **TMC's expected values** (research survey §33). Each case names the
  1991 test it reproduces and runs with UCSR0 bit 3 clear (section 6.5):
  - one SHIFT moves bits 31:1 of each 32-bit list pattern into bits
    30:0;
  - SR = 0, 1, 0x80000000 and 0x80000001 give the SR0 and SR31
    conditions of bits 0 and 31;
  - on a lone core with the shift register as global source, SAVE-GLOBAL
    then a UCSR0 read gives bits 26 and 25 equal to SR bit 0 for all 32
    shifts;
  - a counter load of all ones reads 0x3FFF on a 16K core and 0xFFFF on
    a 64K core;
  - INC and DEC step by one away from the ends;
  - with the sequencer error masked, a DEC from 0 latches status bit 13
    alone and an INC from all ones bit 12 alone, both read at a
    breakpoint on the next word;
  - a read with ENC-FLD-B 7 latches bit 15, and after a clear a plain
    read does not;
  - the range fill (load START, repeat a word that writes and
    increments, then write once more) leaves START..END holding the
    pattern and END + 1 unchanged;
  - the data-equals-address fill leaves k × 0x00010001 at location k;
  - D-bus 8 returns a location's halves exchanged;
  - the monitor reads back each 40-bit list pattern, and one code-2 word
    gives p + 1 modulo 2^40;
  - 0x55CCCCAAAA cleared reads 0;
  - in sticky page-fault mode, 2,000 loads alternating MADDR 0x400 and 0
    count 2,000 in normal mode and 0 in "fault never", and 2,000 loads
    of 0 count more than 0 in "fault always".
- **Identity.** A store written while halted and run again without a
  reset, through RUN and through CONTINUE, is identified before its
  first slot, once per write and not per slot; each known image's five
  layouts identified; an unknown store warned about with its digest and
  run, and stopped before its first slot under the strict switch; the
  breakpoint utility's rewrite of one word warned about; one store
  restarted many times adding one entry, and alternating stores filling
  the log to `CM2_MACHINE_WARNINGS_MAX` and then only counting. The
  strict cases write the store through the sequencer's host operations,
  which record nothing themselves (invariant S7), since a strict
  machine's own UCCSD writes stop first, at `seq-uccsd-word-order`
  (section 6.13).
- **Known contents** (`tests/test_seq_known.c`). The rewrite of address
  13 to each dispatch cycle sets the literal to the target, gives the
  128 bits odd parity, flipping the parity bit for some targets and
  keeping it for others, and changes no other bit, checked against the
  generated field metadata; the literal is the raw word's second 32-bit
  word, as the loader writes it. On images built in the test, with
  address 13 a clean jump to 16 in both layouts, a jump to 16 in the
  primary layout and to 17 in the alternate, so that a layout read
  through the other's map fails, a literal holding more than the target,
  and an unused address 13: each layout's five digests equal SHA-256 of
  words the test serializes itself, the cycle named as written is the
  jump's or none, and the digest of the cycle as written equals
  `cm2_layout_digest()`.
- **`cm2-assets -K`** (`tests/tools/cm2-assets.sh`). Each usage error;
  a file that is not an image, warned about as unknown and then refused
  by the parser, and refused as unknown under `-I`; an image whose
  address 13 jumps to 16 in both layouts, printed as five lines per
  layout with 16 marked, with the unknown-file warning, and refused
  under `-I`; a random image, printed as five lines per layout with no
  marker, a warning per layout and exit status 1; the same digests with
  `-F`; and a failed write of standard output.
- **FIFOs.** A push seen by condition 5 two slots later; back-to-back
  pops; a pop of an empty register ignored; the parity error latched at
  the refill; the half registers in both orders and a half loaded twice;
  a push to full output chips held and written after the next host pop,
  the slot setting no `SEQ_FX_OFIFO_PUSH` and the pop's commit reporting
  `lines_changed`; `ofifo-overrun` for a whole-word push, an OFIFO-LO
  and an OFIFO-HI while a word is pending, with nothing of the slot
  committed and the pending word kept; a host push to full input chips
  dropped, changing nothing, after 513 pushes to a core that pops
  nothing; `push-in-reset` for a host push while the core is in reset;
  the outcome `seq_ififo_push_outcome()` gives the preparation equal to
  the one `seq_ififo_host_push()` acts on over random states; UCSR0 bits
  16-21 after 1, 2, 257, 258, 512 and 513 pushes, as TMC's 1991 test
  expects; reset emptying both FIFOs and leaving the holding register's
  word on the D bus; the lines at 255, 256, 257, 511 and 512 words;
  capacity 0 in reset. A push with `parity_ok` false keeps the flag and
  latches status bit 6 at its refill; a pop of a word with a false flag
  removes it; `IFIFO_READY` in the provenance exactly at 256 to 511
  words, and `IFIFO_EMPTY` exactly while the chips are empty and the
  holding register full. An output word carries the quarter tag of the
  chip-select register committed before its slot, also when the same
  word loads the register and when the word becomes pending, and the
  pop that moves the pending word in keeps its tag; a word and its tag
  stay together when the output ring wraps past slot 511; the output
  words' tags survive a save and a restore, and restore refuses a tag
  above 3 (`design-partitions.md` §11.2).
- **Host interface.** Prepare changes nothing: the state digest is the
  same after preparing every kind of operation on random states and
  random routes; each outcome of section 7.2, NO_TARGET for a host
  without a write group or a read source among them; each register's
  read and write rules; the UCCSD cursor and its reset by UCCSA;
  register modes 1 and 2, `register-mode-3`, `control-store-busy`, and a
  UCCSA read while running returning the micro-address; the provenance
  bits of each case, the group bits included. Each line's bits stay with
  its value: in a state where `ififo_ready` carries `IFIFO_READY`, an
  interrupt decision that reads only the output lines records nothing
  (`design-febi.md` §9.1). `cm2_seq_sample()` for a PUSH takes nothing,
  makes no array call and returns `CM2_OK` in reset, with the chips full
  and in strict mode. Over random states, routes and operations,
  every outcome a preparation gives is one `cm2_seq_outcome_allowed()`
  admits for its operation, and planted states reach every pair it
  admits, so the function and the preparation cannot drift apart in
  either direction. Register 2 keeps bits 10:0 and reads them back at
  once, bit 11 reading 0 and bits 31:12 reading 1, with
  `REGISTERS_2_3`; a read under register mode 2 returns 0xFFFFFFFF with
  `REGISTERS_2_3`, changes no register and does not stop; a register-2
  write that sets bit 11 and every write under register mode 2 stop with
  `nvm-access` and change nothing. A UCSR0 read carries `IFIFO_EMPTY`
  exactly when its source's chips are empty and its holding register
  full, whatever bit 18 reads. A register write carries data only, and
  the FEBI's fixture for a checked bad write shows that none reaches
  the sequencer (`design-febi.md` §11); a
  RESET write returns the pending records of the reset cores' sections,
  and only those, to the reset word's; a UCSR0 read whose sample stops
  in strict mode leaves the sequencer unchanged.
- **The derived epoch.** A preparation committed after a slot, after a
  skip, after another host's commit or after an R0 commit fails with
  `CM2_ERR_INTERNAL` and changes nothing; a second commit of one
  preparation and a copy of it fail; a commit of DROPPED, WAIT or
  NO_TARGET fails; a preparation committed at once succeeds, on a group of one
  and on a gang of four.
- **Groups.** A push, a register write and a reset reach every member of
  the write group and no other core; a pop removes a word from every
  member of the source's group and returns the answering member's, also
  when a direct read names core 1 of the gang {0, 1} and the two heads
  hold different words; an arbitrated register read takes the lowest
  member, and an arbitrated pop the member that the lowest member's
  oldest tag names, in the cases of `design-partitions.md` §11.2; a
  group in mixed run states refuses a UCCSD access with
  `control-store-busy` naming the lowest running member;
  `cm2_seq_next_change()` returns the next start while any member runs.
- **Gang skew.** A slot after which two members' group states would
  differ raises `gang-skew`, issues no bundle and commits nothing, with
  the record naming the group, the two cores, the line and both values;
  an R0 write that would join cores that are not in step is refused with
  R0 unchanged; every line of `CM2_SEQ_FIFO_LINES` made to differ alone
  is found by `cm2_seq_fifo_lines_equal()`, and a pending output word on
  one member alone, executing or halted, by `seq_group_states_in_step()`
  as `ofifo_pending_valid`, in the slot's check and the R0 check; pending
  words of different values are in step.
- **Effects.** Each `SEQ_FX_` bit set by a word planted to produce that
  effect and by no word that does not (invariant S3); `SEQ_FX_LINES`
  set exactly when the core's lines after the slot differ from its
  lines before it, and `fx->lines` equal to the committed lines.
- **The clocked mask and the error latch.** A slot's bundle clocks
  exactly the sections of the cores that execute, the reset word's
  included. Each course of section 6.14: a slot whose section's error
  marks are all clear latches zero and makes no array call; one with a
  mark set and no line pending makes an inspection, latches zero, sets
  no effect bit and clears the marks, so the next slot makes none; one
  with a line pending takes an error sample in each of the three slots
  after the asserting bundle, records `error-sense-path` and sets
  `SEQ_FX_SAMPLE` in each, and latches the line in the third; the three
  slots count bundles of the section's own, however many slots other
  partitions ran in between. A section whose core is halted keeps its
  last three bundles and their marks, and the first slots after the core
  runs again latch the lines of the bundles issued before the halt and
  mark nothing for them. A UCSR1 read takes no sample and carries no
  `HALTED_SECTION`, and a UCSR0 read of a group whose members all send
  their shift registers makes no array call.
- **Halt samples** (sections 6.5, 6.14). A halt sample is taken at every
  stop transition and at no other time: after a write that clears RUN,
  one that sets RESET and a breakpoint hold, and not after a write to a
  core that is not running, nor after any other slot. A property test
  over random host writes and random words compares the sections sampled
  after each commit with the cores whose run state, derived from
  committed state, went from running to not running in it. It records
  `halted-section-unclocked` exactly when one of the section's last
  three bundles asserted an error line, the holding slot's own bundle
  included, whatever the masks and the trap enable. With a line pending
  at a member's halt, a UCSR1 read of it, an HSTAT read and an interrupt
  decision that take the exception over its write group, a running
  member's trap decisions and its own first slots after it runs again
  find the entry recorded and record nothing more. In strict mode a
  halting write with a line pending stops the machine right after its
  commit, which stays applied, and a hold with one stops it right after
  the holding slot, which is committed. A group write that stops two
  members takes both halt samples, the lower core's first. In strict
  mode, with a line pending in both sections, both halt samples are
  taken; the first stop, the lower core's, stands with every committed
  write, both members' among them; and the strict refusals add no newly
  exercised entry to the record (`design-array.md` §7.1). With
  run-ahead on and off the halt samples, their records and
  their trace lines fall at the same places. Restore takes the halt
  sample of every core it restores not running and of no other:
  restoring one state taken during such a halt with its record, and with
  an empty record, leaves the entry with the saved cycle in the first
  case and the restore's cycle in the second, and in strict mode stops
  the restored machine.
- **The batch rule** (sections 6.5, 7.1). Through the API, a second
  `seq_restore_state()` on a restored machine fails with
  `CM2_ERR_INTERNAL` at `seq_enter()`, leaves the state digest unchanged,
  issues no bundle and leaves the sequencer failed; after every call of
  the property test above,
  `seq_batch_is_open()` is false, and no batch operation's postcondition
  trips. The misuses that need a primitive called out of order run
  against a test build of `seq.c`, compiled into `tests/test_seq_units.c`
  with `SEQ_TEST_PRIMITIVES` defined, which gives the primitives
  external linkage there alone; the test enters through `seq_enter()`
  first, as an entry point does. Each fails with `CM2_ERR_INTERNAL`,
  naming the batches or the core, and leaves the state digest unchanged:
  - an open while a batch is open: a host operation's while a slot's
    batch is open; the next host operation's before the first one's end
    (host then host); and an operation that changes nothing, opened
    after a slot's batch was left open, which the open catches although
    the operation would change nothing;
  - a write with no batch open, or with another kind or key: a slot
    commit with another start tick; a host commit, pop or push whose
    identity is not the open batch's; and a restore's install or memory
    write while a slot's, a host operation's or a skip's batch is open;
  - a second commit of a core in one batch (the double commit), and a
    commit of a core outside the expected mask;
  - an end with another kind or key or with no batch open,
    `seq_restore_transition()` with no restore's batch open, and an end
    that finds an expected core not committed (the omitted member), shown
    by a group operation that skips one member's commit.

  A host batch opened with a key other than the host generation plus
  one stops through `cm2_fatal()`, which a forked child checks as the
  timing tests check theirs (`tests/test_timing.c`). Two cores' commits
  with one start tick share one batch, and a gang's breakpoint hold
  reports both cores. A group host operation, a UCSR0 write that clears
  RUN for two running members, commits on both with one identity in one
  batch, ends in one transition that reports both and takes both halt
  samples, and advances the host generation once. An operation that
  changes nothing, a pop of empty chips among them, opens and ends its
  batch, and its transition reports no core. A skip opens its batch at
  its first slot's start, commits each core the summary covers once and
  ends in a transition that reports no core. Snapshot save and the
  return of the scheduler's advance with a batch open fail with
  `CM2_ERR_INTERNAL`, and `seq_destroy()` of a machine whose restore
  was refused releases it without aborting. A host write that stops a
  core whose `slots_running` is 3 keeps the count until the transition,
  which makes it 0; one that keeps the core running keeps the count.
  Registers that would not be canonical after the transition are
  refused by `cm2_seq_commit()` with `CM2_ERR_INTERNAL`, naming the
  register, before it opens the batch, with the host generation
  unchanged; given to `seq_host_commit_core()` directly, they fail the
  same way and change nothing. `seq_restore_state()` reports every core
  restored not running. The property test above never trips the rule. A
  slot whose word refills the holding register, pushes an output word
  and writes the scratch RAM leaves every memory as it was through phase
  3 and applies each effect once, inside its batch, through
  `seq_commit_slot()`.
- **The relations beyond the registers** (sections 5.9, 7.1). Registers
  given to `seq_host_commit_core()` that set the pending output word
  beside output chips holding fewer than 512 words stop through
  `cm2_fatal()` at the batch's end, naming the core and the relation,
  which a forked child checks; a restore that does the same, or restores
  a core with RESET set that differs from its reset image in any one
  member of the image or holds one FIFO word, or whose section's pending
  record is not the reset word's, CLK-CNTL 8 for one, is refused by
  `seq_restore_state()` with `CM2_ERR_INVALID` naming the core and the
  relation, and the same snapshot with the reset word's record restores
  and times the first slot after the release as the reset word's. A
  UCSR0 write that sets RESET on a core with a
  waiting half register, a full holding register, a pending output word,
  words in both FIFOs, a pending trap, `breakpoint_held` and
  `reset_word_next` clear leaves it equal to `seq_reset_image()` of its
  registers with empty chips, and a second write while it stays in reset
  changes none of those members. A snapshot taken in reset restores.
- **A failed sequencer** (section 7.1). Each way an entry point fails
  leaves the sequencer failed with no batch open: a batch misuse in the
  test build, a failed array drain under a failing allocation, a restore
  refused at a core, at a memory word and at a relation. Afterwards each
  entry point, `seq_slot()`, `cm2_seq_commit()`, `seq_skip_apply()` and
  `seq_restore_state()`, fails with `CM2_ERR_INTERNAL` naming the first
  failure, with the state digest, the array's cycle, the timing state
  and the budget unchanged; snapshot save fails the same way; the
  readers report the last committed state; and `seq_destroy()` releases
  the machine. `seq_restore_state()` on a sequencer that ran one slot,
  one that stopped at its start, one host operation, one skip or a
  finished restore fails and leaves it failed, so every restore test
  makes a fresh machine.
- **The slot observer** (sections 6.1, 7.1). An observer sees each core
  that executes a committed slot once, in ascending order, before the
  batch opens: the core it reads through `seq_core()` is the core before
  the slot, and the delta and effects record it receives are those the
  commit installs; a slot that stops at its start calls it for no core.
  A random program leaves the same state digest with an observer set
  and with none. An observer that calls `cm2_seq_commit()` from inside
  the slot is refused; the slot then commits nothing, and the sequencer
  has failed.
- **Marks that differ between the paths** (S5). A WRITE for which
  `array_write_may_deviate()` holds, then a READ of another row whose
  word jumps back to a one-word wait on IFOR at a lower address, which
  the host ends with a push at a later stamp, traps disabled. With
  `seq-run-ahead` on, the READ is marked `may_raise_error`, the WRITE
  being queued at its issue, and with it off the READ is not; the test
  reads both from the scheduler's error marks after the READ's slot. The
  wait's first slot is the observed period, and with run-ahead on it
  makes an inspection, which finds nothing. Both runs latch zero in
  every slot, take no sample, record no `error-sense-path`, leave equal
  effects records, log, summarize and skip the wait at the same slots,
  complete the push at the same stamp, and give array traces equal byte
  for byte. A second case reads a row holding a word that fails its
  check, so the READ asserts an error line: both runs take error samples
  in the same three slots, record `error-sense-path` at the same places
  in their traces, latch the error in the third slot and step the wait's
  first periods.
- **Scheduler.** The access cut at a slot that begins one tick before
  and at a stamp's first tick; an EEPROM event at a slot's start applied
  before the slot; an event later than T but within T's first tick,
  behind a slot that spans T, applied after the access, also while the
  core is halted; a waiting pop that the FEBI advances one candidate at
  a time, each `cm2_time_ns_after()` of the next slot's start, so that
  every advance runs exactly one slot, and that completes after the slot
  whose commit pushes its word, at an integral and a nonintegral start,
  exactly as a fresh access at that candidate does; a candidate whose
  tick reaches the cut of H or of D, which expires; a wait over halted
  cores advancing straight to its expiry; the FEBI sampling after every
  slot and commit whose `lines_changed` is set and after no other; a
  skip bounded by the target and by an EEPROM event; a skip that applies
  no period falling through to a slot; the budget stop counting skipped
  slots; the budget checked after the store's identity, so that an
  unknown store in strict mode, written as in the identity tests, stops
  with `unknown-control-store` when no microcycle is left either; each
  member of the slot result checked against the states before and after
  the slot over random slots; `cm2_seq_next_change()` returning the next
  slot's start while the core runs and `UINT64_MAX` while it is halted,
  held or in reset.
- **Stops.** A stop a word raises issues no bundle and leaves the cost
  model's state and the array's cycle count as they were; a slot in
  which one core stops, or that raises `gang-skew`, while another core's
  word samples read data and its section has an error line pending,
  takes no sample, makes no inspection and records nothing; a stop
  raised by a bundle marked `may_stop` leaves the issuing slot committed
  and timed, with run-ahead on and off; a host operation's stop changes
  nothing.
- **Recording.** A host access recorded through
  `cm2_array_record_inference()` while the run-ahead queue holds
  bundles, an HSTAT read over a spinning core's, executes them first,
  which `cm2_array_has_queued()` shows right after it, and gives the
  inference record, first cycles included, and the array trace, byte
  for byte, of lockstep; a record made after a stop, as
  the FEBI's end finalization makes it, is accepted while the record is
  open and changes neither the stop nor its reason; FIFO words carry no
  provenance, which the interface's types show.
- **Marks** (section 6.13). Each mark set by a word planted to rest on
  its reading and by none that does not, the condition marks only under
  an instruction that uses the test; `seq-rdata-parity` on every read of
  D-bus source 5 or 6, whatever the sample holds; `seq-alu-logic-carry`
  on a test of the carry after a logic function and not after an
  arithmetic one, also across a snapshot taken between the two words;
  `halted-section-unclocked` in a gang of two whose member 1 runs again
  after a breakpoint hold: in member 1's first three slots, member 0's
  word that takes the returned global, sampling member 1's global lines,
  sets it, and member 0's word that samples only its own read data does
  not.
- **The summary's lifetime** (section 5.7). A summary ends at the first
  stepped slot whose next address leaves its log, at the first stepped
  slot with an effect other than its bundle, at a host commit and at an
  R0 commit, and lives across stepped slots that follow the log.
  Regression cases for the two ways a longer lifetime fails: a
  loop-while-zero period logged with the register at 0 exits, outer code
  loads 5 and jumps back to the head with the same status, OP and timing
  codes, and the run steps the exit at once; a period that tests
  condition 6 runs, outer code pushes an output word and reloads the
  count, re-enters the head 257 times, and the run takes the branch out
  where stepping takes it.
- **Idle skipping.** K_c for both senses of the test, at c1 = 0, 1, 2
  and 2^32 − 1 and δ = ±1, against stepping; K capped at ⌊m / p⌋; a
  period made ineligible by each member of the slot environment changed
  alone (a pending record, the host generation, a register other than c,
  the 2910's counter, `slots_running`); one- and two-slot periods
  entered from a word whose bundle is marked `may_raise_error`: when no
  line is pending, the period's first slot inspects, takes no sample and
  clears the marks, and the environment refuses the period, since the
  entering word's CM opcode is the head's `pipe_op` and the loop's idle
  last word leaves another (every bundle the array can mark carries a CM
  opcode, and an inspection that finds nothing clears every mark, so a
  period whose first slot inspects is always entered from such a word);
  the loop is skipped after its back-off; when a line is pending, the
  first slot samples and the period is refused by its effects, and the
  loop is stepped until the line has cleared and skipped after;
  a period stepped along the log whose zero test changes outcome without
  changing the next address (a CJS that pushes only while the count is
  not zero), whose summary the head re-check never applies, and one that
  pushes once along the log, after which no skip applies; a period
  whose tested count read 0 followed by periods that read other
  results with no other change, never skipped; `seq_skip_apply()`
  called from a slot observer and on a failed sequencer, refused
  before it changes anything; K capped by the array's cycle limit,
  failing where stepping fails;
  four groups of one in the counted wait at three phases, one core's
  counting word ending the period and one count above 2^31 whose
  results cross bit 31, skipped while every core waits and through
  each core's exit as stepping runs them;
  K_last at both senses' edges, 0, 1, bit 31 and 2^32 − 1, by value
  and by a one-word counted self-loop whose counting word ends its
  period, counting down from 0 included, skipped as stepping runs it;
  a gang member's period beside a held member whose section has an error
  line pending, skipped as stepping runs it; an eligible loop entered
  with the performance monitor in each sticky mode and in none, skipped
  and stepped, with equal counts and states at every FEBI access; a
  period whose records depend on the Y bus or on `bound_error` under the
  hooks' declarations made ineligible; a test build that adds a field to
  the table and finds the allowlist refusing it, and test builds in which
  an allowlisted field gates a read of the Y bus or of `bound_error` and
  the read sets refuse the word.
- **Active skipping** (section 6.17), on the rig, each case against
  stepping with the active-skipping pair's comparison (section 11.4).
  The base loop is planted: a word that increments a register used as
  an address, a compare of it with a bound, a LOADB and a LOADA of the
  addressed row into flags that already hold its bits, a STORE of a
  flag to a fixed row that already holds it, a sample of the global
  line and a jump back.
  - *Eligibility.* The base loop becomes an active summary with the
    address register varying, and is skipped; with `seq-active-skip`
    off its log ends at its first active bundle, as idle skipping's
    does. Each clause broken alone refuses it, and the machine trace
    names the clause: a push, a pop, a hold, a scratch write, an error
    sample while a section's error line is pending, a second register
    changed in one core, the 2910's counter changed, a word that uses
    the performance monitor, a STORE of a value other than the one it
    overwrites, a pair of STOREs that write a value and then write back
    the one it replaced (the shape of the scan's pass over a row of
    ones), a STORE with LATCH-LED, a cycle that uses a modeled part (a
    read of flag 6 with the router modeled), a period of 33 slots, and
    an array trace sink attached. A refusal of the audit ends the log
    at the slot whose bundle caused it: the slot's batch drains its
    bundle while the log runs under the audit, also with `seq-run-ahead`
    on, and no later slot is logged. With `seq-idle-skip` off, the
    dispatch wait after `cm2-emu boot` becomes an active summary with no
    varying register and is skipped as idle skipping skips it.
  - *Evaluation.* The rule for computing a slot: a slot whose word
    reads the varying register through DP-A, one that reads it through
    DP-B, one in which only another core of a gang of two reads its
    own varying register, each computed in every core; a slot that runs
    while the lines differ from the observed ones computed though no
    word in it reads the register; every other slot taken from the log,
    with `result->computed` counting the computed slots over the
    periods applied. Each comparison refusing alone, at the slot the
    result names: a status the observed slot did not latch (the compare
    at the bound); a next address (a branch on that compare); an effect
    (a push at the bound); a timing record (a NEW PAGE that differs, as
    at the first pass of the self-address field); the samples the word
    needs; an inference mark; a stop (a conditional return taken at the
    bound, which raises `stack-empty`); a record whose lines reach a row
    that holds other data, refused by the row match; and lines at the
    period's end that differ from the head's. Effects records that
    differ only in their padding, one built by member assignment and one
    zeroed first, compare equal, and records that differ in one member
    of the section record or of the timing record compare unequal. The
    period that fails is stepped, and so is every period after it until
    a log at the head passes again.
  - *Applying.* K bounded by each bound alone: the budget, the array's
    cycle limit, `SEQ_ACTIVE_CHUNK` and the time bound; the cost
    model's advance returning k < A at an EEPROM event, and k = 0; with
    A = 0 nothing applied, a failure counted toward the head's back-off,
    and the next log at that head made after the back-off's loop-backs;
    every application ending its summary, so that 1,000 further periods
    that pass in one advance run as 256 applied, 1 logged, 256 applied,
    1 logged, 256 applied, 1 logged and 229 applied. After every
    application each covered section's error marks hold the logged
    marks of the last three bundles applied, entered through
    `seq_error_marks_shift()`, the next slot latches what stepping's
    slot latches, and every sample after the skip equals stepping's. The
    marks are not compared with stepping's: the array computes them
    against what is queued, so they differ between run-ahead and
    lockstep even without skipping (section 6.14).
  - *Lifetime.* The summary ends at a stepped slot. An application
    applies nothing, fails nothing and names the check in its result
    for a summary made in another advance, also when an array trace
    sink is attached between the two advances; after a host commit the
    rig makes between the summary's making and its application, which
    changes the host generation; and after a restore of the array or an
    attached trace sink between the two, which leave the token not
    valid. The log reopens at the head after every application.
  - *Gangs.* A gang of two whose cores vary the same register from
    different values, a gang of two whose cores vary different
    registers, and a gang of two beside two halted cores, each skipped
    as stepping runs it.
  - *The lights.* A loop that leaves through a strobe at a planted
    bound: the skip ends before the strobe's period, the strobe is
    stepped, and every light's stored state and lit-cycle total, read
    at delivery points before the skip, inside the skipped stretch, at
    the strobe and after it, equal stepping's; every view of a
    sequencer's run state reads it running inside the stretch.
  - *Refusals, failures and the off switches.* `seq_skip_apply()` called
    with an active summary from a slot observer and on a failed
    sequencer is refused before it changes anything. An audit whose
    begin or end fails, forced by a failing allocation in the array's
    drain, fails the slot with the array's status and the sequencer
    with it. With `seq-active-skip` off, no audit opens and no active
    summary is made. With `array-quiet-repeat` off, a test build whose
    row match accepts a row that differs fails the sequencer with
    `CM2_ERR_INTERNAL` at that copy, naming the bundle and the element
    that changed.
- **Register list.** For every field `seq_core` declares, a core
  differing in that field alone is reported different by
  `seq_core_differs()` and refused by `seq_core_check()` when above its
  width, `carry_from_logic` among the ALU status's fields
  (`design-state-schema.md` §11.3); each relation of section 5.9 broken
  alone, refused with the member named.
- **The restore** (sections 5.9, 7.1). `seq_restore_state()` restores
  random saved forms into fresh machines of one, two and four cores,
  and `seq_save()` of each gives back, byte for byte, the form the test
  encoded from the root's order with the public owners' encoders; no
  form is longer than `seq_saved_max_bytes()`, which the form with every
  FIFO full reaches. A difference in each part of the root is named by
  `seq_state_differs()` and changes the digest, and the store's dirty
  flag is compared but neither saved nor digested. The restore refuses a
  sequencer that has run; refuses each fault a form can hold (its
  length, each kind of bound, a flag byte 2, an `unless` rule, each check
  hook, relation hooks and the relations beyond the registers), naming
  the field or relation, also at the form's last element, and leaves the
  sequencer failed with no batch open and its state digest that of a
  sequencer fresh from `seq_create()`; and leaves every control store's
  decoded words equal to the decode of its raw words, with its dirty
  flag set. `seq_save()` refuses a sequencer that
  has stopped, `stack-empty` and `gang-skew` among the stops, with
  `CM2_ERR_INVALID` and writes nothing. In the test build, `seq_set_core()`,
  `seq_mut_memories()` and `seq_set_host_generation()` called with a
  slot's, a host operation's or a skip's batch open, or with none, stop
  through `cm2_fatal()`, which a forked child checks. Rigs and
  fixtures set up a sequencer through the restore: the test takes the
  machine's state into a form it edits (`tests/support/seq_form.h`), which
  is encoded in the root's order and restored into a fresh sequencer that
  replaces the old one.
- **Native API and budget.** `cm2_machine_issue()`'s refusals; a push
  to a host without a write group, which waits out its HBUS limit, ending
  the call with `*pushed` counting the words before it, `*dropped` true
  with CSR bit 16 clear and false with it set; a push to a full input FIFO
  ending the call with `*dropped` true, and in strict mode stopping the run
  with `*dropped` false; a unit at or above the configured count
  refused; a step of n slots running exactly n, a skipped one-slot
  period counted, whose recorded yield replays the same slots; a NULL
  EEPROM selecting the empty log, and an image whose digest does not
  match its bytes refused; the stores charged at creation and refused
  over budget. The machine stop record: a word's `stack-empty`, `budget`,
  a strict-mode array inference, a FEBI stop at a reserved offset and the
  funnel's trace-allowance stop, each read back through
  `cm2_machine_stop()` with its source, its reason, the code the
  recording's END carries, the cycle and the stamp; before any stop the
  call fails with `CM2_ERR_INVALID`; a test names every entry of
  `CM2_SEQ_STOPS` with its value, so that a renumbering fails. A machine
  built through `machine_create_unbegun()` refuses the native register,
  run and step calls with `CM2_ERR_INVALID`. A machine created with
  `strict` is not stopped by its creation or by the initial reply
  `fe_begin()` gives its native stream: `cm2_machine_stop()` fails with
  `CM2_ERR_INVALID`, nothing is recorded, and the reply carries `FE_OK`,
  no interrupt level and the credit; the CSR write of the set-up word
  that follows records nothing and stops nothing either
  (`design-febi.md` §5.2, §9.1). On a lenient fresh machine, a register
  write before that CSR write waits out its HBUS limit as a disabled
  access, recording `febi-missing-target` and `febi-local-reset`.
- **The import check** (`tests/tools/seq-imports.rb`, which `make check`
  runs on the build directory). It runs `nm -g -P` on each object of
  `src/seq/` with an argument vector, never through a shell (`NM` in the
  environment names another `nm`), and fails when `nm` cannot start or
  fails, or lists nothing for an object: a check that cannot see the
  symbols passes nothing. It counts a symbol of type U, w or v, an
  undefined or weak undefined reference, as an import and any other as a
  definition, and strips a symbol's leading underscore only on Darwin,
  whose C symbols carry one. It refuses an import of
  `cm2_inference_exercise()` or `cm2_array_record_inference()` by any
  object of `src/seq/` (invariant S7), and follows `seq_step.o`'s
  imports through every object of `src/seq/` that defines one against
  the allowlist of invariant S3. The rings, the store and a core's
  memories need no check of names: their structs are defined only in
  `seq_fifo.c`, `seq_store.c` and `seq.c`, so a use of their members
  anywhere else does not compile (invariant S1, sections 5.3, 5.6). Run
  with `NM` naming a stand-in that prints planted symbol tables, the
  check fails on a call from `seq_step.o` into `seq_slot.o`, on a
  recorder that `seq_host.o` imports, on an `nm` that fails and on one
  that prints nothing, each naming the object.

### 11.3 Property tests

- **FIFO delivery** (S9). Random interleavings of host pushes and pops
  and microword pops and pushes against a reference queue: every
  accepted word is popped once or discarded by a reset, in order, and a
  sequence that loads the output registers while a word is pending ends
  in `ofifo-overrun` with that slot's effects absent.
- **Loops** (S6). Random loops of 1 to 32 words, idle bundles, a counter
  in a register, in R (which makes the loop stepped) or both, tests of
  the counter in either sense, the performance monitor in a sticky mode,
  or in none, that the outer code sets at random, marked bundles before
  the loop, outer code that leaves the loop, changes registers, FIFOs or
  scratch words and re-enters it, and random host traffic between
  advances: skipping and stepping give equal states, monitor counts,
  times, cycle counts and replies at random targets.
- **Active loops** (S10). Random loops of 1 to 32 words whose bundles
  are LOADB, LOADA, LOADI and STORE cycles and idle bundles, addressing
  rows through one or two registers that the loop increments,
  decrements or leaves, with compares of them against random bounds,
  global samples, and branches on the compares that leave the loop;
  over random memory in which some rows repeat their neighbours' bits
  and some do not, with random flags and latches before the loop, a
  strobe on some exits, on one, two and four cores, some of them
  halted, and with random host traffic, restores of single array
  elements and trace sinks attached and detached between advances.
  Skipping with `seq-active-skip` on and stepping with it off give
  equal states, monitor counts, times, cycle counts, inference records,
  replies, light states and lit-cycle totals, read at random cycles
  inside and outside skipped stretches. A loop the generator builds
  quiet, over rows that hold the same bits with stores of the values
  the rows hold and no compare that ends within its run, must be
  skipped at least once, which the test reads from the skip results, so
  the comparison cannot pass by never skipping. Each case runs with
  `array-quiet-repeat` on and off, and with `seq-run-ahead` on and off.
- **The counting word's exits** (section 6.9, the allowlist). For random
  words in the counting form whose other fields are on the allowlist,
  running the interpreter with c and with another value changes the
  delta only in c and the status, and the effects not at all. It is a
  safety net for the allowlist: a field admitted wrongly fails here.
- **Canonicality.** Random words on random canonical states give deltas
  whose every member is below its width.

### 11.4 Engine pairs

Each pair compares two runs of the same input and fails at the first
difference, naming the access or sample. The pairs run at two levels:

- **The rig,** `tests/support/seq_rig.c`: the array, the cost model, the
  budget, the inference record and a sequencer of one, two or four
  cores, with no FEBI and no Nexus registers. The test names R0 values;
  the rig derives each route with `nexus_route_derive()`
  (`design-partitions.md` §6.1), refuses one that
  `cm2_seq_route_in_step()` rejects, as the Nexus does, and calls
  `cm2_seq_route_changed()` after committing it. It performs host
  operations through `cm2_seq_sample()`, `cm2_seq_prepare()` and
  `cm2_seq_commit()` at stamps it advances to with the scheduler's loop,
  steps a waiting pop one candidate at a time as the FEBI does, and
  drops a DROPPED push (section 6.12). It compares every slot's result
  (section 7.1), inputs, samples and effects record, the array traces
  byte for byte, and the canonical state digest and each core's
  observed record after every host operation.
- **The machine,** driven through the funnel: every FEBI reply and
  completion, every stop and the machine stop record, the machine
  traces where the pair compares them (section 9), the inference record
  read through a draining observer, and at every FEBI access the
  compared set of every root the canonical state digest covers, every
  value of origin *counted by cm2* that `cm2_inspect_stats()` reads
  and each core's macroinstructions through `cm2_machine_seq_macros()`
  (design D37; `design-panel-page.md` invariant S2).

The counted statistics lie outside the canonical state digest, so the
pairs compare them on their own. In the idle- and active-skipping
pairs, whose slot results and traces are left out, a skip that lost or
doubled a period's counts would show only there.

The machine's canonical state digest is composed of its parts' own
digests and of nothing else: the array's canonical walk
(`cm2_array_state_digest()`), and for the cost model, the sequencer and
the FEBI the digest of each one's generated saved form, the
sequencer's followed by its stop record (`design-state-schema.md`
§6.4): `cm2_timing_digest()`, `seq_state_digest()` (in `seq.c`)
and `febi_digest()`. Each part's digest lives beside the state it
covers, so the machine names no field of any part, and a field a part
adds reaches the digest through that part alone. The array's walk reads
the processors' memory only when asked, since it reads every row of
every chip: the digest at each access leaves memory out, and a pair
compares memory with the digest at the end of its script. The
sequencer's digest leaves out the error marks, which section 6.14 keeps
out of canonical state: they are schedule state, which run-ahead and
lockstep keep differently by design, and they decide only whether a slot
makes an error inspection. No digest or comparison of the engine pairs
includes them. The stop record, a member in no set that no generated
function reaches, follows the saved form: `seq_stop_digest()`,
beside it in `seq.c`, folds in whether a stop was raised and every value
of the record: the reason, the captured word, the cycle, the
micro-address, the core, the host and every field of the skew, its line
by name. The message kept beside the record is left out: it is
diagnostic text, not state, and the machine pairs compare it where it
is read, in the machine stop record's explanation. The saved form
leaves out the control stores' dirty flags, transient, so a machine and
its restore digest alike. The sequencer's compared set, which
`seq_state_differs()` compares, holds the dirty flags and, through
`seq_stop_digest()`, the stop record. These pairs compare it: the
machine pairs, through `machine_compared_differs()` over every root the
state digest covers, whose sequencer row is `seq_state_differs()`; the
run-ahead pair of `tests/test_seq_sched.c`, after every slot and at the
end, and the idle-skip pair of `tests/support/seq_loops.c`. So every
pair compares the whole sequencer stop record, and the machine pairs
also compare the machine stop record. The host rig's
`seq_host_state_digest()` (`tests/support/seq_rig_host.c`), which shows
that a preparation or a refused commit changed nothing, starts from
`seq_state_digest()`, stop record included, and folds each dirty flag
in itself.

The rig needs neither the FEBI nor the Nexus registers, so its pairs
cover gangs of two and four cores without a machine of several
sequencers; on machines of two and four sequencers the same pairs run at
the machine level (`design-partitions.md` §11.4).

- **Predecode** (S1): `microword-predecode` on and off, at every slot.
- **Run-ahead and lockstep** (S5), at both levels: what each level
  compares, idle skipping's attempts and skips among it, through the
  slot results on the rig and the machine traces on the machine.
  Workloads: `IF-TO-OF-FOREVER` with random traffic, cold boot's
  macroinstructions issued from the symbol file, random microcode,
  floating-point workloads on machines with FPUs, and, on the rig,
  random microcode with random R0 writes on two and four cores.
- **Idle skipping and stepping** (S6), at both levels, with the slot
  results and traces left out, since a skip replaces the slots it
  crosses. Workloads: the dispatch wait after `cm2-emu boot` with host words
  at random stamps, the blinking display's wait, the random loops of
  11.3, and, on the rig, the dispatch wait of a gang of four and that of
  a gang of two beside two halted cores.
- **Active skipping and stepping** (S10), at both levels, with
  `seq-active-skip` on in one run and off in the other, and each pair
  run twice, with `array-quiet-repeat` on and off in the run that
  skips; the slot results and traces are left out, as for idle
  skipping. Besides what each level compares, the pair reads every
  light's stored state and lit-cycle total through the panel's views
  (`design-panel.md` §6.2), and each sequencer's run state, after every
  host operation on the rig and at every FEBI access on the machine,
  where the panel's delivery points lie (`design-panel.md` §6.6), and
  fails at the first reading that differs. Workloads: the blinking
  display after `cm2-emu boot` on memory that holds nothing, on memory
  holding planes the test writes (runs of rows of ones, which the scan
  steps, since their passes are not quiet; rows that differ between
  processors; and a row at each range's ends), and on a machine of four
  sequencers; the random loops of 11.3; the cold-boot replay of
  11.5; and, on the rig, the random loops on a gang of two beside two
  halted cores. The pair runs with `seq-idle-skip` on and off in both
  runs, so that active skipping is compared alone and beside idle
  skipping.
- **Posted and synchronous input-FIFO writes** (plan Stage 3, criterion
  5), on the machine:
  - *The two runs.* One script of accesses runs twice, each time on a
    fresh machine from `machine_create_unbegun()` (section 7.3) and a
    stream with the native API's route and times and posting on. Run A
    posts each input-FIFO write the script marks, within the credit,
    through the funnel's posting path (`design-frontend.md` §6.5, steps
    4 and 6). Run B sends each such write synchronously through the
    funnel's stand-in for a posted write, which replay's synchronous
    transform uses (`design-frontend.md` §5.3). No public call posts a
    write: the pair reaches the posting path only through the funnel.
  - *What must agree.* Every other reply, each stand-in's status and
    completion against the posted write's stamp, every stop, the
    machine stop record, the inference record and the canonical state
    digest after every access must be equal, and run A's recording must
    replay synchronously without a divergence.
  - *A posting stop.* Where run A ends in the posting stop at a write,
    the runs are compared up to that write, and run B's write there must
    lose its word or fail to complete at its stamp with `FE_OK`, the
    case the stop names (`design-frontend.md` §6.5, step 6). The replay
    of such a recording diverges at its END, as it must.
  - *Scripts.* Random pushes, HSTAT and CSR reads, pops and resets
    against `IF-TO-OF-FOREVER` and against a core that pops nothing, so
    that posted writes also meet a full FIFO and a core in reset.
- **The native loader and `coldboot-paris`**: the final control-store
  digest for each known image (design §12.1; `design-frontend.md`'s
  `coldboot-download` scenario).

### 11.5 Tests with the recovered files

These read the user's files through the environment variables the
existing tool tests use (`CM2_RUNTIME_DIR`, `CM2_CMSS61_F6104_DIR`;
`design-microword.md` section 11.5) and are skipped with a message when
they are unset. Each cites its source:

- `cm2-emu boot` loads each known image in each layout, and the content
  hash identifies the build, with each address-13 variant (plan Stage 3
  criterion 1); on a machine of four sequencers every core's store has
  the same digest and each core's register 2 holds its own ID. Every
  register write after the set-up write of step 2 completes with `FE_OK`
  at its stamp, with no HBUS expiry. With the strict switch the boot
  ends at a `strict-inference` stop before the download completes,
  returning `CM2_OK` with `*identity` zeroed and the run stopped, and
  `cm2-emu boot -I` prints the stop record and exits 1.
- `cm2-assets -K` on each known image marks the jump to 16 as written
  in each layout, and the marked line's digest equals the layout digest
  `cm2-dis -H` computes by its own path (section 7.6).
- Started as the loader starts it, the core runs from address 0 into
  the dispatch cycle's wait (manual §10.3); the test names
  `seq-start-at-zero` (criterion 2).
- After host trap 6, or after the one-word macroinstruction that enters
  it, `IF-TO-OF-FOREVER` returns every input word on the output FIFO, in
  order and unchanged, with fewer than 512 words outstanding. The
  expectation rests on the routine's source and its decoded words
  (research survey §28, finding 3; criterion 3).
- A CMIS instruction changes processor memory as the CMIS manual
  specifies, citing the page (criterion 4). The test loads a two-step
  IMP, the CMIS routine and then IMP-EXIT, with IMP-LOAD-SRAM-INTERNAL,
  sets its registers with IMP-RECEIVE-<register> and runs it with
  EXECUTE-IMP. It takes the step words from the loaded image's symbol
  file for the layout loaded and never writes them into the test
  (manual §13.5, §14.1). Without cold boot, it first sets the bound
  registers of the user and scratch windows (section 6.7), %IMP-SP and
  the chip offset at scratch location 941. The instruction is
  CMIS-WRITE-CHIP-SLICE-%P3-%A3 [CMIS p. 21]. Its expectation names
  `loadi-bit-order`, and its claim that the other sections' memory
  stays unchanged follows BETA's LOADI, which loads the C latch from
  memory (manual §4.3, §14.3).
- Cold boot's memory probe returns 0x40, 0x100 and 0x400 on memories of
  65,536, 262,144 and 1,048,576 bits (manual §16.4; section 6.16).
- The image counts of section 12 that a stop's safety rests on: no test
  of RAM31, every test of RAM0 after a down shift, no read of the
  diagnostics register, and no word that both loads and steps the
  scratch counter, loads and shifts the shift register, or loads and
  clears the performance monitor; and the count section 6.4's statement
  that cold boot records no `io-ready-always` rests on, no test of the
  I/O ready line in a routine cold boot issues. TMC's diagnostic
  microcode is not counted here.
  Its census is research survey §33, finding 1, and reading it needs
  the compiled files' structures, which no cm2 tool parses.
- The blinking display's address scan after `cm2-emu boot` with
  dispatch cycle 15 and the scratch words cold boot writes, on memory
  that holds nothing, on 8,192 processors: the active-skipping pair of
  section 11.4 over 50 modeled ms, and the skip results, which must
  show the shapes and counts research survey §65 records (findings 2
  to 4) and section 6.17's worked example derives: periods of 25
  slots, 8 slots computed for each period applied, register 39 advanced
  by the periods applied, and no light changed. It runs on the rig, set
  up through the restore from the state of a machine
  `cm2_machine_boot()` booted, as rigs are
  set up (section 11.2, "The restore"), so that it reads the skip
  results the rig's loop receives (section 7.1); it writes no word
  address into the tree.
- `tests/test_coldboot_replay.c` replays cold boot with
  `seq-active-skip` and `array-quiet-repeat` among the fast paths its
  sets toggle, so every set reaches the table's end at the same cycle
  and time with the same answers and inference record.

### 11.6 Fuzzing

The sequencer's fuzzing takes a control-store fragment, written at
random addresses with random words, defined or not, and a script of host
operations with stamps: pushes, pops, register writes and reads, resets,
RUN, trap requests, UCCSD downloads and, on two and four cores, R0
writes from several hosts. It runs at both levels of section 11.4,
each with a microcycle limit: `tests/fuzz/fuzz_machine.c` on machines
of one, two and four sequencers through the funnel, and
`tests/fuzz/fuzz_seq.c` on the rig with one, two and four cores, where
the R0 writes regroup the cores. `fuzz_seq.c` drives the rig through
its advance loop (`tests/support/seq_loops.c`), whose slots pass the
loop watcher and whose advance calls `seq_skip_apply()`, as
`machine_advance()` does on the machine. Its slot driver,
`seq_fixture_slot()` in `tests/support/seq_fixture.c`, calls
`seq_slot_batch()` directly and reaches neither, so on its own it
fuzzes the slot but no skipping. The property is plan Stage 3's
criterion 6: no sanitizer report and no crash, only modeled conditions
and stops. Each input also runs with `seq-run-ahead` and
`seq-idle-skip` off, and the two runs must agree. On the machine, each
input runs once more with its input-FIFO writes posted within the
credit, through the posting pair's harness and under its comparison
(section 11.4).

Each input also runs with `seq-active-skip` on and off, and with
`array-quiet-repeat` off. The fragments' generator favours loops of
LOADB, LOADA and STORE cycles over rows it fills alike, so that the
audit, the evaluation and the row match meet random words, and each
target's corpus holds seeds whose fragments are such quiet loops, the
scan's shape among them. The replay of every such seed with every fast
path must apply at least one active period, read on the rig from the
skip results and on the machine from `machine_active_periods_skipped()`,
the count beside `machine_periods_skipped()`, which the machine pairs
read for idle skipping. A seed that no longer reaches active skipping
then fails `make check` instead of passing by never skipping.

`tests/fuzz/fuzz_seq_restore.c` feeds `seq_restore_state()` on a fresh
machine of one, two or four cores, each with a scratch RAM of 16 words.
Its input is the saved form with the control stores left out, which the
target fills with zero words: a store's 1 MiB form refuses nothing, any
four 32-bit words being a word, and no seed should carry it. An option
byte selects the number of cores, a pending timing record other than
the reset word's, strict mode, and whether the input is a valid seed. A
refused form must fail with `CM2_ERR_INVALID` and a diagnostic and leave
the state as `seq_create()` made it; an accepted one must save back to
the same bytes and then run a few slots without a failure; and in the
replay of the corpus a valid seed must be accepted.
`tests/fuzz/make-seq-corpus.rb` writes its seeds, one for each refusal,
some of them on the last core of a larger machine, and valid forms on
each machine size.

### 11.7 Sanitizers

The suite and the fuzz corpus run under `make check-asan`, with
allocations that may fail exercising `seq_create()`'s cleanup, the
active summary's buffers among its allocations, and under
`make check-ubsan` for the ALU, the shifts, the closed forms and active
skipping's time bound. The
sequencer runs on one thread; `make check-tsan` covers the array's
shards that a drain starts while the sequencer waits.

## 12. Performance

**Cost model.** A slot costs, per running core, one fetch of a decoded
word, the eighteen steps of section 6.1 with their table lookups, the
commit of the delta, and formation; per slot, the in-step comparison of
each group of two or more, one call of the cost model and one issue to
the array. The array's execution, about 345 ns a bundle at 8,192
processors and about 2 µs at 65,536 on one thread, a projected 0.8 µs
there on eight shards (`design-array.md` §12.1; host measurements §21),
dominates active code. The
interpreter dominates only where the array idles, which is where idle
skipping removes the slots altogether. Each number is given with its
kind:

- **Formation, one section:** 4.1-5.4 ns. *Measured:* host
  measurements §4, through `design-microword.md` §12.
- **Decoding a word, with `microword-predecode` off:** 20.0-21.4 ns.
  *Measured,* same record.
- **The decoded word:** 104 bytes. *Measured,* same record.
- **The store's digest at a start:** 0.43 ms. *Measured,* same record.
- **The cost model's slot function:** 5 ns. *Budget:*
  `design-timing.md` §12.
- **The interpreter's step, per core:** 25 ns (N3). *Budget, from an
  estimate:* a few dozen to a hundred host instructions (design §13) at
  about four a nanosecond. A profile of the blinking display's scan
  puts `seq_compute()` at about 73 ns a slot, about 60 ns without
  formation (research survey §65, finding 6), which `seq-step` confirms
  or refutes (`TODO.md`).
- **The in-step comparison of a group:** ten lines per member. *Estimate
  from the list's length;* a few nanoseconds per slot of a gang, small
  beside one core's step.
- **An idle modeled second of the blinking display:** at most 150 ms
  on one sequencer and 0.5 s on four (N3), over memory that holds zero.
  *Budget,* the project owner's, set against the estimates below: the
  period advance's 5 ms per modeled second for the counted waits
  (`design-timing.md` §12), about 1,000 yields' checks of the summary,
  and the scans between planes with active skipping on.

**Active skipping.** Its cost per skipped period is the evaluation of
section 6.17, a few slots' `seq_compute()` and comparisons and two row
matches, against the stepped period's 25 slots of interpreter,
formation, cost model and array. The numbers, each with its kind:

- **A stepped slot of the display's address scan:** 388 to 396 ns on
  8,192 processors and one sequencer, 652 ns on 32,768 and two,
  1,174 to 1,266 ns on 65,536 and four. *Measured:* research survey
  §65, finding 5: one run each, Apple M4 Max, Apple clang 21.0.0,
  `-O2 -g`, one-minute load averages 6.5 to 8.8, memory that holds
  nothing, idle skipping and run-ahead on.
- **The interpreter's share of that slot:** `seq_compute()` 18.7% on
  one sequencer, about 73 ns. *Measured:* the same record, finding 6,
  one `sample(1)` profile.
- **A stepped period of the scan:** 25 slots, 9.7 to 9.9 µs on one
  sequencer and 29 to 32 µs on four. *Derived:* 25 times the slot.
- **The scans in an idle modeled second:** 1.45 to 1.64 million stepped
  slots, 0.56 to 0.65 s of host time on one sequencer and 1.70 to 2.1 s
  on four. *Estimate:* the slots are measured in the cold-boot replays
  of host measurements §18, and the product with the slot cost is
  research survey §65, finding 7.
- **The passes active skipping covers:** nearly all of those slots.
  *Inference* from the display's arithmetic, which matches the replays'
  measured rate: a rotation of the scan crosses the self-address
  field's L rows (13, 15 and 16 on 8,192, 32,768 and 65,536
  processors), each shown after one counted wait of 360,000 slots,
  53.3 ms, and then the 64,000 rows of user memory, which hold zero
  after cold boot, in one scan of 64,000 passes of 25 slots at 4.296 µs
  (finding 4), 0.275 s. Those passes step 1.6 million slots in each
  rotation of L × 53.3 ms + 0.275 s: 1.65, 1.49 and 1.42 million slots a
  modeled second, against the measured 1.45 to 1.64 million. The other
  stepped slots, the shows and the counted waits' logged and
  straddling periods, are a few thousand a modeled second
  (*estimate*). A machine whose user memory holds data gains less:
  rows that differ between processors end a scan early, which leaves
  fewer slots to skip and as few to step, and rows of ones are stepped
  (section 6.17).
- **A skipped period of the scan:** about 1.25 to 1.7 µs on one
  sequencer and 4.8 to 6.3 µs on four. *Estimate,* from the worked
  example of section 6.17. The evaluation: 8 computed slots, each, per
  core, one `seq_compute()` at the measured 73 ns plus 35 to 70 ns for
  the samples check, the patching and the two comparisons (about 1 KiB
  of core and effects record, compared member by member at tens of
  bytes a nanosecond); 2 row matches, each comparing two rows of 1 KiB
  per section on one sequencer, 2 KiB on four, at 30 to 100 ns; 17
  slots taken from the log at a few nanoseconds a core. The cost model's
  period advance: a scan period is longer than half the refresh
  interval, so the advance makes 12 to 27 slot calls for each period it
  applies (*estimate*, `design-timing.md` §6.5, its cost), at about 6 ns
  each (finding 6's 1.5% of a slot), about 0.1 to 0.2 µs. And, shared
  among the about 230 periods of a modeled millisecond, the logged
  period, stepped under the audit, and the period that straddles the
  yield.
- **An idle modeled second with active skipping:** about 80 to 120 ms
  on one sequencer and 0.29 to 0.42 s on four, within N3; stepping the
  scans costs about 5 to 7 times as much on one sequencer and 4.5 to
  6.5 times as much on four. *Estimate:* 58,000 to 65,600 periods (the
  stepped slots above over 25) at the skipped period's cost, plus about
  10 ms for the counted waits' skips and the passes stepped at range
  boundaries and shows. Each ratio's range spans the stepped slot's
  measured costs and the skipped period's estimated costs at either end
  of the slot counts. On four sequencers the evaluation's
  `seq_compute()` calls, one per core, are about two thirds of the cost
  (section 16.3, question 4). The estimate holds at the front end's
  quantum of 1 ms (`design-timing.md` §6.8): each advance pays a logged
  period and a straddling period, about 20 to 25 µs on one sequencer
  and 60 to 90 µs on four (*estimate*, from the stepped period), so a
  quantum of q ms, the documented remedy should plan gate FR fail, adds
  that cost over q to each modeled millisecond, and a quantum far below
  1 ms would take the idle second past N3.
- **What a guest sees.** A guest yields every modeled millisecond and
  waits for cm2 (`design-timing.md` §6.8), so the idle machine's host
  cost per modeled second bounds the guest's speed: beside an idle gang
  of four the guest runs at about half of real time or less while the
  scans are stepped, and close to real time with them skipped, given
  QEMU's own share of under 0.7 s a modeled second. *Estimate* from the
  numbers above and the replays' full-system times in host measurements
  §18.

**Where active skipping does not apply.** With `seq-active-skip` on,
every head the back-off allows and named where every running core
branched back is logged under an audit, active loops included
(section 6.17, "What a refused attempt costs"):

- **A refused attempt:** the drain at the audit's start, which only
  moves work, and the bundles up to the first refusal, each drained at
  the end of its slot on the serial path: about one to three bundles for
  a loop that stores, none past the first effect for a loop that pops
  or pushes a FIFO. *Estimate:* about 0.2 to 0.5 µs on 8,192
  processors, a serial bundle costing about the three fifths of a
  stepped scan slot that the array's issue, decode and execution take
  (finding 6), and about 1 to 3 µs on 65,536 processors on four, where
  the bundles also lose the shards' parallel execution.
- **Attempts:** about log2 N + 1 over the first N passes at a head,
  and one per 65,536 passes after sixteen failures. A loop of 32 passes
  of 10 slots pays about 6 attempts against its 320 slots the first
  time it runs, about 2 to 5% more host time on 65,536 processors and
  1 to 2.5% on 8,192 (*estimate*), and less each later time while the
  back-off remembers its head; a long loop pays nothing measurable; a
  workload that cycles through more than the 8 remembered heads pays
  its first attempts again at each return.
- **Budget:** no workload of `seq-slot`, `seq-runahead-depth` or the
  cold-boot replays grows by more than 1% in host time with
  `seq-active-skip` on, and no `array-*` workload by more than 1% with
  the audit's flag tests in the installers. Section 16.1 gives the
  measure that follows a miss.

**Memory.** Per core: the raw store, 1 MiB; the decoded copy, 6.5 MiB
(65,536 words of 104 bytes); the scratch RAM, 128 KiB (16,384 words of
8 bytes); the FIFOs, 8.5 KiB (two rings of 512 words of 8 bytes, and
the output ring's 512 tag bytes); the registers, about 640 bytes. Each
core holds about 7.7 MiB, so a machine of four cores holds about
31 MiB, charged at creation (N5). The loop summary is under
10 KiB for four sections, estimated from its members' sizes, and the
active summary about 220 KiB per sequencer object, charged at creation
with the cores (section 5.7). Its lines, 128 KiB of it, serve only the
quiet repeat's reference path, which issues each copy with its lines
(`array-quiet-repeat` off); the fast path reads none. They are
allocated whatever the fast-path set, since one layout for both paths
costs under 2% of one core's memory. The sequencer adds no generated
tables beyond `design-microword.md`'s, so build time is unchanged.

**Benchmarks.** `cm2-bench` runs these workloads and reports host, OS,
compiler and version, flags, workload, fast-path set and the median of
five runs, as `design-array.md` §12.4 does. Changes to the interpreter
come with before and after numbers from them (`CLAUDE.md`):

- **`seq-step`:** the interpreter's hot path: recorded slot inputs
  (core, word, inputs) replayed through `seq_compute()` and the commit,
  with no formation, cost model or array; ns per core per slot. Streams:
  the dispatch wait, `IF-TO-OF-FOREVER`'s copy loop, cold boot's
  macroinstructions (with the user's files) and random defined words
  (without). *Baseline:* the reference step, a whole-core copy decoding
  at each fetch.
- **`seq-slot`:** whole slots on the same streams with formation, the
  cost model and the array, on 8,192 processors on one sequencer and,
  with `-g 2` and `-g 4`, on the gangs of the full-system
  configurations, 32,768 processors on two sequencers and 65,536 on
  four. *Baseline:* every fast path off.
- **`seq-runahead-depth`:** bundles between drains and the share of
  slots that drain, on floating-point workloads under the masks cold
  boot sets (design §4.2; section 6.14), and on the booted machines'
  host loops, whose recorded readings drain the queue (section 6.13):
  the copy loop on a gang drains once per host turn, every 675 bundles,
  where one sequencer drains only when the queue fills, every 4,096
  (host measurements §16.1, measured with a probe that makes this
  workload's host turns on the same machine). *Baseline:* lockstep.
- **`fe-idle-blink`:** host time for 10 s of idle modeled time after
  cold boot (`design-panel.md` §12.4), on the same three machines as
  `seq-slot`, chosen by `-g`. *Baseline:* `seq-idle-skip` off.
- **`fe-idle-scan`:** host time for 1 s of modeled time in the
  blinking display's address scan, set up as research survey §65 sets
  it up (`cm2-emu boot` with dispatch cycle 15, the scratch words cold
  boot writes, memory that holds nothing), on the same three machines;
  ns per stepped slot and µs per skipped period, with the periods
  applied and refused. *Baseline:* `seq-active-skip` off. Changes to
  active skipping or to the array's audit come with before and after
  numbers from it, from the workloads that active skipping does not
  cover, `seq-slot`, `seq-runahead-depth`, `array-lls` and
  `array-sections`, and from the cold-boot replays of host measurements
  §18, on the primary host; the latter must stay within the budget
  above.
  The probe kept with research survey §65,
  `research/activeskip/scanprobe.c`, reproduces the setup outside the
  suite.

**The counts of the decoded image.** Sections 6.2, 6.3, 6.4, 6.9 and
6.15 rest on these counts over the primary layout of the CMOST 6.1.04
image `microcode-cm2/paris-ucode.cs` (SHA-256 `d7186c7e333c176e...`),
60,812 mapped words, with its symbol file `paris-ucode.mis` (SHA-256
`92db8e6286ebc200...`). Research survey §27 records them under the
finding numbers given, and §32 the two counts that cite it, each with
the script that took them, the decoder and field table it loads, the
host and the tools:

- **Self-loops on IFOR: 153** (finding 1). A CJP to its own address on
  condition 5 (no CJV is one); all 153 have INVT-BR set and loop while
  IFOR is false.
- **Self-loops on the I/O ready line: 142** (finding 1). The same on
  condition 4, inverted the same way.
- **Self-loops on condition 6: 111** (finding 1). The same on condition
  6, the Nexus's report that the output FIFOs are half full, none
  inverted.
- **Self-loops on the zero status: 8** (finding 1). The same on
  condition 8. All eight count a register down (ZB, SUBR, a zero carry
  in, RAMF) and shift the shift register (ENC-FLD-B SHIFT), looping
  while the result is not zero; none issues an operation. The word two
  before each loads the shift register and selects it as the global
  output (GLOBAL-OUT-SR), and the word after selects the processors
  again, so the loops pass the shift register round the gang through
  the global path, taking in the global the Nexus returns; they do not
  sample the processors.
- **Self-loops on the time-sharing request: 2** (finding 1). The same on
  condition 14, both in the FIFO-drain handler.
- **RPCT self-loops issuing no array operation: 46** (finding 2). SEQ-I
  RPCT to its own address with OP, WE-CNTL, the cube and I/O controls
  zero and no ENC-FLD-A or ENC-FLD-B code that reaches the array: a
  field-level stand-in for the array's idle test.
- **Tests of RAM31: 0** (finding 3). A word whose condition 12 can be
  tested.
- **Tests of RAM0: 4** (finding 3). Condition 13; every predecessor of
  all four, by fall-through or literal branch, shifts the register file
  down.
- **Tests of the I/O ready line: 433** (finding 4). Condition 4, in 30
  routines, every one an I/O or framebuffer routine of the symbol file;
  condition 11 is never tested.
- **Words reached from cold boot's I/O macroinstruction: 38** (finding
  4). From IO-WRITE-REGISTER-INTERNAL's entries by static successors,
  calls included: none tests condition 4 or 11, and none transfers
  through the dispatch register or the counter.
- **Loads of the time-sharing register: 23** (finding 5). YBUS-DEST-SEL
  TIME-SHARE: 17 put the same bits on the D and Y buses; six compute
  0 AND Q onto the Y bus while the D bus carries the input FIFO's head
  (section 6.2).
- **The blinking routines' counted waits: 2** (finding 6).
  Three words of BLINK-LIGHTS and two of BLINK-LIGHTS-WITH-SYNCH, each
  reached by falling through the words that load its counting register,
  37 or 4, from the scratch RAM (section 6.9).
- **Reads of the diagnostics register: 0** (finding 8). A word whose
  DBUS-SRC-SEL is 13.
- **Words that load the scratch counter and step it: 0** (finding 9).
  YBUS-DEST-SEL COUNTER with ENC-FLD-A INC-COUNTER or DEC-COUNTER.
- **Words that load the shift register and shift it: 0** (§32,
  findings 1 and 2). YBUS-DEST-SEL SR with ENC-FLD-B SHIFT; 212 words
  load the register from the Y bus and 433 shift it.
- **Words that load the performance monitor's count and clear it: 0**
  (§32, findings 1 and 2). YBUS-DEST-SEL PM-LOW or PM-HI with ENC-FLD-A
  CLEAR-PERFORMANCE-MONITOR; 18 words load the count and 2 clear it.

Research survey §32 also finds none of the three pairs in the alternate
layout or anywhere in the pool, and none in the tape 2 build, ARC612's
image, the CM-200 image or the band's own control store.

The counts are facts about the image. When the decoder or the field
table changes, the record's script takes them again and a dated record
reports the result (`docs/research-methods.md`).

## 13. Portability

The sequencer is C17 over `<stdint.h>` and `<stdbool.h>`: no platform
call, no thread, no floating point, no `__int128` and no compiler
extension (N7). The closed forms of section 6.9 compute modulo 2^32 in
64-bit unsigned arithmetic, and no value depends on byte order: words
are arrays of `uint32_t`, and the image parser reads its little-endian
file explicitly (`design-microword.md` §6.6). The digest uses
`cm2_sha256()`, whose hardware path is the fast path `sha256-hw` behind
the platform layer. The import check holds `src/seq/` to the C library,
libcm2's own headers and nothing from `src/platform/`, so the Linux
port needs no change here.

## 14. Dependencies

No new dependency. The sequencer uses libcm2's own decoder, parsers,
budget, fast-path and inference registries, the cost model and the
array.

## 15. Alternatives considered

**Host operations inside a slot, with reservations.** Let a FEBI push
and a microword's pop meet on one edge, resolve them jointly, and
reserve capacity at preparation so that a canceled transfer releases
it. That needs a rule for the edge that no source gives, a reservation
that a canceled transfer must undo, and a list of the operations a slot
can perform against the reservation. The access cut puts every host
operation between slots (`design-timing.md` §6.6), so there is no edge
and nothing to reserve; preparation can then be pure.

**Effects visible at the slot's end.** Stamp a slot's FIFO changes and
its FEBI sampling with the time the slot ends, when the next word's
clock edge falls. Under the access cut a slot that begins before an
access runs whole, so an access at T can already see the changes of a
slot that ends after T; a sampling boundary stamped at that end would
lie after an access that observed its cause, and an interrupt request
would rise after the status read that shows it. Stamping with the start
keeps every observer on one side of the slot, and visibility from the
first whole nanosecond after the start keeps a waiting transfer's
completion equal to a fresh access's (section 6.12).

**An enumerated list of the ALU output's exits.** Decide a loop's
eligibility from a list of the paths by which the ALU's result can
leave the datapath, the destinations, MADDR and the encoded controls
among them, and a list of what each word may read. Each review of such
lists adds a path, and a field the table gains is admitted silently. The
read sets derived from the field table's attributes, and an allowlist
whose default is "must decode to 0", make an omission step a loop,
never skip it wrongly (section 6.9).

**A summary kept across slots off its log.** Keep a summary across
slots that leave its log, and apply it whenever the cores return to its
head and the head re-check passes. The memories, outside the
environment, can change between applications without a host
operation: a loop that tests condition 6 sees the output FIFO's count,
which outer code can change by pushing. Comparing the memories would
read at least the 128 KiB of scratch RAM per core at each application.
The lifetime of section 5.7 makes that comparison unnecessary: a
summary ends at the first slot off its log, so the memories are those
the observed period read, and the head re-check compares only the
environment.

**A maintained epoch.** Keep a count in the sequencer that every slot,
skip, host commit and R0 commit advances, and compare it at the commit.
Each operation that changes the sequencer joins that list, and one that
forgets weakens the commit-once check without failing a test. The epoch
of section 7.2 is the sum of two counts that exist for other reasons,
the next slot's start and the host generation, and every change of
committed state advances one of them.

**Idle skipping by fixed points only.** Skip only loops whose state
repeats exactly, as design §8.3's examples do, and step counted waits.
The blinking display's wait then costs every one of its slots, about
6,750 a modeled millisecond, whether or not anyone watches
(`design-panel.md` §6.7). Counted waits are what an idle cold-booted
machine does, so the closed form for one counting register pays for
itself.

**Idle skipping by state hashing.** Hash the whole machine state every
slot and skip when a hash repeats. A counted wait never repeats, since
its counter changes every period, and hashing 640 bytes per core per
slot costs more than the step it would save in active code.

**Recognizing known wait routines.** Match the addresses of known wait
loops and advance them natively. That is a native reimplementation of
microcode (design D4), would pair routines with behavior in cm2's tree,
and breaks when a guest loads another build. The eligibility test of
section 6.9 recognizes the shape from the effects record instead.

**Unbounded run-ahead with rollback.** Run ahead past bundles marked
`may_stop` and roll the cores back to a checkpoint when the array
stops. Rollback needs checkpoints of every core, FIFO and scratch write
since the bundle, and a stop's sequencer state would depend on how far
the run went until restored. Draining at each marked bundle keeps the
cores where lockstep leaves them by construction, at a cost
`seq-runahead-depth` measures.

**MADDR as an address, with the code in the record.** Carry the address
the ALU computed and the memory-size code, and let the array rearrange.
The boards receive the twenty lines and nothing else, and the matrix
boards' configuration memory and the I/O boards decode those same
lines, so every reader would have to repeat the rearrangement; carrying
the lines puts it in the one place the board does it (section 6.7).

**Recording host-access inferences in the sequencer.** Let the
sequencer's host functions call the array's recorder at the access.
They would need the recorder and the strict-mode switch, and the FEBI
would record the same access's other readings separately. Returning
provenance with the prepared operation gives the FEBI, which performs
the access, every reading it rests on, and leaves the sequencer with no
way to record at all (invariant S7).

**Cheaper stepped slots instead of active skipping.** Leave the scans
stepped and cut what a stepped slot costs: cache the array's decoded
cycles under the record without its MADDR lines, which the scan's
words issue in 6 distinct forms (research survey §65, finding 4), and
compute a gang's cores once where their words and inputs agree. The
array's decode is 30.4% of a scan slot, but the array's decode memo
(`design-array.md` §6.18) replaces only `decode_cycle()`, 16.0%: the
grouping, the selections and the marks, which read array state in
part, stay at issue (finding 6). On one sequencer the memo saves about
a tenth of a scan slot (*estimate*: 16.0% of a 388 ns slot is about 62
ns, less a hit of 15 to 25 ns). Computing a gang's cores once saves
about an eighth of a gang slot on four sequencers (*estimate*: the
interpreter's 25% halved; on one sequencer, at 18.7%, there is nothing
to share; `TODO.md`). Active skipping gains 4.5 to 7 times
(section 12). With both cuts, an idle gang of four would still cost
about 1.4 to 1.8 host seconds a modeled second (*estimate*: finding
7's 1.70 to 2.1 less about 15%, the shared cores' eighth and the
memo's one decode a bundle, about 3% of a gang slot of about 1.2 µs).
Both help every stepped workload and remain worth doing, beside active
skipping rather than instead of it.

**Closed forms of the scan.** Derive from the words how the varying
register flows, an increment by a constant and compares with bounds,
and compute in one step the first period whose compares change or whose
row differs, asking each engine for the first row of a range that
differs from a given one. It needs an allowlist of ALU functions and a
model of each compare as an interval, the enumerated list of what a
word may do that section 6.9's read sets avoid, and a bulk row query on
each engine; and it saves, beyond active skipping, about 60 to 100 ms
an idle modeled second on one sequencer and 0.3 to 0.4 s on four
(*estimate*, section 12). N3 does not ask for that, and a guest sees it
only where active skipping leaves it short of real time.

**An audit that compares a window's end with its start.** Let each
installer log the first old value of every element it changes in a
window, and decide quiet at the window's end by comparing each logged
element with its value then, so that a window that changes an element
and changes it back is quiet. It would cover the scan's passes over
rows of ones (section 6.17). The log is bounded by a window's writes,
but it adds a second rule beside the per-commit comparison, and a row
of ones in every processor is a case the cold-boot replays almost never
meet (section 12).

**Every slot of a further period computed.** Run `seq_compute()` on all
of a further period's slots instead of those that read a varying
register or meet different lines. The argument shrinks to "each slot is
the reference computation", but a scan period computes 25 slots instead
of 8, about three times the evaluation's cost, and the rule that picks
the slots is a test of read sets idle skipping already derives.

**Copies issued for real.** Let the array execute every bundle of a
skipped period and skip only the sequencer's slots, which needs neither
the audit nor the quiet repeat. The array's issue, decode and execution
are about three fifths of a stepped scan slot (finding 6), so the gain
stays under two times; and a sample that differs would end a period
part way, after its bundles were issued, which the cost model's period
advance cannot express.

**A state digest instead of the audit.** Compare the array's canonical
digest without memory before and after the observed period. The walk
reads every processor's latches and flags at every log, a cost of the
order of the periods it saves on four sequencers (*estimate*), a digest
shows equality only with high probability, and memory writes still
need the write funnel. The audit sees only what the period changes, and
proves it.

**Quiet decided from declarations.** Decide that a period is quiet from
the decoded cycles' declared actions, a load into a latch that holds the
loaded value, a store of the value a row holds. It is a list of action
kinds and of the state each can touch, which an action added to the
decode tables joins or escapes; the audit observes the execution the
array performed instead.

**A summary that lives across applications, or that events end.** Keep
an active summary after it applies, or end it by calls where things
happen: at each of the advance's returns, and in the array at every
call that issues, observes or restores. The state between two
applications could change in ways the log does not show: a trace sink
attached, a host commit, a restore, a changed fast-path set. Each event
would join a list of calls that must end the summary, and the advance
alone has several returns, with the rig's loop as a second driver. A
summary with one use, checked where it is used against the advance's
serial, the host generation and the array's token, needs no such list,
at the price of one logged period per application, about 3 to 5% of
the skip's cost (*estimate* from section 12: one period stepped under
the audit beside the about 230 periods of a modeled millisecond that
it lets the advance skip).

## 16. Risks and open questions

### 16.1 Risks

Each risk is given with its likelihood, its impact and its mitigation:

- **A reading of an undrawn PAL (trap logic, FIFO flags, bounds)
  differs from the 1991 board.** Medium likelihood; medium impact: a
  routine's timing or a FIFO flag the host sees differs by a slot. Each
  reading is a registry entry, marked where used, so a run names what
  it rests on; the diagnostics' expectations are pinned (section 11.5);
  recovering the PAL equations (`design-febi.md` U3) settles them.
- **Idle skipping departs from stepping in a case the eligibility
  misses.** Low likelihood; high impact: modeled time or a reply
  differs. The summary's lifetime ends it at the first slot off its log;
  the environment comparison expands its list; the read sets are
  generated from the field table, the formation hooks' view reads
  included; the allowlist's default refuses a field; the counting
  word's property test; the idle-skipping pair compares state digests
  at every FEBI access; `seq-idle-skip` has an off switch.
- **Active skipping departs from stepping.** Low likelihood; high
  impact: modeled time, a light or a reply differs. Every further
  period is evaluated with the reference computation and compared in
  full; the array's audit compares every kind of its item table where
  the kind is installed, by a rule per kind that the build requires,
  rather than trusting declarations; a summary has one use and is
  checked where it is used against the advance's serial, the host
  generation and the array's token; the active-skipping pair compares
  state, lights and lit-cycle totals at every FEBI access with the
  quiet repeat on and off; `seq-active-skip` and `array-quiet-repeat`
  have off switches, and with the second off a wrong row match fails at
  the copy.
- **The skipped period costs more than estimated.** Medium likelihood;
  medium impact: active skipping gains 2 to 3 times instead of 4.5 to
  7, and N3's budget is missed. The per-period numbers of section 12 are
  estimates built on one profile and on a guest that yields every
  modeled millisecond, whose per-advance cost a shorter quantum
  multiplies; `fe-idle-scan` measures them on the primary host, and the
  largest shares, `seq_compute()` and the row matches, are the first to
  examine.
- **Refused attempts slow workloads that active skipping does not
  cover.** Medium likelihood; medium impact: every loop head the
  back-off allows pays an audit up to its first refusal, which section
  12 estimates at 2 to 5% for short loops on 65,536 processors and
  which a workload cycling through more than eight loop heads pays
  again and again. The audit closes at its first refusal, the back-off
  spaces the attempts, and the budget of section 12 is checked with
  `seq-slot`, `seq-runahead-depth`, the `array-*` workloads and the
  cold-boot replays before and after. If a workload misses the budget,
  the log opens the audit only at a head whose previous period, logged
  without one, passed eligibility items 1 to 3, which takes the audit
  off every loop that pops, pushes or varies two registers, at the
  price of one more stepped period per summary.
- **The scans' share of an idle second differs from the replays'.**
  Medium likelihood; low impact: memory holding other data changes how
  many rows a scan crosses and how many of them hold zero, and with it
  the gain. The cold-boot replays and `fe-idle-scan` bracket it; the
  gain per covered pass does not depend on it.
- **Run-ahead drains every few slots in floating-point code.** Medium
  likelihood; medium impact: those runs lose batching.
  `seq-runahead-depth` measures it; `design-sprint-fpu.md` can narrow
  the error mark with SPRINT's reporting enable (section 6.14).
- **A pop of an empty output FIFO steps the microcode until a word
  arrives.** Medium likelihood; low impact: the pop steps every slot
  until the word arrives or its HBUS limit ends the wait, at most about
  1,434 slots under cost-model version 1 at 7 MHz (section 6.12), where
  idle skipping would cross an idle loop at once. The stepped slots are
  those stepping runs, so no result changes. The driver waits for output
  ready once and then pops every word it asked for without checking
  again (manual §12.1), so a routine that produces its words slowly
  makes the later pops wait; `cm2-bench` workloads that read the output
  FIFO show the cost.
- **The interpreter misses its 25 ns budget.** Medium likelihood: a
  profile of the blinking display's scan puts the step at about 60 ns
  without formation (research survey §65, finding 6). Low impact: the
  array dominates active code, and active skipping computes 8 slots of
  the scan's 25. `seq-step` measures it (`TODO.md`); the touched-member
  delta; plan gate G4 revisits native routines only on measurements.
- **The MADDR wiring reading is wrong for some memory size.** Low
  likelihood; medium impact: cold boot sizes memory wrongly. Manual
  §5.3's evidence; the probe tests of section 11.5; the line-18 mark.
- **A guest-loaded build with an unknown digest stops a strict run that
  would have worked.** Medium likelihood; low impact. Without the strict
  switch the run goes on with a warning naming the digest (section
  6.11); `cm2-assets -K` adds builds to the table.
- **A halted section's error latch samples during the halt on the real
  board** (`halted-section-unclocked`). Low likelihood; low impact: an
  error a halted section raises reaches status register 1 earlier than
  the model shows. The entry is recorded by the halt sample of each stop
  transition, and of each restore, that finds an error line pending, and
  marked by read-data and global samples in the first slots after a
  core runs again (section 6.13); the clock state machine's program
  settles it (`design-partitions.md` §16.2).

### 16.2 Registry entries

These are the entries this document owns in `src/core/inference.c`
(design D7). Each is marked or carried as provenance where section 6.13
or 7.2 says. Each is given with the section that applies it, what the
model assumes, the evidence and what would settle it:

- **`seq-start-at-zero`** (6.5). *Assumes:* a start after reset runs the
  reset word, a jump to 0 that empties the stack, whose uncleared fields
  change nothing: it writes no register or Q, leaves the ALU status as
  it was and issues the idle record. *Evidence:* the loader's routine
  names; SEQ-I cleared to JZ (companion §4.8, *inference, strong*); the
  other fields have no clear (companion §4.8), and no source says what
  they hold after a reset. *Settled by:* a TRAP INST PAL equation or a
  traced start.
- **`seq-branch-timing`** (6.4). *Assumes:* no delay slot; JMAP and CJV
  are plain jumps; the bank bits' rules. *Evidence:* companion §2.2,
  §2.4, §2.5. *Settled by:* the BANKSW PAL; a timed branch on a board.
- **`seq-alu-shift-ends`** (6.3). *Assumes:* shifts fill with 0; Q does
  not feed the register file's end. *Evidence:* companion §2.6; DEF5
  p. 20. *Settled by:* the shift multiplexers' wiring.
- **`seq-alu-logic-carry`** (6.3). *Assumes:* logic-function carries are
  the 2901's group terms composed by lookahead. *Evidence:* AM2901
  p. 5-8, figure 9; IDT402. *Settled by:* the 49C402A's carry equations.
- **`seq-ififo-model`** (6.6). *Assumes:* the holding register is
  refilled at each slot's commit, outside the capacity; a pop of an empty
  register is ignored; parity is checked at the refill; HSTAT's
  input-empty bit and UCSR0 bit 22, which carry GBUS IF EMPTY through
  the Nexus, equal UCSR0 bit 18 while the chips are empty and the
  register full. *Evidence:* companion §2.10; IDT7201 pp. 4, 10; SEQSCH
  sheets 1, 38; TMC's 1991 FIFO test for the prefetch, the capacity and
  bit 18 (research survey §31, finding 2). *Settled by:* the U140
  equations.
- **`seq-ofifo-model`** (6.6). *Assumes:* the half registers' rules; a
  push to full chips held as one pending word until the next host pop;
  forced parity. A load while a word is pending is the stop
  `ofifo-overrun`, not part of the reading. *Evidence:* rev-4-uwdefs;
  IDT7201 p. 4; SEQSCH sheet 3; TMC's 1991 diagnostics, which expect the
  pending word delivered (research survey §31, finding 4). *Settled by:*
  the U216 equations.
- **`seq-fifo-lines`** (6.6). *Assumes:* input ready at 256 free words;
  condition 6 true from 257 words, which TMC's branch test gives for its
  set-up through the assembler's naming rule. *Evidence:* manual §10.2,
  §8.3; SEQSCH sheets 2, 21, 38 for condition 6's sense; research survey
  §31, finding 5. *Settled by:* the U186 equations.
- **`seq-trap-model`** (6.8). *Assumes:* one-slot trap timing; the
  priority; a host request cleared in the slot that decides its vector;
  vectors 0 and 3 keeping RUN, clearing the trap enable in time for the
  taking slot's own decision and ahead of a TRAP-ENABLE in the trapped
  word, and saving, when taken, the word of the deciding slot, for
  vector 0 by the composite error the slot after the latch; host vectors
  changing neither the enable nor RUN and saving nothing; the trapped
  word's other fields executing. *Evidence:* companion §3.7, §4.7 (the
  trap diagnostic's expectations; CLR HM TRAP registered with the
  vector); DEF5 p. 18 (the priority and the host vectors); SEQSCH sheet
  22 (a registered TRAP PAL that sees every source). *Settled by:* the
  TRAP and TRAP INST PAL equations; the trap diagnostic on a board.
- **`seq-composite-error`** (6.8). *Assumes:* every latch counts into
  the composite under its mask. *Evidence:* companion §4.7. *Settled
  by:* the error PAL equations.
- **`seq-bounds-model`** (6.7). *Assumes:* words that do not load MADDR,
  those that load nothing or a bound register, are checked as MADDR
  loads are, inclusively against the bounds as committed. *Evidence:*
  manual §5.6; SEQSCH sheets 22, 30; against it for bound loads, TMC's
  MADDR diagnostic (research survey §38, finding 6). *Settled by:* the
  equations of the PALs U292 and EREGA.
- **`seq-maddr-line-18`** (6.7). *Assumes:* code 1 places p9 on line 18.
  *Evidence:* manual §5.3; research survey §23, finding 8. *Settled
  by:* the 1991 board's MADDR PALs.
- **`seq-new-page-rows`** (6.7). *Assumes:* NEW PAGE compares the row
  lines, above the installed size too. *Evidence:* manual §5.4; SEQSCH
  sheet 29; TMC's page-mode test, which expects a fault on every load
  that changes MADDR bit 10 in normal mode (research survey §33, finding
  9). *Settled by:* the new-page PAL equations.
- **`seq-time-share-from-y`** (6.2). *Assumes:* the time-sharing
  register loads from the Y bus. *Evidence:* rev-4-uwdefs, against
  SEQSCH sheet 4; six loads of the image that tell the readings apart
  and the comments of `common-ucode-uc.lisp` (research survey §27,
  finding 5; companion §2.10). *Settled by:* the 1991 board's drawing.
- **`seq-dbus-layouts`** (6.2). *Assumes:* the chip-select and the op
  and FP sources' layouts. *Evidence:* rev-4-uwdefs; DEF5 p. 6;
  companion §3.12. *Settled by:* the D-bus drivers' wiring.
- **`seq-scratch-model`** (6.2). *Assumes:* the counter's wrap; a write
  at the counter as it stood during the word, for a step or a load
  alike; forced parity. *Evidence:* IMP p. 21; companion §2.9; SEQSCH
  sheets 13 (the counter) and 14 (parity); TMC's 1991 scratch-memory
  test, which expects the write before the step for an increment, the
  14- and 16-bit widths, and the overflow and underflow latches
  (research survey §33, findings 5-7). *Settled by:* the scratch PALs
  and the counter's clock; for the wrap, a read after a step past an
  end on a board.
- **`seq-global-path`** (6.10). *Assumes:* a section's two global lines
  are ORed; the source latch. *Evidence:* manual §7.6; TMC's 1991
  global-bits test for the source latch and bit 0 on a lone sequencer
  (research survey §33, finding 3). *Settled by:* the sequencer's
  global logic.
- **`seq-stack-model`** (6.4). *Assumes:* stack full latches when a push
  leaves 33 entries. *Evidence:* SEQSCH sheets 21-22; IDT410. *Settled
  by:* the stack-full term.
- **`seq-breakpoint-hold`** (6.5). *Assumes:* the hold comes before the
  word, and the trap image shows it; a hold on the word of vector 0 or 3
  keeps the trap's image and saves none. *Evidence:* rev-4-uwdefs;
  companion §4.7; no source covers the vector case (*inference*).
  *Settled by:* the clock state machine's program; a breakpoint at
  vector 0 on a machine, read back through UCSR0 bit 9.
- **`seq-cm-error-halves`** (6.8). *Assumes:* half 0's line sets the
  lower CM error bit, half 1's the upper. *Evidence:* manual §8.5 (an
  upper and a lower bit); SEQSCH sheets 5, 38, 40-41 (two error lines
  per sequencer); `design-array.md` §6.10, `section-halves` (chip-index
  bit 9 divides a section); the pairing of lower with half 0 follows
  the names only. *Settled by:* the error register's wiring on SEQSCH
  sheet 34, traced to the backplane lines.
- **`seq-rdata-parity`** (6.8). *Assumes:* read-data parity never
  latches. *Evidence:* manual §5.7. *Settled by:* the checker's enable.
- **`seq-pm-model`** (6.2, 6.5). *Assumes:* PERF-MON codes act on the
  next slot; one count per LS edge; no count while the core runs no
  slot; a load or a clear of the count in a slot replaces that slot's
  count; the reset word leaves the mode and the one-slot count as they
  were. *Evidence:* rev-4-uwdefs; manual §9.4; `design-timing.md` §16.3;
  companion §4.8 (no clear for the field); TMC's 1991 monitor
  diagnostics (the 40-bit wrap, code 2, no count outside a sticky mode,
  the clear, page-fault counts by page mode, and a clock test that
  expects one count per 4 ticks; research survey §33, findings 8-10).
  *Settled by:* the PM clock state machine's program.
- **`seq-spare-bits`** (6.2). *Assumes:* the spare bits do nothing.
  *Evidence:* rev-4-uwdefs names them spare; on the July 1987 board
  WCS-SP-1 and WCS-SP-6 reach only the control-store parity tree
  (SEQSCH; `research/microword-fields.txt`); no source gives any a
  function. *Settled by:* a 1991 board drawing.
- **`seq-uccsd-word-order`** (7.2). *Assumes:* UCCSD carries words 0 to
  3 in order; the cursor wraps. *Evidence:* companion §6; DEF5 p. 19.
  *Settled by:* the 1987 board's write path.
- **`seq-host-registers`** (5.4, 7.2). *Assumes:* written UCSR0 bits
  read back, bits 30:29 included; UCSR0 bits 16 to 21 read 1 when their
  condition holds; UCSR1's reserved bits read 1; the bank bits of a
  running core's UCCSA read; good parity on register reads.
  *Evidence:* manual §8.5, §10.2 (the rev 4 drawing's non-inverting
  buffers, against the March 1987 definition's ready sense). *Settled
  by:* a register dump from a machine; the GBUS drivers.
- **`seq-reset-effects`** (6.5). *Assumes:* reset leaves U140 marking
  the holding register empty, while the register keeps its contents;
  reset clears the trap enable; a reset held active keeps every member
  it clears cleared, so a write to a core held in reset leaves it equal
  to its reset image. *Evidence:* SEQSCH sheets 1, 3, 4, 27 (the reset
  nets and their loads); TMC's 1991 FIFO test, whose next phase after a
  reset dispatches normally (research survey §31, finding 1). *Settled
  by:* U140's and the trap PAL's equations.
- **`seq-diagnostic-mode`** (6.5). *Assumes:* with UCSR0 bit 3 set, the
  core executes its words as with the bit clear, the array's lines it
  samples read as they would, and a word whose own record is idle sends
  the boards nothing they act on. A word whose own record the array's
  idle test finds active is the stop `diagnostic-mode`, not part of the
  reading. *Evidence:* DEF5 p. 14 (the mode forces the opcodes and
  controls sent to the boards to no-operations); TMC's 1991 sequencer
  diagnostics, which run with the bit set by default and expect the
  sequencer's own units to work (research survey §33, finding 12).
  *Settled by:* the 1991 board's equations for the mode.
- **`seq-registers-2-3`** (5.3). *Assumes:* register 2 keeps bits 10:0
  and reads them back at once, bit 11 reads 0, and bits 31:12, which no
  drawing shows driven, read 1 as UCSR1's undriven bits do; register 3
  reads 0xFFFFFFFF, the state in which bit 31 turns the EEPROM's outputs
  off and the data byte comes from the ALS652's latch. A write of
  register 3 and a write that sets register 2 bit 11, which would drive
  the sequencer EEPROM, are the stop `nvm-access`, not part of the
  reading. *Evidence:* manual §10.3 and §8.5 (the pull-ups); SEQSCH
  sheet 6, read with the ALS652's function table; TMC's hard-error
  report, which reads register 3 on every hard error and only prints it,
  and the CM User's Guide's session that completed it (research survey
  §68). *Settled by:* a real sequencer's register 3 read after power-up,
  or the ALS652's power-up state with a provenanced EEPROM dump
  (`design-febi.md` U5).

The marks of section 6.13 and the provenance bits of section 7.2 also
name entries other documents own: `page-mode-same-word`,
`next-address-every-format` and `count-every-format`,
`design-microword.md`'s; `nexus-signal-path`, `nexus-error-combine`,
`halted-section-unclocked`, `nexus-gang-read` and
`nexus-read-arbitration`, `design-partitions.md`'s.

### 16.3 Open questions

1. **Whether vectors 0 and 3 clear RUN** on the 1991 board
   (`seq-trap-model`). *Recommended:* keep RUN, which fits the 1991
   diagnostic. Settled by the TRAP PAL's equations or a run of
   `uc-traps` on a machine.
2. **Parity on register reads** (`seq-host-registers`). *Recommended:*
   good parity, recorded only when the FEBI checks it. Settled by the
   GBUS drivers' drawing, or by the driver's own use of parity
   checking.
3. **The real-time rate of the performance monitor** remains
   `design-timing.md` §16.3's first question.
4. **Whether a gang's identical cores are computed once.** The
   evaluation computes every covered core, as stepping does; computing
   one core of a gang whose words and inputs agree would cut the
   skipped period's cost on four sequencers by about half (*estimate*,
   section 12).
   *Recommended:* not in active skipping; the stepped-slot measure of
   section 15, if it is built, would serve both. Settled by
   `fe-idle-scan` on four sequencers.

## 17. References

cm2's own documents:

- [design.md](design.md): §1.2, §1.3, §1.4, §2.3, §2.4, §3, §4.1, §4.2,
  §5.2, §8, §9.2, §9.3, §9.4, §11.1, §11.2, §12.1, §13, §15 (D4, D7,
  D10, D13, D15, D17, D25).
- [design-microword.md](design-microword.md): §5.2, §5.5, §5.6, §6.3,
  §6.4, §6.5, §6.6, §6.8, §7.2-§7.7, §10, §12, §16.2, §16.3.
- [design-array.md](design-array.md): §1.3, §5.1, §5.2, §5.6, §6.10,
  §6.13, §6.14, §6.15, §6.17 (I18), §7.1, §7.2, §7.3, §7.5, §12.1,
  §12.4, §16.1, §16.3.
- [design-timing.md](design-timing.md): §1.3, §4, §5.1, §5.2, §5.3,
  §5.5, §6.1, §6.2, §6.3, §6.5, §6.6, §6.11, §7.2, §9, §12, §16.3.
- [design-febi.md](design-febi.md): §1.4, §5.1, §5.2, §5.5, §6.1-§6.3,
  §7.1-§7.3, §8.2, §10.1, §11, §16.1, §16.3 (U3, U5).
- [design-partitions.md](design-partitions.md): §1.3, §4 (M2, M6, M8),
  §5.1 to §5.6, §6.1 to §6.9, §6.11, §6.12, §7.1, §7.9, §9, §11,
  §16.2.
- [design-frontend.md](design-frontend.md): §6.5, §7.2, the
  `coldboot-download` scenario.
- [design-panel.md](design-panel.md): P6, §6.2, §6.6, §6.7, §7.2,
  §12.4, §16.2.
- `design-snapshot.md`, `design-sprint-fpu.md`, `design-matrix-board.md`
  and `design-router.md`, for the obligations named in sections 6.7,
  6.14 and 7.5.
- [plan.md](plan.md): Stage 3 and its exit criteria, gate G4.
- [cm2-manual.md](cm2-manual.md): §3.2, §3.3, §5.3, §5.4, §5.6, §5.7,
  §5.8, §7.6, §8.2, §8.5, §9.1, §9.4, §10.2, §10.3, §11.4, §12.1,
  §16.4, appendix E.
- [cm2-manual-microcode.md](cm2-manual-microcode.md), the companion:
  chapters 2 to 4 and 6, in particular §2.2-§2.11, §3.4-§3.12, §4.2,
  §4.4, §4.6-§4.8.
- [evidence-map.md](evidence-map.md): §8.1 and its note 10.
- [research-survey.md](research-survey.md): §11, §13, §16 (§16.2,
  finding 19; §16.3, finding 26), §23, §25 (findings 8 and 9), §27
  (findings 1 to 9), §65 (findings 1 to 7).
- [TODO.md](../TODO.md): the profile of a stepped slot on four
  sequencers and the item on the interpreter's step, which section 12
  and section 15 cite.
- [research-methods.md](research-methods.md), for re-taking the counts
  of section 12.
- [host-measurements.md](host-measurements.md): §4, §16.1, §18.

Historical sources, as the manual identifies them:

- [SEQSCH] TMC, CM-2 sequencer board schematics, rev 4, 1987, archive.org
  item thinkingmachines00unse_0, SHA-256
  `e6df0ee2f60df9a2fc46ef449ce6529449acf4072e4a3a24afc4b514cc4273e7`:
  sheets 1 and 3 (the FIFOs), 2, 4 (the time-sharing register), 5, 6
  (registers 2 and 3), 10, 14, 16, 20-22, 27, 29, 30, 33 (the CHIPSEL
  PAL), 34 (the error latch and the QTR PAL), 35, 38 and 40-41.
- [rev-4-uwdefs] ARC611
  `cm-optional/uc-assembler/beta/f6101/rev-4-uwdefs-ram`, the field
  documentation strings, as the companion cites it.
- [DEF5] Mahesh Ganmukhi and Jim Lalone, the micro-instruction
  definition of the Beta machine's microcontroller, `buc_uw.def5`,
  printed 27 March 1987: pp. 6, 7, 14, 18-20, 30.
- [IMP] TMC, *Internal Macroinstruction Procedures (IMPs) Reference
  Manual*, version 5.2, September 1989, pp. 19, 21.
- [IDT410] Integrated Device Technology, *IDT49C410/A 16-Bit CMOS
  Microprogram Sequencer*, DSC-9014/2, April 1990, pp. 1, 3-8.
- [IDT402] Integrated Device Technology, *IDT49C402/A/B 16-Bit CMOS
  Microprocessor Slice*, DSC-9011/2, June 1990, pp. 1, 5-8.
- [AM2901] Advanced Micro Devices, *Am2901B/Am2901C Four-Bit Bipolar
  Microprocessor Slice*, pp. 5-7, 5-8 (figure 9).
- [IDT7201] Integrated Device Technology, *IDT7200/IDT7201A CMOS
  Parallel First-In/First-Out FIFO*, DSC-2000/-, December 1987, pp. 4,
  10.
- ARC611 `etc.sun4/coldboot-paris`, the loader, by the static analysis
  and the run the manual cites (manual §10.3; research survey §11, §13).
- ARC611 `microcode-cm2/paris-ucode.cs` (SHA-256
  `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e`)
  and `paris-ucode.mis` (SHA-256
  `92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e`),
  the image and symbol file whose decoded words sections 6 and 12 cite.
- ARC61 tape 2, cm-optional
  `diagnostics/microcontroller/f6100/uc-traps.sbin4` and
  `uc-maddr.sbin4`, `paris/hardware/common/f6101/common-ucode-uc.lisp`
  and `paris/hardware/random/f6102/blinking.lisp`, as the manual and
  companion cite them.
- ARC61 tape 2, cm-optional `paris/hardware/common/f6101/blinking.lisp`
  (SHA-256
  `78edd0bf76b81d0d4379fc859979af0a072dc61f64fe70c10ccbdb9ff9d1ad2a`),
  the source of BLINK-LIGHTS and BLINK-LIGHTS-WITH-SYNCH that section
  6.17 cites as common `blinking.lisp` (research survey §65).

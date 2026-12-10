# Partitions design

A CM-2 of more than one section has one sequencer per section, and the
Nexus connects up to four front ends to those sequencers: each front end
drives a partition, which is one sequencer or a gang of two or four that
behave as one (manual §3.2, §3.3). This document specifies cm2's model
of such machines: how the Nexus routes each front end's register and
FIFO operations to its sequencers, which member's word a read returns,
how the sequencers of a gang stay in lockstep while each remains a
clocked component that computes and then commits, which signals the
Nexus combines and how, and where each section sits among the machine's
chips. The largest of them, 65,536 processors in four ganged sections
on one front end, cold boots under TMC's loader with every chip and
board sized through the gang. The document refines design §§4.1, 7 and
9.2, and it extends `design-sequencer.md` (one core per section, one
shared slot) and `design-febi.md` (the Nexus for one front end and one
sequencer) to every machine of design §9.4. The key idea is that a
partition is derived, not configured, and that a gang is kept equal
where the sources are silent: R0's write ports group the sequencers,
every host operation acts on one whole group, a read answers from the
member that holds the data, the members of a group stay in step (equal
FIFO lines, and a pending output word on all or none) or the machine
stops, and each section is clocked by its own sequencer alone. A group
of one then executes the words the single-sequencer machine executes,
by construction, its slots timed by the one clock all partitions share
(invariant M1); no FIFO line needs a rule for combining unequal values;
and a gang in lockstep is its members computing the same slot from
committed state, in any order.

Decisions every reader must know:

- **The machine is configured; partitions are derived.** The
  configuration names the machine (design §9.4): S sequencers on Nexus
  sequencer ports 0 to S − 1, sequencer x driving array section x, and U
  FEBI units, unit u cabled to Nexus host port u. Which sequencers form
  a partition, and which host drives it, follows from R0 alone, as the
  front-end software programs it (section 6.1).
- **A group is the sequencers one host writes.** Sequencers whose R0
  write ports name the same host with the disable bit clear form that
  host's group; a sequencer whose disable bit is set is a group of its
  own. The route, which holds the groups, each host's write group and
  each host's read source, is derived from committed R0 whenever R0
  changes, and is never stored in a snapshot (section 5.2).
- **Every host operation acts on one whole group.** A write reaches its
  host's group, as the documentation of the write ports says (manual
  §3.3). A read acts on the group of the sequencer the read port
  selects, and its side effects act on every member
  (`nexus-gang-read`). The sequencer resolves the group from the host
  and the route when it prepares the operation, so no caller names a
  core (section 6.3).
- **A read answers from the member that holds the data.** With the
  direct bit, the sequencer the read port names answers. Without it, a
  POP returns the word of the member whose section the oldest output
  word's quarter tag names, and a register read the lowest member's
  value (*inference* `nexus-read-arbitration`, section 6.3). The
  quarter tag is 2 bits the output FIFO keeps beside each word, naming
  the section that holds the chip or board the pushing core's chip
  select addressed; the board latches a 2-bit value from its QTR PAL
  beside each output word (SEQSCH sheets 3, 34). The 1991 cold boot
  sizes a gang through POPs without the direct bit that read chips and
  boards one section holds, so each such read must return the holder's
  value; the tag gives it by selecting the holder's word, and its path
  is drawn (research survey §52, findings 11, 12 and 16).
- **A gang stays in step at its FIFOs, or the machine stops.** The
  members of a group have equal group states at every boundary: equal
  FIFO lines, and a pending output word on every member or on none.
  Host operations keep them equal by construction; a slot that would
  leave a group's states unequal, or an R0 write that would join cores
  whose states differ, raises the modeled stop `gang-skew` before it
  commits (section 6.7). Every FIFO line the Nexus returns or reports
  is therefore a member's own, and no rule for combining unequal FIFO
  lines, which no source gives, is needed.
- **The Nexus ORs two signals.** NEXUS ERROR, with status register 1 bit
  31 and the host's exception, is the OR of the group's composite errors
  (`nexus-error-combine`), so a microword parity error traps its own
  sequencer a slot before the others, as TMC's 1986 design review says
  (DEF5 p. 30). The returned global is the OR of the group's global
  outputs (manual §7.6). Sections 6.5 and 6.6 give both.
- **One shared slot.** In every slot each running core executes one
  word (`design-sequencer.md`, "One slot, step by step"); a slot exists
  when some core runs, and lasts as long as the longest timing record
  among the cores that execute in it. Ganged sequencers are in lockstep
  by construction. Independent partitions share the slot too, which
  couples their modeled time, and with it what a host operation finds
  at a given stamp: partitions share one clock, a decision of the
  project owner (section 6.8).
- **Each section is clocked by its own sequencer.** The bundle carries a
  mask of the sections whose cores execute it. A section outside the
  mask does not change and its sense pipeline does not advance, so a
  halted, held or reset sequencer's section stands still while other
  partitions run, as the whole array does when the only sequencer halts
  (`halted-section-unclocked`, section 6.2).
- **Several front ends are FEBI units of the one modeled front end.**
  The Nexus model routes all four hosts; cm2's front end supplies them
  as FEBI units in its one access stream (design §10.2), with an
  acknowledge offered to the units in ascending unit number and one
  posting credit for all of them (section 6.13). This is the project
  owner's reading of "several front ends"; several front-end processes
  are a non-goal (section 2.3).

## 1. Context

### 1.1 The problem

`design-sequencer.md` models one sequencer as a core: one slot runs
every running core once ("One slot, step by step"), every interface
names the core it acts on, and the per-section arrays have room for four
sections ("The Nexus signals"). `design-febi.md` routes one front end to
one sequencer through the rev 3 Nexus, and leaves to this document the
topology of several units, gang routing, IACK among units and
multi-sequencer partitions (its §1.4, §9.2) and the physical chip offset
of a nonzero port (its §16.3, U10). Design §9.4 admits machines of two
and four sequencers and up to four FEBI units, and the plan's largest
target machine has 65,536 processors and four ganged sequencers (plan,
"Target machines").

A model of these machines has to say:

- what reaches which sequencer when a host writes or reads, for every
  value the software writes into R0;
- which lines the Nexus returns to each sequencer and reports to each
  host, and how it forms them;
- how the sequencers of a gang stay in step, and what happens when their
  control flow, their FIFOs or their run states differ;
- where each section sits in the machine's physical chip numbering;
- how all of it stays a set of clocked components that compute and then
  commit (design D15), so that call order changes nothing, and how it
  stays compatible with sharded execution and the engine pairs (design
  §5.5, §12.1) and with gate G5's baseline (plan, gate G5).

The sources settle little of it. That ganged sequencers run in lockstep
is an inference (manual §3.2). The write ports' meaning is documented
and corroborated (manual §3.3; evidence map §2), and the 1991 loader's
use of both kinds of port is read from its code (research survey §52).
How the Nexus forms the lines it returns and what keeps ganged
sequencers in step are undocumented (manual §22, questions 6, 9 and
18). How it picks the member that answers a read without the direct
bit is not drawn either; the sequencer board draws one part of a path
that could decide it, a 2-bit value stored beside each output word and
driven towards the Nexus (manual §5.8). This document gives each gap a
labelled reading or a modeled stop, and names the research that would
settle it.

### 1.2 Where it sits

| Concern | Owner |
|---|---|
| route, fan-out of host operations, the gang's FIFO invariant | this document |
| the member a read answers from, the quarter tag's meaning | this document |
| the combined error and global, the clocked mask's meaning | this document |
| topology, section placement, several FEBI units | this document |
| a core's registers, FIFOs and the tag's storage, traps, slot phases | `design-sequencer.md` |
| FEBI, R0-R3 storage and claims, HSTAT, credit | `design-febi.md` |
| a slot's duration and the reduction over sections | `design-timing.md` |
| the array step, sense pipelines, chip selection, shards | `design-array.md` |
| the bundle's members and formation | `design-microword.md` |
| cube wires and NEWS across sections | `design-router.md` |
| the guest's CM configuration files | `design-frontend.md` |

Section 7 lists what each of those documents takes from this one.

### 1.3 Terms

- **Machine:** the configured CM-2: S sequencers, S sections, U FEBI
  units and one Nexus. S is 1, 2 or 4; U is 1 to 4 (design §9.4).
- **Core:** cm2's model of one sequencer (`design-sequencer.md`,
  "Terms"). Core x models the sequencer on Nexus sequencer port x.
- **Section:** the processors one sequencer drives; section x is core
  x's (`design-array.md` §1.3).
- **Running:** a core is running when it is neither halted, nor held at
  a breakpoint, nor held in reset (`design-sequencer.md`, "Reset, RUN,
  the reset word, breakpoints").
- **Host:** a Nexus host port, 0 to 3, and the FEBI unit cabled to it.
  A host port with no unit is an absent host.
- **Write port, read port:** R0's 3-bit field per sequencer x, naming
  the host whose writes reach x and a disable bit, and R0's 3-bit field
  per host h, naming the sequencer h reads and a direct bit (manual
  §3.3).
- **Group:** the sequencers whose write ports name the same host with
  the disable bit clear; a sequencer whose disable bit is set forms a
  group alone. Every sequencer is in exactly one group. G(x) is x's.
- **Write group W(h):** host h's group, possibly empty.
- **Read source r(h):** the sequencer whose group host h's reads act on
  and whose output lines host h sees. When host h's read port has the
  direct bit set, r(h) is the sequencer the port names, or none when
  the machine lacks that sequencer. When the bit is clear, r(h) is the
  lowest-numbered member of W(h), or none when W(h) is empty.
- **Read group:** G(r(h)), the group of host h's read source.
- **Quarter tag:** the 2-bit value the output FIFO keeps beside each
  word: the number of the section that holds the chip or board the
  pushing core's chip-select register addressed (section 5.4). The
  board's name for it is QTR (SEQSCH sheets 3, 34).
- **Answering member:** the member whose word or value a read returns,
  chosen by section 6.3's rule.
- **Gang:** a group of two or more sequencers; the manual's ganged
  sequencers (manual §3.2).
- **Partition:** a host's write group as a user attaches to it (manual
  §3.2).
- **Route:** the groups, write groups and read sources together, a
  function of R0 (section 5.2).
- **FIFO lines:** the FIFO members of a core's exported lines
  (`design-sequencer.md`, "The FIFOs and their interface"): the input
  FIFO's capacity and its empty, ready, half-full and full lines, and
  the output FIFO's word count and its four lines (section 5.3). The
  composite error is not among them.
- **Group state:** what a core shows its group: the values of its FIFO
  lines, and of each core field that `SEQ_GROUP_CORE_FIELDS` lists in
  `src/seq/seq_units.h` (`design-state-schema.md` §6.6). The one such
  field is `ofifo_pending_valid`, whether the core holds a pending output
  word, the word a push to full output chips leaves for the next host pop
  to move into them (`design-sequencer.md`, "The FIFOs"). The pending
  word's value does not count, as the values of the words in the chips
  do not. Its presence is no line the Nexus returns or reports.
- **In step:** a group is in step when its members' group states are
  equal.
- **Combined line:** a value the Nexus forms from several members'
  signals: NEXUS ERROR with the host's exception, and the returned
  global (section 6.4).
- **Clocked:** section s is clocked by a bundle whose mask holds bit s;
  in a slot, exactly when core s executes a word.
- **Slot:** the interval of one microcycle (`design-timing.md` §1.3).

"Manual §n" refers to [cm2-manual.md](cm2-manual.md), "companion §n" to
[cm2-manual-microcode.md](cm2-manual-microcode.md), "design §n" to
[design.md](design.md). Their citations identify the historical sources.
Paths of historical files are relative to `historical/`; no historical
file is a runtime input (CLAUDE.md; design §2.3). `design-sequencer.md`
is cited by section title.

### 1.4 What it builds on

- `design-sequencer.md`: the core and its four-phase slot ("One slot,
  step by step"); the host interface of prepare and commit, its outcomes
  and its epoch ("The FEBI interface"); the exported lines ("The FIFOs
  and their interface", "The FIFOs"); the marks and the provenance bits
  ("The sequencer's marks", "Inference marks and recording"); the trap
  timing ("Traps and error conditions"); idle skipping ("Idle
  skipping"); the Nexus signals of one sequencer ("The Nexus signals");
  the error latch ("Sense samples, the error latch and run-ahead");
  modeled stops ("Modeled stops").
- `design-febi.md`: one unit's registers, interrupt request and IACK
  (§5, §9); R0's fields, claims and the direct-read rule (§8.2); missing
  targets (§6.2, §6.3); HSTAT (§5.3); posting credit (§6.5); reset
  domains and the power-up R0 (§10.1); the disconnected image (§10.2).
- `design-frontend.md`: an access names its unit and offset (§5.1); one
  credit per session and one posting window per unit (§5.2); the
  acknowledge daisy chain (§6.1); the funnel's acknowledge and bus reset
  (§6.5).
- `design-timing.md`: the slot function (§6.2), the clock state
  machine's inputs (§6.3), the access cut and halted time (§6.6),
  several sections (§6.7).
- `design-array.md`: section records (§5.1), sense pipelines and their
  latencies (§5.6, §6.10), chip selection by physical chip address
  (§6.8), sharding (§6.13), quiescence (§6.15).
- Design decisions D7 (inference recording and modeled stops), D15
  (compute, then commit), D19 (one front-end funnel) and D22 (the array
  side is one clocked component).

### 1.5 Scope

This document covers the CM-2 with the rev 4 sequencer, the rev 3
Nexus and the Sun VME FEBI rev 2 (design §9.4), in every
`processors`/`sequencers` pair of design §9.4 and with one to four FEBI
units. Other Nexus revisions, other FEBIs, the CM-2a and the CM-200 stay
outside it, as design §9.4 and `design-febi.md` §1.4 have them.

## 2. Requirements

### 2.1 Functional

- **F1.** Every `processors`/`sequencers` pair of design §9.4, with one
  to four FEBI units, builds a machine with all its sequencers and
  sections.
- **F2.** R0's write and read ports decide, at each host operation,
  which sequencers it acts on, for every value of R0, and with a POP's
  quarter tag they decide which member answers (section 6.3).
- **F3.** Ganged sequencers run in lockstep: every running core executes
  one word in every slot, from its own state, and every record reaches
  the array in one bundle.
- **F4.** Cores whose own data send them down different paths keep
  running on those paths, each with its own records, while their group
  stays in step; a group that falls out of step at its FIFOs stops the
  machine with a message naming the cores and the line (section 6.7;
  `design-array.md` §16.3, question 2).
- **F5.** Conditions 6 and 7 and UCSR0 bits 16 to 24 and 31 read the
  core's own FIFO lines; HSTAT bits 0, 1 and 3, the posting credit and
  the outcome of a push or pop read the FIFO lines of the operation's
  group; NEXUS ERROR, status register 1 bit 31 and HSTAT bit 5 read the
  OR of the composite errors of the consumer's group (section 6.4).
- **F6.** One sequencer's error traps every member of its group whose
  traps are enabled; a parity error traps the faulty sequencer first.
- **F7.** 32 shifts with the shift register as the global source leave
  every member with the OR of all members' registers (*inference*,
  manual §7.6: the 1991 microcode relies on it, and the partitioning
  patent's global circuits OR the outputs; section 6.6).
- **F8.** The 1991 loader's port sequences work: attaching a set of
  sequencers, reading each attached sequencer in turn with the direct
  bit, and writing one sequencer at a time by moving the others' write
  ports (ARC611 `etc.sun4/coldboot-paris`, `bin.sun4/cmattach`; research
  survey §52).
- **F9.** A halted, held or reset sequencer's section does not change
  while other cores run.
- **F10.** Each section answers to its own physical chip addresses, so
  the chip-offset probe and the slice reads give each section its own
  result (`design-array.md` §6.8).
- **F11.** Up to four FEBI units, unit u on host port u in its own
  64 KB block, each with its own registers, interrupt request and
  posting window, share one access stream; an acknowledge reaches the
  requesting units in ascending unit number, a bus reset reaches every
  unit, and the stream's one credit holds in every window (section
  6.13).
- **F12.** A run records every inference of section 16.2 that a result
  rests on (design D7).
- **F13.** A 65,536-processor machine of four sequencers and one FEBI
  unit, attached whole with `cmattach -p64k`, cold boots under the 1991
  loader to the answers a healthy machine of that size gives: four
  scratch-RAM answers read directly, OFF 0, LIM 4,096 and RD 12 from the
  chip probe, every one of the 128 boards in the memory probe and the
  checks, and the banner's 65,536 processors on sequencers 0-3 (section
  6.14).

### 2.2 Non-functional

- **N1. Determinism.** Results do not depend on call order, shard count,
  run-ahead or idle skipping (design §11.1, §12.1).
- **N2. Compatibility.** A machine of one sequencer and one unit is
  exactly the machine of `design-sequencer.md` and `design-febi.md`,
  whose interfaces section 7 gives in their group form.
- **N3. Performance.** A gang in lockstep costs the array what one
  section of the gang's whole size would, because its records agree;
  independent partitions shard too, each block on its own section's
  decoded cycle; the cores add their interpreter cost (section 12).
- **N4. Memory.** Nothing beyond the cores, whose size
  `design-sequencer.md` gives ("Performance"), a route of 16 bytes, a
  few counters per core and section, and a byte per output-FIFO slot
  and one for the pending output word for the quarter tags, 513 bytes
  per core (section 12).
- **N5. Portability.** No platform API (design §2.1).
- **N6. Readability.** The standard of
  [style.md](style.md#readability-standard).

Security follows the project's posture for this subsystem, in the
user's words: "This is a fun toy, not security project". Within it,
no guest action causes host undefined behavior (design §2.4; section
10).

### 2.3 Non-goals

- **Several front-end processes.** The front-end contract is one
  access stream (design D18, D19); two QEMU guests driving one machine
  would need a deterministic merge of two streams, which is
  `design-frontend.md`'s to design if a user needs it. Several hosts
  reach the Nexus as FEBI units of the one front end.
- **Independent modeled time for independent partitions.** Partitions
  share one clock (sections 6.8, 15).
- **A gang out of step at its FIFOs.** No source says what the Nexus
  returns when a gang's FIFO lines differ; the machine stops instead,
  as it does when the members' group states differ (section 6.7).
- **Partial machines.** A configuration names a whole machine; there is
  no machine whose sequencers sit on Nexus ports other than 0 to S − 1.
- **Register 2 values other than the loader's.** On the board, register
  2's ID and configuration fields enter the CHIPSEL and QTR PALs
  (SEQSCH sheets 6, 33, 34), whose equations are not drawn. The model
  places the sections and forms the tags from the configured topology,
  as register 2 holding the loader's values gives them; another value
  is stored and read back and changes neither (section 6.9).
- **Router and NEWS behavior across sections,** including what register
  2's machine-size code enables; `design-router.md` owns it, under the
  requirements of section 7.6.
- **Timesharing beyond the microcode's handshake** and the Nexus's
  time-sharing crossings (`design-sequencer.md`, "Non-goals"; section
  6.4).
- **The Nexus's diagnostic loopback and NVRAM** (`design-febi.md` U4,
  U8).

## 3. Design overview

### 3.1 The core idea

Five facts carry the design. Each is a function of state the machine
holds for its own reasons, or a property kept where that state changes:

1. **The route** is a function of committed R0 (section 6.1). It changes
   only when a host's R0 write commits, between slots.
2. **Every group is in step** (section 6.7). Host operations keep it so
   by acting on whole groups; the two events that could break it, a slot
   and an R0 write, are checked before they commit, and stop the machine
   instead.
3. **The answering member** of a read is a function of the route and,
   for a POP without the direct bit, of the quarter tag its word carries,
   which the push took from the pushing core's own chip-select register
   (section 6.3).
4. **The combined lines,** NEXUS ERROR and the returned global, are ORs
   over one group: of committed composite errors, and of the slot's
   global outputs (sections 6.5, 6.6).
5. **The clocked mask** is a function of which cores execute in the slot,
   a core executing the reset word among them (sections 5.5, 6.2).

Nothing about a partition is configured or kept up to date by hand. A
host operation cannot reach part of a group, because the sequencer
resolves its target from the route itself; no consumer of a FIFO line
needs a combining rule, because a group's states, and so its lines, are
equal; a gang's read of a chip answers from the section that holds the
chip, because the tag and the section placement come from one section
size (invariant M8); a core cannot see another's next state, because the
ORs are built from committed state and the slot's samples; and a section
cannot be stepped by someone else's slot, because the mask comes from
its own core.

### 3.2 Diagram

```text
 FEBI unit u = host u     Nexus                  sequencer
 --------------------     ------------------     ------------------------
 fe_access() -> decode -> route = f(R0) ------>  cm2_seq_prepare(route,
                          R0 write: in step?       {..., .host = u}):
                            no: stop gang-skew     cores = W(u) or G(r(u))
                                                   answer = r(u), or for
                                                   a POP without direct
                                                   the oldest word's tag
                                                 cm2_seq_commit(): every
                                                   core of the group
 HSTAT, IRQ, credit <---- cm2_seq_host_lines(route, u): one member's
                          FIFO lines; the OR of W(u)'s errors

 slot k:  1 inputs   per group: OR of committed composite errors;
                     OR of the slot's global outputs
          2 compute  each running core, from committed state + inputs;
                     an output push stores the quarter tag of the
                     core's chip select; groups in step after the slot?
                     no: gang-skew, no sample, no commit
          3 effects  bundle {records, clocked = cores that execute,
                     groups} -> array; slot -> cost model
          4 commit   one batch: every executing core's memory effects
                     and delta
```

### 3.3 Data flow

**A write.** Host h writes the input FIFO register at time T. The
funnel advances the machine through the access cut (`design-timing.md`
§6.6); the FEBI decodes the access and prepares it with its host and the
committed route. The sequencer resolves the target, W(h), and prepares
the push on every member: the group is in step, so the members have the
same capacity, and the push is accepted when that capacity is nonzero.
The commit appends the word to every member's input chips.

**A read.** Host h reads the output FIFO register. The sequencer
resolves the source r(h) and its group G(r(h)); the members hold the
same number of words, so the pop is accepted when they hold one. The
answering member is r(h) with the direct bit and, without it, the one
section 6.3's rule names from the lowest member's oldest quarter tag.
The commit removes one word from each member and returns the answering
member's.

**A slot.** The scheduler forms, for every group with a running member,
the OR of the members' committed composite errors and, when a word needs
it, the OR of their global outputs. Each running core computes its word;
a word that pushes the output FIFO stores beside the pushed word the
quarter tag of the core's chip-select register. Before any effect is
applied, the scheduler checks that every group is still in step after
the slot; if one is not, the slot raises `gang-skew` and commits
nothing. Otherwise the bundle carries every executing core's records,
the mask of their sections and each clocked section's group; the array
steps those sections only, and the cost model times the slot from their
timing records. Every executing core commits.

**A regrouping.** Host h writes R0. The Nexus derives the route of the
written value and asks the sequencer whether its groups are in step; if
one is not, the write raises `gang-skew` and R0 keeps its value.
Otherwise the write commits, the Nexus derives the route again, and the
host generation advances, and with it the derived epoch. No core state
moves.

## 4. Invariants

**M1. A group of one is the single-sequencer machine.**
- *Statement.* A sequencer that forms a group alone behaves as the one
  sequencer of a one-sequencer machine, in two degrees:
  1. While every other core is halted, held or in reset, the two
     machines given the same host operations at the same stamps have the
     same core state, section state, replies, lines, inference record and
     modeled time.
  2. While other cores run, the core executes the same words in the
     same order, with the same samples and records, given the same host
     operations between the same pairs of its own slots: its state after
     each of its slots agrees, but for the performance monitor's count
     in real-time and refresh modes, which counts the shared slots' LS
     edges and refreshes. When its slots fall in modeled time does not
     agree: a shared slot lasts as long as the longest record among the
     cores that execute in it (section 6.8), so at a fixed host stamp
     the core may have run fewer slots, and a host operation at that
     stamp can find another state and receive another reply. That is the
     coupling of one clock for all partitions, which the project owner
     chose (section 6.8). Where the run ends can differ too, because a
     stop raised in another partition halts the whole machine.
- *Why it holds.* The OR of one value is that value, so NEXUS ERROR and
  the returned global of a group of one are its member's own, and their
  recorders, which fire only where members differ, never fire for it; a
  group of one is always in step; a host operation reaches exactly the
  group's one core, which answers every read whatever its words' quarter
  tags hold; its section is clocked exactly in the slots its core
  executes, and its sense pipeline and error latch count only those
  (section 6.11). With the other cores halted, each shared slot is timed
  by the core's own record alone, so modeled time agrees too. With them
  running, the core reads nothing of theirs but through its group's
  combined lines, which a group of one does not combine, so only the
  slots' lengths differ, and with them the shared events and the stamps
  at which its slots fall.
- *What would violate it.* A combining rule that is not the identity on
  one member; a host operation that reaches beyond a group; a section
  stepped in another core's slot; a value of the core's computation
  taken from another partition's core.
- *How it is checked.* Two differential tests of section 11.3, both
  running the same host traffic and microcode on a one-sequencer machine
  and on a four-sequencer machine whose sequencer 0 is alone in its
  group: with the other cores halted, comparing core 0, section 0, every
  reply, the inference record and modeled time; and with the other cores
  running microcode of their own and every host operation issued between
  the same pair of core 0's slots in both machines, comparing core 0
  after each of its slots (the monitor counting slots), section 0 and
  every reply.

**M2. Every host operation acts on one whole group.**
- *Statement.* Every host operation that changes a core changes every
  core of exactly one group of the committed route, by the same
  operation, and no other core.
- *Why it holds.* `cm2_seq_prepare()` is the only function that resolves
  an operation's target, and it takes the target from the committed
  route it is given (section 6.3); `cm2_seq_commit()` applies the
  prepared operation to every core of that target and to no other; the
  FEBI reaches them only through the port's table of operations,
  `cm2_seq_port_ops_t`, which the machine hands it, so no other path
  changes a core from the host side (design D19; `design-sequencer.md`,
  "The FEBI interface"). An R0 commit advances the host generation, and
  with it the derived epoch, so an operation prepared under an older
  route cannot commit.
- *What would violate it.* A host path that names one core, such as a
  native call that bypasses the funnel; a commit of an operation
  prepared before an R0 write.
- *How it is checked.* The build's import check (`tests/imports.txt`)
  makes `cm2_seq_prepare()`, `cm2_seq_commit()` and the port's table
  `seq_febi_ops` restricted names: only the sequencer's port adapter,
  `src/seq/seq_febi.o`, references the two functions, and only
  `src/core/machine.o`, which hands the table to the FEBI, references
  the table; `src/febi/` calls through `cm2_seq_port_ops_t` and names
  neither function. A property test applies random R0 values and random
  host operations and checks that, between two R0 commits, the members
  of each group have received the same sequence of operations; a unit
  test commits a preparation across an R0 write and expects
  `CM2_ERR_INTERNAL`.

**M3. Call order cannot change a slot.**
- *Statement.* A slot's result, every core's committed state, the bundle
  and the timing, does not depend on the order in which cores compute or
  groups are formed.
- *Why it holds.* A core's computation reads only committed state, its
  word and its inputs, forms every OR it uses from the members'
  committed outputs and the slot's samples, and writes only its own
  delta and effects record. The scheduler takes the samples and makes
  the error inspections after every core's first computation and before
  any second one. The in-step check reads every core's first
  computation, its delta and effects record and nothing else, and
  decides for the whole slot; effects apply in the fixed order of
  `design-sequencer.md` ("One slot, step by step"); commit applies
  deltas that touch only their own core.
- *What would violate it.* An input formed from a delta; a sample or an
  inspection taken while some cores have not finished their first
  computation; a check made while some cores are still computing.
- *How it is checked.* `design-sequencer.md` invariant S2's property
  test, extended to gangs whose members hold different data and to
  machines whose groups change between slots, computing the cores in all
  24 orders and requiring identical results, stops included.

**M4. A section changes only in bundles that clock it.**
- *Statement.* The array changes section s, its chips, memory, latches,
  parts and sense pipeline, only in bundles whose mask holds bit s; a
  slot's bundle holds bit s exactly when core s executes a word in the
  slot, the reset word included. Every latency of a sense output of
  section s, the error latch's included, counts the bundles that clock
  s.
- *Why it holds.* The scheduler builds a slot's mask from the cores that
  compute (section 6.2); a reset forms no bundle at its write and reaches
  the array only through the reset word, which its cores execute in a
  slot like any word (section 5.5); the array's step driver decodes and
  steps only the sections in the mask, and advances a section's pipeline
  and its count of clocked bundles only when the mask holds it (section
  6.11); every part is driven by decoded cycles, so a section without
  one has no action.
- *What would violate it.* A part that steps every node whatever the
  mask; a producer that sets the mask from the configuration; a pipeline
  indexed by the machine's cycle count.
- *How it is checked.* A unit test runs random bundles on a four-section
  machine with core 2 halted and requires section 2's state digest and
  pipeline to stay the same; M1's differential test.

**M5. The route is a function of committed R0.**
- *Statement.* The route is the result of `nexus_route_derive()` on
  committed R0 and the sequencer count, and nothing else writes it.
- *Why it holds.* The Nexus derives it when the machine is built, when
  it is restored and when a host's R0 write commits; R0 changes at no
  other time (`design-febi.md` §8.2, §10.1); snapshots omit the route.
- *What would violate it.* A writer of the route other than derivation;
  a restore that keeps a route not derived from the restored R0.
- *How it is checked.* An exhaustive unit test of derivation (section
  11.2); a restore test that compares the route with one derived from
  the restored R0.

**M6. Every group is in step.**
- *Statement.* At every boundary between slots and host operations, the
  members of every group of the committed route have equal group
  states: equal FIFO lines, and a pending output word on every member
  or on none.
- *Why it holds.* At creation every FIFO is empty and no core holds a
  pending word. Group states change only through the sequencer's slot
  and host commits, and groups only through route derivation (M5), so
  three events could break the invariant, and each keeps it:
  - a host operation acts on a whole group (M2), and its outcome and
    its effect on each member's group state come from its shape step, a
    pure function of the operation and that member's group state alone
    (`design-state-schema.md` §6.6); members in step therefore get the
    same outcome and the same group state after, a group POP moving a
    pending word into every member's chips or into none, and the commit
    checks each member's group state against the prediction;
  - a slot is checked before it commits: a slot that would leave a
    group's states unequal raises `gang-skew` and commits nothing
    (section 6.2);
  - an R0 write is checked before it commits: a write whose route would
    put cores with unequal states in one group raises `gang-skew` and
    leaves R0 unchanged (section 6.12).

  The pending word is in the state because the first event needs it: a
  slot that leaves one member holding a pending word and another not
  leaves their FIFO lines equal, and the next group POP would move the
  word into one member's chips and lower the other's word count. The
  words' values and quarter tags are not in it: no shape step reads
  them, and members may hold different ones, each pushing what its own
  section returned (section 6.3).

  Restore refuses a snapshot whose state breaks the invariant (section
  5.6).
- *What would violate it.* A host operation on part of a group; a shape
  step that reads more than the group state, or an effect it does not
  predict; a slot or an R0 write that commits without the check; a
  restore without it.
- *How it is checked.* A property test drives random host traffic,
  random microcode with per-section data and random R0 writes on two-
  and four-sequencer machines, checks the invariant after every slot and
  operation, and requires every stop it meets to be a `gang-skew` raised
  by the first event that would have broken it; a unit test for each of
  the two checks; the prediction check on every host operation of every
  test, and a test of each operation kind's shape step against its
  effect on single cores (`design-state-schema.md` §11.4).

**M7. Engines agree on machines of several sections.**
- *Statement.* The engine pairs of design §12.1 (sharded and
  single-thread, run-ahead and lockstep, idle skipping and stepping)
  agree bit for bit, modeled time included, with any mask and any
  difference between section records.
- *Why it holds.* Every engine skips the sections outside the mask the
  same way; the sharded engine runs each block on its own section's
  decoded cycle and leaves the blocks of unclocked sections untouched
  (section 6.11); the cores and the route are the same in every engine.
- *What would violate it.* An engine that treats an unclocked section
  as idle and steps it; a shard that runs a block on another section's
  cycle.
- *How it is checked.* The engine pairs run on two- and four-section
  machines with random masks, diverging records and two partitions
  (section 11.4).

**M8. A quarter tag names the section that holds the addressed chip.**
- *Statement.* When a core pushes an output word, the word's quarter
  tag is the number of the section that holds the chip or board the
  core's chip-select register then addresses, if the machine has that
  chip or board. The output FIFO keeps the tag beside the word until the
  word leaves. Consequently, when the members of a gang push under one
  chip-select value, a POP without the direct bit returns the word of
  the member whose section holds the addressed chip or board, if that
  member is in the group.

  The consequence needs the READs behind a word to reach one section. A
  word assembled from two READs takes the tag of the chip select as its
  push finds it. EXECUTE-READ-32 reads the chip it is given into the low
  half and the next chip into the high half (research survey §19,
  finding 11), so the chip select changes between its first READ and
  its push. Given a section's last chip, its two READs reach two
  sections: no member holds the whole word, and the tag names one of
  the two sections. Section boundaries fall at multiples of 512 chips,
  so the 1991 reads this document traces keep both chips in one
  section: the slice reads start at an even chip (research survey §19,
  finding 11), and cold boot's SPRINT read starts at chip select
  OFF + 1, one past the partition's first chip (research survey §52.1,
  finding 23).
- *Why it holds.* The tag and the placement are computed from one
  value. The array computes its chips per section, C = P/(16S), 512 or
  1,024, once at creation, and places chip c in section c / C. The
  machine's array starts at physical chip 0 (section 5.1), so physical
  addresses and the array's chip indices coincide. The sequencer takes
  C from the array at creation, through `cm2_array_section_chips()`,
  keeps its log2, and `seq_quarter_tag()` shifts the chip select right
  by it, which divides by that C, and keeps the quotient modulo 4
  (section 5.4). For a chip address, the quotient is
  the chip's section. A board's register value has bit 12 set and holds
  in bits 11:0 the board's first chip address plus a register number
  below 32; the board lies in one section, so the quotient modulo 4
  names the board's section. The push forms the tag from the pushing
  core's own chip-select register, and `seq_ofifo_push()`, the only way
  into the output chips, takes the tag with the word.
- *What would violate it.* A machine array that starts at a chip other
  than 0; a second computation of C, such as one from the configuration;
  a tag taken from register 2 or from another core's chip select; a way
  into the output chips that writes a word without its tag. A restored
  snapshot can hold tags that no push formed, which restore cannot tell
  apart, since every value it admits, 0 to 3, names a section (section
  10).
- *How it is checked.* An exhaustive unit test builds the machine of
  every pair of design §9.4 and compares, for all 8,192 chip-select
  values, the tag `seq_quarter_tag()` forms from the sequencer's C with
  the section in which `design-array.md`'s `selected_chip()` finds the
  chip or board in that machine's array, where one does; this checks
  the decode and the creation path's one value together. The FIFO tests
  of section 11.2 check that the chips and the pending word keep each
  tag; the gang probe test checks the consequence.

## 5. Data model

### 5.1 Topology

The topology is three configuration values (design §9.4): the sequencer
count S, the FEBI unit count U and the processor count P. Sequencer x
sits on Nexus sequencer port x and drives section x; FEBI unit u is
cabled to Nexus host port u. Section x holds processors x·P/S to
(x + 1)·P/S − 1, and the machine creates its array with `first_chip` 0
(`design-array.md` §7.1), so section x's chips have physical chip
addresses x·P/(16S) onward (section 6.9). The array computes the chips
per section, C = P/(16S), once at creation, and the sequencer takes the
same value from it for the quarter tag, so the tag's bits are those
above the section's chip bits (section 5.4; invariant M8):

| Pair | Section | Chips C | Section x's first chip | Tag bits |
|---|---:|---:|---|---|
| 8192/1 | 8,192 | 512 | 0 | 10:9 |
| 16384/1 | 16,384 | 1,024 | 0 | 11:10 |
| 16384/2 | 8,192 | 512 | 512x | 10:9 |
| 32768/2 | 16,384 | 1,024 | 1,024x | 11:10 |
| 32768/4 | 8,192 | 512 | 512x | 10:9 |
| 65536/4 | 16,384 | 1,024 | 1,024x | 11:10 |

That unit u sits on host port u is a choice of cabling, which no source
fixes; the 1991 software reads its port from R0 (manual §3.3) and
accepts any. The 1991 machine description lists one host per Nexus host
port and one processor count per sequencer, numbered from 0, and the
boot code looks a sequencer's count up by its Nexus sequencer port
[ARC61 tape 1, cm-required `configuration/sample-configuration.lisp`;
tape 2, cm-optional `boot/beta/f6101/boot.lisp`], so the software's
sequencer n is the one on Nexus sequencer port n, as in the topology.
The description can also leave ports empty; the model's machines fill
ports 0 to S − 1 (section 2.3).

### 5.2 The route

```c
/* The Nexus's host ports (manual 3.3). */
#define CM2_NEXUS_HOSTS	4

/*
 * What each host reaches, derived from committed R0 by
 * nexus_route_derive() (section 6.1). Bit x of a mask is sequencer x;
 * no mask names a sequencer the machine lacks.
 */
typedef struct cm2_nexus_route {
	uint8_t	group[CM2_ARRAY_MAX_SECTIONS];	/* G(x) */
	uint8_t	write_group[CM2_NEXUS_HOSTS];	/* W(h); 0: none */
	int8_t	read_source[CM2_NEXUS_HOSTS];	/* r(h); -1: none */
	bool	direct[CM2_NEXUS_HOSTS];	/* r(h) by the direct bit */
} cm2_nexus_route_t;
```

The type is declared in `src/core/internal.h`, beside `cm2_fatal()`,
because the Nexus model, the sequencer's `seq_port.h` and the scheduler
all name it, and none of them includes another's implementation header
for it; `nexus_route_derive()` stays with the Nexus model. The Nexus
model owns the route beside R0 (`design-febi.md` §3.2). It is derived
state: snapshots omit it and restore derives it (invariant M5). The
scheduler passes it, read only, to every slot, and the FEBI passes it to
every host operation's preparation and to `cm2_seq_host_lines()`. It
holds no answering member for a POP without the direct bit, which
depends on the words in the FIFOs: preparation forms that member from
the route and committed state (section 6.3). A sequencer whose write
port names an absent host with the disable bit clear belongs to that
host's write group, which no host operation reaches. A sequencer whose
disable bit is set is a group of its own, whatever host its port names;
the 1991 software parks sequencers this way (section 6.12).

### 5.3 The lines the Nexus forms

Two kinds of lines cross the Nexus (companion §2.10; SEQSCH sheet 42).

**The FIFO lines need no combining.** In a group in step (invariant M6)
the members' FIFO lines are equal. The lines the Nexus returns to a
core, which its conditions 6 and 7 and UCSR0 bits 22 to 24 and 31 read,
are therefore the core's own, and a host's lines are those of any member
of the group its operations act on; the model takes the host's input
side from the lowest member of its write group and its output side from
its read source (section 6.4). The FIFO lines are one list, which
`cm2_seq_lines_t` (`design-sequencer.md`, "The FIFOs and their
interface") and the in-step comparison both expand, so a line cannot be
added to one and missed by the other. The in-step comparison covers the
whole group state: the lines' values in list order, then the core
fields `SEQ_GROUP_CORE_FIELDS` lists, which are not lines and so stay
out of `cm2_seq_lines_t`. It is the sequencer's own, one function the
slot's check, the R0 check, the host batch's prediction check and
restore share (section 6.2):

```c
/* A core's FIFO lines, as X(type, name) (section 6.7). */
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
 * A core's exported lines, from committed state; prov holds, beside
 * each value, the CM2_SEQ_PROV_ bits that value rests on.
 */
typedef struct cm2_seq_lines {
#define X(type, name)	type name;
	CM2_SEQ_FIFO_LINES(X)
#undef X
	bool		exception;	/* the composite error */
	struct {
#define X(type, name)	uint32_t name;
		CM2_SEQ_FIFO_LINES(X)
#undef X
		uint32_t	exception;
	} prov;
} cm2_seq_lines_t;

/* Where a group's states first differ (section 6.7). */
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

/* The sequencer's own (seq_units.h): the core fields a group shows. */
#define SEQ_GROUP_CORE_FIELDS(X)	X(bool, ofifo_pending_valid)

/*
 * A core's group state, the values of its FIFO lines and of the core
 * fields SEQ_GROUP_CORE_FIELDS lists; a shape step reads nothing else.
 */
typedef struct seq_group_state {
#define X(type, name)	type name;
	CM2_SEQ_FIFO_LINES(X)
	SEQ_GROUP_CORE_FIELDS(X)
#undef X
} seq_group_state_t;

/*
 * The one in-step comparison, expanding the same two lists: true when
 * a and b agree; otherwise sets skew->line and the two values from the
 * first member that differs, and returns false.
 */
bool	seq_group_states_in_step(const seq_group_state_t *a,
	    const seq_group_state_t *b, cm2_seq_skew_t *skew);
```

Each line's meaning and sense are `design-sequencer.md`'s ("The
FIFOs"), and so is the provenance beside each value: a reader that uses
one value records that value's readings and no other's. The list, the
lines and the skew are declared in `seq_port.h`, the one header of
shared types the FEBI includes (`design-sequencer.md`, "The FEBI
interface"). The structure has no `time_share` member: no FEBI or Nexus
register reads the time-sharing state, and UCSR0 bits 28:27 read the
core's own register (`design-sequencer.md`, "Host-visible registers").

**The combined lines** are what the Nexus returns to a core in a slot
beyond the core's own lines:

```c
/* What the Nexus returns to a core in a slot (sections 6.5, 6.6). */
typedef struct seq_nexus_in {
	bool	error;		/* NEXUS ERROR: OR of the group's errors */
	bool	error_differs;	/* the group's composite errors differ */
	bool	global;		/* OR of the group's global outputs */
	bool	global_halted;	/* the OR is 1 only by non-executing ones */
} seq_nexus_in_t;
```

`error` and `error_differs` come from one accessor, `seq_group_error()`,
which every consumer of a combined error calls (section 6.5), and each
core's computation forms `global` and `global_halted` from the members'
outputs and the slot's samples (section 6.6). The structure holds every
backplane line the Nexus returns that can carry a value other than the
core's own: the four returned FIFO lines are the core's own in a group
in step, the I/O ready line reads 1 on every machine (decision D34;
`design-framebuffer.md` §6.11), and the host-trap and time-sharing
crossings carry nothing in the model (section 6.4).

### 5.4 The group operation

The host operation of `design-sequencer.md` ("The FEBI interface") names
its host instead of a core, and the sequencer resolves its target:

```c
/* One host operation, as the FEBI of host's unit decodes it (6.3). */
typedef struct cm2_seq_op {
	cm2_seq_word_t		word;	/* PUSH: word and parity; WRITE: data */
	cm2_seq_op_kind_t	kind;
	cm2_seq_reg_t		reg;	/* READ and WRITE */
	uint32_t		host;	/* the unit's Nexus host port, 0..3 */
} cm2_seq_op_t;

/* A host operation, resolved against the route and committed state. */
typedef struct cm2_seq_prepared {
	cm2_seq_op_t		op;
	uint8_t			cores;		/* the group it acts on */
	int8_t			source;		/* accepted POP, READ: the
						   answering member; else -1 */
	bool			arbitrated;	/* source chosen without the
						   direct bit */
	cm2_seq_word_t		reply;		/* POP, READ: the whole reply */
	uint64_t		epoch;		/* derived (7.1) */
	struct {				/* CM2_SEQ_PROV_ bits */
		uint32_t	reply;		/* outcome, data, effect */
		uint32_t	parity;		/* reply.parity_ok */
	}			prov;
	cm2_seq_outcome_t	outcome;	/* with CM2_SEQ_NO_TARGET */
	cm2_seq_stop_reason_t	stop;		/* with CM2_SEQ_STOP */
} cm2_seq_prepared_t;
```

The outcome gains `CM2_SEQ_NO_TARGET`: a PUSH or WRITE whose host has no
write group, or a POP or READ whose host has no read source. Committing
it is a caller bug, as committing a DROPPED or a WAIT is. A host above 3
is a bug in the FEBI and stops through `cm2_fatal()`, as an operation
out of range does (`design-sequencer.md`, "The FEBI interface").

**The quarter tag.** The output FIFO keeps each word's tag beside the
word, and nothing else holds one. The output chips' ring holds a tag in
each word's slot, and the pending output word's tag is a register of
the core, `ofifo_pending_quarter`, beside the word's data and parity
flag (`design-sequencer.md`, "The FIFOs and their interface").
`cm2_seq_word_t`, the word that the input FIFO holds, that a PUSH or
WRITE carries and that a read returns, has no tag:

```c
/*
 * The quarter tag of a word pushed while the chip-select register holds
 * chip_select: the number, modulo 4, of the section of 2^section_shift
 * chips that holds the chip or board chip_select addresses.
 */
uint8_t	seq_quarter_tag(uint16_t chip_select, uint8_t section_shift);

/*
 * The answering member of a POP without the direct bit on the group
 * cores, from the quarter tag of the lowest member's oldest output
 * word. Pure; called only while every member's output chips hold a
 * word.
 */
static uint8_t	seq_tag_source(const seq_t *seq, uint8_t cores);
```

`seq_quarter_tag()` is a unit of `seq_units.h`, beside the rings'
functions. `seq_tag_source()` is private to the preparation of host
operations, in `seq_hostops.c`; it reads the lowest member's oldest
word and tag through `seq_ofifo_peek()` at offset 0 and applies section
6.3's rule.

Every tag comes from one computation. The slot's output push forms it
with `seq_quarter_tag()` from the pushing core's chip-select register
as committed before the slot, and stores it beside the word: in the
chips, or in the pending registers when the chips are full. A host POP
that moves the pending word into the chips moves its tag with it, and
restore puts back the saved tags. The slot's push, the move and
restore all reach the chips through `seq_ofifo_push()`, which takes a
word and its tag together, is the only way into the output chips, and
stops through `cm2_fatal()` on a tag above 3, so every tag a ring holds
is a quarter.

The sequencer takes the section size as a creation parameter,
`seq_params_t.section_chips`. The machine sets it to
`cm2_array_section_chips()` of the array it has created, the value by
which the array places chips, so the tag and the placement share one
value (invariant M8); the machines of design §9.4 give 512 or 1,024,
and the sequencer tests' array gives its own sections' size. The
sequencer keeps the value's log2, which `seq_memories_view_t` carries
to the slot's computation as `section_shift`. A value that is no power
of two up to 4,096, the chips bits 11:0 of the chip select address, is
a bug of the caller and stops through `cm2_fatal()`, as the other
parameters' checks do.

The provenance bits this design adds each name one registry entry. They
are entries of `design-sequencer.md`'s one list of bits,
`CM2_SEQ_PROVENANCE` in `seq_port.h`, after `NEXUS`, which names
`nexus-signal-path` (section 16.2):

```c
	P(GANG_READ,		0x0800u, NEXUS_GANG_READ)		\
	P(ARBITRATION,		0x1000u, NEXUS_READ_ARBITRATION)	\
	P(GROUP_ERROR,		0x2000u, NEXUS_ERROR_COMBINE)		\
	P(HALTED_SECTION,	0x4000u, HALTED_SECTION_UNCLOCKED)
```

### 5.5 The clocked mask

The bundle of `design-microword.md` §5.5 carries the mask and each
clocked section's group:

```c
typedef struct cm2_bundle {
	cm2_section_record_t	section[CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_record_t	timing[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			clocked;	/* bit s: section s runs */
	uint8_t			group[CM2_ARRAY_MAX_SECTIONS];
				/* clocked s: the lowest clocked section
				   of G(s); any other s: 0 */
} cm2_bundle_t;
```

Its canonical form: `clocked` is nonzero and names sections of the
machine only; the record, the timing record and the group of every
section outside it are zero; and for every clocked section s, `group[s]`
is the lowest clocked section of s's group G(s) (`design-router.md`
§5.1). Each producer of bundles (design §4.1) sets both from what it
drives:

- the scheduler's effects phase, when it assembles a slot's bundle: bit
  s is set exactly when core s executes a word in the slot, the reset
  word included, and `group[s]` is the lowest set bit of G(s) AND the
  mask, from the route the slot reads (section 5.2);
- the test-program runner: the program's mask, every section by
  default, and the groups its line's `group.s=` fields give, by default
  one group named by the lowest clocked section (`design-array.md`
  §5.8, §5.9).

The groups have one reader: the cube-wire part joins a wire only when
both ends' sections are clocked and in one group, so no value crosses
between groups (`design-router.md` §6.1; design D29).

A sequencer reset forms no bundle at the write that sets it. Each core
the reset reaches, every member of the writer's group, executes the
reset word in its first slot after the reset is released, and that
slot's bundle, the reset word's idle record included, names its section
like that of any core that executes (design §4.1, §4.2;
`design-sequencer.md`, "Reset, RUN, the reset word, breakpoints").

A bundle whose mask is zero is never issued: a slot in which no core
executes does not exist, and `cm2_array_issue()` refuses a zero mask,
and groups that are not canonical, with `CM2_ERR_INVALID` (section 7.3),
so a producer that forgets the mask fails loudly rather than stepping
no section or every section. In a machine of one section, `clocked` is
1 in every bundle.

### 5.6 Snapshot state

This design adds one value to each core, a tag to each output word, one
value to each section, and no state of its own:

- each core's count of the slots it has executed since it was last not
  running, 0 to 3, which schedules the recording of
  `halted-section-unclocked` (section 6.2); it is one of the core's
  registers (`design-sequencer.md`, "A core's registers"), a two-bit
  field of the state schema, so restore refuses a value above 3
  (`design-sequencer.md` §5.9);
- each output word's quarter tag (section 5.4): in the output chips,
  the two-bit field `quarter` of the schema's owner `seq_ofifo_word`,
  which holds each output word with its tag; for the pending word, the
  core register `ofifo_pending_quarter`, which is zero while no word is
  pending, as the pending word's data and parity flag are
  (`design-sequencer.md` §5.9). The fields' width makes restore refuse
  a tag above 3;
- each section's count of clocked bundles, which indexes its sense
  pipeline and lives beside it in the array (section 6.11).

The scheduler's `may_raise_error` marks of each section's last three
bundles are not state: they decide only when the scheduler observes the
section's error lines, never a value (section 6.11), so snapshots omit
them and restore sets them all (`design-sequencer.md`, "Snapshot
state").

R0 is the Nexus's (`design-febi.md` §8.2), and the route is derived on
restore. The mask exists only in bundles, and a snapshot is taken with
no bundle queued (design D13). After deriving the route, restore calls
`cm2_seq_route_in_step()` and refuses a snapshot in which a group is out
of step (invariant M6), with a message naming the group and the first
member of the group state that differs, a line or
`ofifo_pending_valid`.

## 6. Algorithms and behavior

### 6.1 Deriving the route

`nexus_route_derive(r0, sequencers, route)` reads R0's port fields,
bits 23:0, and computes:

1. For each sequencer x below S: if write port x's disable bit is set,
   G(x) = {x}; otherwise x joins W(h) for the host h its bits 1:0 name.
2. For each enabled sequencer x: G(x) = W(h) of its host.
3. For each host h, 0 to 3: if its read port's direct bit is set, r(h)
   is the sequencer its bits 1:0 name when that sequencer exists, and
   none otherwise; if the bit is clear, r(h) is the lowest-numbered
   member of W(h), and none when W(h) is empty. `direct[h]` copies the
   bit.

The work is a few steps per port; it runs at creation, at restore, for
the in-step check of every R0 write and at every R0 commit, whatever
bits the write changed (section 6.12). Absent sequencers' fields, those
of ports S to 3, are stored by the Nexus as `design-febi.md` §8.2 says
and are ignored here.

Without the direct bit the read port's sequencer field selects nothing.
The software writes it two ways for one purpose: the driver's grab with
the OR of the numbers of the sequencers it claims, the loader's attach
with the lowest of them, both without the direct bit (research survey
§52, finding 14). A field that both programs can leave so differently
fits a Nexus that ignores it without the bit (*inference*, part of
`nexus-signal-path`, as `design-febi.md` §8.2 has it for one
sequencer). The FEBI records the entry at every read without the direct
bit whose field names a sequencer other than r(h), where the reading
decides which group the read reaches or which member answers (section
16.2).

**Examples.** At power-up R0's routing fields are 0 (`design-febi.md`
§10.1, `nexus-power-up`): every sequencer's write port names host 0
with the disable bit clear, so W(0) is every sequencer, and every
host's read port names sequencer 0 without the direct bit, so r(0) = 0
and the other hosts, whose write groups are empty, have no read source.
With one sequencer this is `design-febi.md`'s route.

On a 65,536-processor machine with write ports 0 and 1 naming host 0,
write port 2 naming host 1, write port 3 disabled, host 0's read port
without the direct bit and host 1's naming sequencer 2 with it:

| | Value |
|---|---|
| G(0), G(1) | {0, 1} |
| G(2) | {2} |
| G(3) | {3} |
| W(0), W(1), W(2), W(3) | {0, 1}, {2}, none, none |
| r(0), r(1) | 0, without the direct bit; 2, with it |

Host 0's reads act on {0, 1}; its POPs answer from the member their
words' tags name and its register reads from sequencer 0 (section 6.3).
Host 1's reads act on {2} and answer from sequencer 2.

After `cmattach -p64k` from host 0 on the same machine, R0's port
fields are all 0 (section 6.12): every write port names host 0 with the
disable bit clear, and host 0's read port names sequencer 0 without the
direct bit. So W(0) = G(0) = {0, 1, 2, 3} and r(0) = 0, the route of the
65,536-processor gang that section 6.14 boots.

### 6.2 One slot with several cores

`design-sequencer.md`'s four phases ("One slot, step by step") hold,
with these additions.

**1. Inputs.** The scheduler finds each running core's word and the
samples the slot needs, as for one core. A word that uses the returned
global needs the global output of every member of its group: for each
member whose source latch selects the array, its section's two global
lines, members that do not execute included (section 6.6).

**2. Compute.** Each running core computes as one core does, first
without its samples. It forms its own `seq_nexus_in_t` from the slot
environment, which holds every core and the route: `error` and
`error_differs` from `seq_group_error()` over the core's group, from the
composite errors committed before the slot (section 6.5), and `global`
and `global_halted` from the members' outputs and the slot's samples
(section 6.6). Its other inputs are its committed registers, the host's
UCSR0 bits among them, and its section's pending record; its FIFO lines
are its own. The holding register's refill follows the core's own input
chips, as for one core; no combined line gates it, because the group is
in step (section 6.7). A word that pushes the output FIFO stores beside
the pushed word, in the chips or in the pending registers, the quarter
tag of the core's chip-select register as committed before the slot
(section 5.4).

Before any sample, the scheduler checks that the slot keeps every group
in step. For every group with an executing member, it forms each
member's group state after the slot, from its delta and effects record
for a member that executes and from its committed registers and lines
for one that does not, and compares each with the lowest member's
through `seq_group_states_in_step()`. The sampling pass's recomputation
must reach the same state, checked by the same comparison, so a sample
cannot undo the check. A difference raises the modeled
stop `gang-skew`, the sequencer's own: its stop record holds the skew,
`host` −1 and, as `core`, the group's lowest member. The slot ends as a
slot with a stop does: no sample, no bundle, no call of the cost model,
nothing committed, and the machine halts at the slot's start
(`design-sequencer.md`, "Modeled stops"). Otherwise the scheduler
observes the array once, makes the slot's error inspections, takes the
samples, and has each sampling core compute again with them
(`design-sequencer.md`, "One slot, step by step").

**3. Effects.** The scheduler assembles the bundle from the records of
the cores that execute and sets `clocked` to the mask of their sections;
the cost model times the slot from their timing records (section 6.8);
and each core that executes counts the slot's events into its delta
through `seq_pm_advance()`, unless its word loaded or cleared its
performance monitor's count.

**4. Commit.** Every executing core's delta commits, with its count of
slots since it was last not running stepped by one, up to 3. The commit
ends in the sequencer's stop transition, which gives each core that
left the running state in the slot, as at a breakpoint hold, a count of
0 and its halt sample (`design-sequencer.md`, "Reset, RUN, the reset
word, breakpoints").

**Cores that do not execute.** A core that is halted, held at a
breakpoint or held in reset computes nothing in the slot. Its section is
outside the mask, its timing record is not reduced, its performance
monitor counts nothing, and its committed composite error and global
output enter its group's ORs. Run states change only at commits, a
host operation's or a slot's, and at restore, and the stop transition
that ends each of them sets the count of each core taken out of the
running state to 0, whatever took it out: a halt, a reset or a
breakpoint hold.

**A section without a slot is not clocked** (*inference*
`halted-section-unclocked`). A sequencer that runs no slot clocks no
cycle of its section: the section's chips, memory and latches keep their
state, and its sense pipeline advances only with the section's own
clocked bundles, so the first slots after the core runs again sample the
bundles it issued before it stopped. The error latch's three-bundle path
counts the same way (section 6.11). With one sequencer this is the
reading of a sample across a halt in `design-sequencer.md`
("Sense samples, the error latch and run-ahead"); with several, it also
keeps a halted section still while other partitions run.

- *Evidence.* The clock state machine that makes a sequencer's microcode
  clock also makes the low-speed clock it sends to its processor boards,
  and takes RUN, BREAKPOINT, CONTINUE and COMP TRAP among its inputs
  (SEQSCH sheet 20; research survey §16.3, finding 26;
  `design-timing.md` §6.3).
- *Against it.* The same state machine makes a constant clock, which
  clocks the PALs that capture error conditions, the logic behind UCSR0
  and the register that latches the FIFO flags, and which by the
  companion's inference keeps a fixed period (companion §3.8). If it
  runs while the sequencer is halted, those PALs sample the section's
  error lines during the halt. The state machine's program, which would
  settle both, is not drawn.

The entry is recorded where a result can depend on it, the core marking
it in its section record and the array recording it with the bundle
(design D7):

- marked by a core in each slot that samples the read data or global
  lines of a section whose sequencer has run fewer than three slots
  since it was last not running, or runs none: the core's own section,
  or the section of another member of its group whose global lines the
  slot samples for the returned global (section 6.6). Only such a sample
  can differ between the two readings;
- marked by the core in a word that uses a returned global with
  `global_halted` set (section 6.6);
- recorded by the array at the halt sample that the sequencer's stop
  transition takes whenever a core stops running, whatever stops it,
  after the commit that stops it: a host write's at its cut, or the
  slot's that holds it at a breakpoint (`design-sequencer.md`, "Reset,
  RUN, the reset word, breakpoints"), and at the end of a restore for
  every core restored not running, when one of its section's last three
  bundles asserted an error line (`design-sequencer.md`, "Sense samples,
  the error latch and run-ahead"). A section clocked through the halt
  would latch that line during the halt, and nothing can make a line
  pending in a section whose core runs no slot, so this one record
  covers every result that rests on the line: a host's read of status
  register 1, the composite error, NEXUS ERROR, status bit 31, the
  host's exception and interrupt, a running member's trap decision and
  the core's own latches when it runs again;
- by the FEBI, through `HALTED_SECTION` (section 6.3), at a UCSR0 read
  whose bit 26 the members that are not running decide.

It records more than a result needs when a read-data or global sample in
the first slots after a gap meets earlier bundles that drove nothing the
sample sees, after a gap in which no modeled time passed, at a global
sample of another member whose lines decide nothing the word uses, and
at a halt sample whose pending line nothing depends on before the core's
own slots latch it: status register 1 already holds it, RESET ERROR
holds the latches clear meanwhile, no modeled time passes before the
core runs again, or nothing reads status register 1 or a value formed
from it.

A slot exists when at least one core runs. When none runs, the machine
is in halted time (`design-timing.md` §6.6).

**Why order cannot matter.** Phase 2 reads committed state, through the
slot environment, and the slot's inputs from the array only, and writes
only each core's delta and effects record; the samples and the error
inspections are taken after every core's first computation and before
any second one. The in-step check reads the finished first computations
of every core and decides for the whole slot. So every core computes the
same slot in any order, which is invariant M3.

### 6.3 Host operations

**Resolution.** An access names its unit u (`design-frontend.md` §5.1),
which is cabled to host port u (section 5.1). The FEBI decodes it in
unit u's block (`design-febi.md` §5.1), takes the samples the operation
rests on with `cm2_seq_sample()`, and prepares the operation with
`op.host` = u, the committed route, the timing state and those samples.
`cm2_seq_sample()` and `cm2_seq_prepare()` resolve the target from the
route by one function, and preparation adds the answering member, the
member whose word or value a read returns. The table and
`seq_tag_source()` below define it:

| Operation | `cores` | `source` when the outcome is ACCEPTED | NO_TARGET when |
|---|---|---|---|
| PUSH, WRITE | W(u) | −1 | W(u) is empty |
| READ, or POP with the direct bit | G(r(u)) | r(u) | r(u) is none |
| POP without the direct bit | G(r(u)) | `seq_tag_source()` over G(r(u)) | r(u) is none |

Any other outcome leaves `source` at −1, so a dropped, waiting or
stopped operation names no answering member. `seq_tag_source()` is two
steps:

1. Take the quarter tag of the lowest member's oldest output word.
2. If the group holds the sequencer that tag names, that member
   answers; otherwise the lowest member does.

With the direct bit, the read port names the answering member. Without
it, r(u) is W(u)'s lowest member (section 1.3), so a register read
answers from the lowest member and a POP from the member
`seq_tag_source()` gives (*inference* `nexus-read-arbitration`, argued
below). `arbitrated` is set when `source` is a member and the direct
bit is clear. The FEBI leaves a NO_TARGET transaction unacknowledged,
as `design-febi.md` §6.2 and §6.3 have it for a missing target.

**Preparation.** The sequencer prepares the operation on each core of
`cores` as it prepares one on one core, and combines the outcomes:

- STOP when any member stops, with the reason of the lowest-numbered
  stopping member; a UCCSD access while any member runs is
  `control-store-busy`, so a group in mixed run states cannot have its
  store written;
- otherwise DROPPED when any member drops a push, its input chips full,
  and WAIT when any member waits on a pop, its output FIFO empty;
- otherwise ACCEPTED.

The group is in step, so a push is dropped on every member or on none,
and a pop waits on every member or on none. Only a pop waits: the FEBI
completes a dropped push at its stamp (`design-febi.md` §6.2,
`febi-ififo-full`). The reply is the answering member's.

**Provenance.** The prepared operation's `prov.reply`, what its outcome,
reply data and effect rest on, is the OR of the following;
`prov.parity`, what the reply's parity flag rests on, is the members'
own (`design-sequencer.md` §7.2):

- the members' own bits, as each core's preparation gives them;
- for a PUSH, the bits of the capacity, and for a POP, those of the
  word count, as `cm2_seq_host_lines()` gives them for host u (section
  6.4), which decide the outcome;
- `GANG_READ`, for a POP or a UCCSD read on a group of two or more
  (`nexus-gang-read`);
- `ARBITRATION`, for a read without the direct bit, POP or register
  read, on a group of two or more whose members' replies differ
  (`nexus-read-arbitration`);
- `GROUP_ERROR`, for a UCSR1 read whose bit 31 comes from members whose
  composite errors differ (`nexus-error-combine`, section 6.5);
- `HALTED_SECTION`, for a UCSR0 read whose bit 26 the members that are
  not running decide (section 6.6).

Every bit is known when preparation returns. Bit 26 and its provenance
come from the samples `cm2_seq_sample()` took at the access's cut,
before preparation: the global lines of each member of G(r(u)) whose
source latch selects the array, members that are not running included
(section 6.6). So the FEBI's strict check sees `HALTED_SECTION` before
the commit. A UCSR0 write that stops a running member takes no sample
there: the stop transition that ends its commit takes the member's halt
sample, which records `halted-section-unclocked` when its section has an
error line pending (section 6.2); a UCSR1 read takes nothing. The
contract: preparation sets `HALTED_SECTION` on a UCSR0 read exactly when
the members that are not running decide bit 26, the OR of their outputs
being 1 and that of the running members' 0 (section 6.6). In a group
whose running member's section global is 0 while a member held at a
breakpoint keeps a section global of 1, the read returns bit 26 as 1 and
records `halted-section-unclocked`; in one whose globals are both 0, it
returns 0 and records nothing (section 11.2). The FEBI records each
entry when the access completes, as it records every sequencer
provenance bit (`design-febi.md` §16.1).

**Commit.** `cm2_seq_commit()` applies the operation to every core of
`cores`, in ascending order, which is immaterial because each touches
only its own core; returns the answering member's reply; reports
`lines_changed` when any member's lines changed; and advances the host
generation once, and with it the derived epoch, so the one-preparation,
one-commit rule holds for the group as for a core. The reply is the
prepared one, which preparation composed: a POP's word and parity flag
from the answering member's chips, without the tag; for a READ of UCSR0,
bits 22 to 24 and 31 from the answering member's own lines (section 6.4)
and bit 26 from its returned global, formed from the samples (section
6.6); for a READ of UCSR1, bit 31 from the group's OR (section 6.5). The
epoch keeps the answering member valid: it was chosen from the committed
words that the commit pops. After every refusal, the operation opens one
batch keyed by the host generation it commits, and every member commits
once in it, each change carrying that identity (`design-sequencer.md`
§7.1): a second commit of one member, or a member left out, is an
internal error. The operation ends in one stop transition after every
member's change, which takes the halt sample of each member the
operation stopped, in ascending order, so every member's change is
applied before any halt sample, as one access at one cut requires.

**Waiting.** `cm2_seq_next_change()` takes the prepared operation and
returns the next slot's start tick while some core of its group runs,
and `UINT64_MAX` otherwise, as it does for one core.

**Writes reach the whole write group.** That is the documented meaning
of a write port (manual §3.3), which the evidence map rates corroborated
(evidence map §2): a FIFO word, a register write, a reset, RUN, a trap
request and every control-store word reach every member of W(u) at
once. The loader downloads the control store once for a whole gang this
way, and verifies it by reading one reply per word, which comes from
one member (manual §16.4, step 2; research survey §47, finding 8, and
§52, finding 13); a member whose store differed would pass that check
unnoticed (*inference*). In the model every member receives every word,
and each core's store is identified by its digest at its first slot
(`design-sequencer.md`, "Control-store identity").

**Reads act on the source's group** (*inference* `nexus-gang-read`).
The read port selects the group whose data returns (manual §3.3); what
the other members do with the read strobe is not documented. The
loader's scratch-RAM sizing, and the read that follows it, decide the
case they exercise. The loader issues SET-SCRATCH-RAM-COUNTER once to
the whole gang; then, for each attached sequencer in turn, it points its
read port at that sequencer with the direct bit, issues
GET-SCRATCH-RAM-COUNTER, which every member receives and answers with
its own counter, and reads one word; it keeps the smallest answer
(manual §16.4, step 8; research survey §52, finding 6). Each member
therefore pushes an answer in every round. If a read popped only the
source, each member of a gang of four would end the loop holding three
unread answers; the loop's own answers are the same under either
reading, and the members' counts, unequal inside the loop, are equal at
its end, so the loop alone decides nothing. The next read does. Step 8
then reads SPRINT's configuration register back to the host with
EXECUTE-READ-32 and writes it again with bit 11 set (research survey
§52, finding 23). Behind three stale answers that read would return a
scratch-RAM counter instead of the register, and every gang that the
1991 cold boot set up would get a wrong SPRINT configuration. A read
that pops every member leaves the FIFOs empty, so the read returns the
register. The model takes that reading. Extending it to a direct read
whose source lies outside the caller's write group, which no recovered
routine performs, keeps every group in step under any R0, and for one
sequencer it is `design-febi.md` §8.2's direct read.

**Without the direct bit, a POP answers by its word's quarter tag**
(*inference* `nexus-read-arbitration`). The documentation of TMC's
Nexus code says that without the direct bit the sequencers decide which
of a host's sequencers it reads (manual §3.3). The sequencer board
draws part of a path by which they can (SEQSCH sheets 3, 6, 34, 42;
manual §5.8; research survey §52.1):

- The QTR PAL drives a 2-bit value, QTR. Its inputs include chip-select
  bits 11:8 delayed by two clock stages, UC ID and BOARD CONFIG, the
  lines that register 2's bits 1:0 and 6:5 drive, the output FIFO's
  strobes, RDATA EN and IORD (manual §5.8); which of them QTR depends on
  is not drawn.
- The output FIFO latches QTR with the upper half of each word it is
  loaded with, and keeps it in the ninth bits of two of its four chips.
- The chips return the oldest word's QTR to the PAL, which, with the
  FIFO's read strobe among its inputs, drives two lines named MEM QTR to
  the backplane connector beside the Nexus's FIFO lines.

The PAL's equations and the Nexus are not drawn. The reading, which the
resolution's last row implements: QTR is the quarter tag, naming the
section whose chip or board the push's chip select addressed, and
without the direct bit the Nexus returns the word of the member whose
section the tag names.

The 1991 cold boot depends on each of its probe reads returning the
holder's value, and the tag is the drawn path that can select the
holder's word. Cold boot sizes the machine, and reads every board's
status register and every chip's ERROR register, through POPs without
the direct bit, with the chip select naming each chip or board in turn,
the same in every member (manual §16.4, steps 5 and 8; research survey
§52, finding 11). In a gang every member executes each READ, but only
the section that holds the chip answers; the others read their undriven
buses (`design-array.md`'s `chip-select-unmatched` and
`undriven-bus-ones`). Under the tag the host receives the holder's word,
and a 65,536-processor gang sizes as 65,536 processors. Under a
lowest-member rule it would receive sequencer 0's word for every chip,
the chip probe would end at chip 1,024, and the gang would size as
16,384 processors, with a warning that the probe differs from the
configuration (research survey §52, finding 12). The sizing does not
single out the tag: any rule that returns the holder's value sizes the
gang as 65,536, the AND of section 15 among them, since the other
members read ones. A record of a ganged cold boot that prints 65,536
processors would confirm that a read returns the holder's value, not
that the tag selects it; what favours the tag is its drawn path.

The I/O system's register reads take the same path. A READ-REG is
answered on the instruction bus of the board's section alone, and every
other member of a gang reads its undriven bus, 0xFFFF (decision D33;
`design-framebuffer.md` §§6.3, 6.13). TMC's read routine pushes the
answer under a chip select of its argument AND 0xC00, whose bits 11:10
hold the board's backplane pair u, 0 for backplanes 1 and 2, 1 for 3 and
4 and so on, a "semi kludge" by its comment (research survey §58,
finding 4). In sections of 16,384 processors the tag takes those bits
and is u, so every gang that holds the board's section receives the
board's word. In sections of 8,192 processors the tag takes bits 10:9
(invariant M8) and is 2 · (u mod 2), so by `seq_tag_source()`'s two
steps a gang receives the board's word when the tag names u, or names no
member and u is the gang's lowest member. The gang of the board's
section alone therefore always receives it, and TMC's operating system
requires a program that uses the board to be attached to that section
[OS88 pp. 6-7]; a larger gang finds the board only at some backplanes,
which `design-framebuffer.md` §6.3 tabulates. IORD among the QTR PAL's
inputs is a lead that the PAL forms an I/O read's tag otherwise, for
example from bits 11:10 at every section size, under which every gang
that holds the board's section would receive its word; the PAL's
equations would settle it (manual question 15). TMC's vertical-sync wait
does not rest on the tag: it ANDs the members' STATUS bit over the
global line, which gives the board's bit because every other member
reads 0xFFFF.

The rule reads the lowest member's tag alone. Whether that matters
depends on what the members pushed. Lockstep aligns the members'
slots, not their data, so their chip selects and tags can differ:

- *Members that push under one chip-select value,* as cold boot's
  probes do, push one tag, and the lowest member's stands for every
  member's.
- *Members that push under different chip-select values,* such as
  members that read their own sections, each adding its own chip offset
  to a chip number (`design-array.md` §6.8), push different tags, which
  the model allows. No source says which word the Nexus returns then;
  the rule takes the lowest member's tag. The 1991 loader does not rely
  on the choice: where each member returns a value of its own, the
  scratch-RAM counters and status register 1, it reads the members one
  by one with the direct bit (manual §16.4, step 8; research survey §52,
  findings 6 and 11).
- *A tag naming a sequencer outside the group* comes from a chip select
  outside the partition's sections, such as a probe past the
  partition's last chip. No member holds that chip, every member reads
  its undriven bus, and the lowest member answers, as any member could.

A register read without the direct bit answers from the lowest member,
r(u). Which member answers it on the board is unknown. Lockstep does
not make the members' registers equal: register 2 holds each member's
own ID (section 6.9), and status register 1 each member's own errors.
Where the values can differ, the loader reads the members one by one
with the direct bit, as above (research survey §52, finding 16). The
driver's time-sharing suspend polls status register 0 and reads UCCSA
through a read port whose direct bit is clear on a gang, and decides
on status register 0's time-sharing bits and UCCSA's address, which
members in lockstep share (*inference*) [ARC611 `sys/cm.c`,
`cmioctl_helper`, the CM_SUSPEND case; research survey §52.1, finding
24].

The model forms the tag from the chip-select register as the pushing
word finds it. On the board the output FIFO latches QTR with the word's
upper half, and the QTR PAL takes a copy of bits 11:8 delayed by two
clock stages (SEQSCH sheets 3, 34; research survey §52, findings 18 and
19); the delay matches the READ whose data reaches RDATA two or three
words after it (*inference*; research survey §19, finding 12). The two
agree unless the chip select's section changes within the two words
before the upper half's load, or between that load and the push, which
an OFIFO-HI word followed by a pushing OFIFO-LO word separates
(`design-sequencer.md`, "The FIFOs"). The 1991 read routines this
document traces load the chip select before their first READ and keep
its section until they push (research survey §19, findings 11 and 12;
invariant M8's scope), so the model keeps neither a delayed copy nor a
tag beside the high half register, and the entry's statement says
which value the model takes.

The entry is recorded through `ARBITRATION` at a read without the
direct bit, POP or register read, on a group of two or more whose
members' replies differ, where the choice decides the value. Cold
boot's probes record it at their reads of a gang wherever the holder's
reply differs from the undriven buses'; a gang in lockstep reading data
that every section holds alike records nothing.

### 6.4 The Nexus lines

**The host's lines.** `cm2_seq_host_lines(seq, route, h, lines)` gives
the FEBI of unit h the lines HSTAT, the interrupt conditions and the
credit read:

- the input side, the capacity and the input lines behind HSTAT bits 0
  and 1, from the lowest member of W(h);
- the output side, the word count and the output lines behind HSTAT bit
  3, from r(h);
- the exception, HSTAT bit 5, from `seq_group_error()` over W(h);
- beside each value, its provenance: the OR of that value's bits over
  the members it comes from, every member of W(h) for the input side
  and the exception and every member of G(r(h)) for the output side,
  with `GROUP_ERROR` in the exception's when W(h)'s composite errors
  differ.

An empty W(h) gives `design-febi.md` §8.2's absent values for the input
side and the exception (capacity 0, ready false, empty true, exception
0), and no r(h) gives them for the output side (words 0, ready false,
empty true). Host h's unmasked channel error joins its exception as
`design-febi.md` §8.3 says for one host. The host's view is coherent by
construction: each side's lines are those of every member of the group
that side's operations act on, so HSTAT's input ready means that a push
is accepted, and the credit counts only pushes that succeed. The two
sides come from different groups when r(h) is a direct read outside
W(h); each still matches the operations on its side.

**Returned to a core.** A core's conditions 6 and 7 read its own output
half-full and empty lines, and UCSR0 bits 22, 23, 24 and 31 its own
input-empty, output-empty, output half-full and input half-full lines,
as for one sequencer (`design-sequencer.md`, "The FIFOs", "Host-visible
registers"), because in a group in step those are the Nexus's returned
lines. NEXUS ERROR and the returned global are the two combined lines
(sections 6.5, 6.6).

**Evidence.** The input FIFO's read PAL takes NEX IF EMPTY, and the
board's backplane lines include the returned FIFO lines (companion
§2.10; SEQSCH sheets 1, 38, 42). Beside them the board sends MEM
QTR<1:0>, which the QTR PAL drives with the oldest output word's QTR
among its inputs (SEQSCH sheets 34, 42), and which section 6.3's
reading has the Nexus use to choose the answering member. Conditions 6
and 7 are the half-full and empty lines the Nexus returns, not the
chips' own (companion §2.3, §2.10). TMC's March 1987 definition calls
the returned output half-full line a composite from all controllers and
the returned output-empty line a composite empty from all
microcontrollers (DEF5 p. 16), and its wish list asks for each board's
own ready bits instead of the composite one from the Nexus (DEF5 p.
21). Which gate forms each composite is not drawn, and "composite empty
from all" fits an OR of the members' empty lines as well as an AND.
Every candidate gives each member's own value when the members agree,
so the model needs none of them: it keeps the members equal (section
6.7).

**Lines with no function.** The host-trap crossing HM TRAP<2> and the
time-sharing crossings go round the Nexus (companion §2.10, §4.7); what
the Nexus does with them is unknown. The model gives them none: host
trap requests and time-sharing requests are UCSR0 bits, and a UCSR0
write reaches every member of the write group, which is what the
crossings would have to achieve for a gang.

**The I/O ready line** reads 1 in every member (decision D34). Each
sequencer sends the Nexus the AND of its own two ready inputs, and how
the Nexus combines the members' signals is unknown (manual §11.1;
research survey §67, finding 8); every combination of signals that are
all 1 is 1, so a gang's members branch alike on conditions 4 and 11
with no combining rule and no registry entry of this document
(`design-framebuffer.md` §6.11).

**Recording.** Every use of a returned line records `nexus-signal-path`,
as `design-sequencer.md` and `design-febi.md` §7.3 record it for one
sequencer: a word that tests condition 6 or 7 or uses the returned
global marks it, a UCSR0 read carries `CM2_SEQ_PROV_NEXUS`, and the FEBI
records it where HSTAT or an interrupt decision uses a host line and
at a read without the direct bit whose read port names a sequencer
other than r(h) (section 6.1). The credit consumes no provenance: it
changes transport cost alone (`design-febi.md` §6.5). The combined
lines record their own entries where the members' values differ
(sections 6.5, 6.6).

### 6.5 Errors and traps

Each core latches its errors and forms its composite error as one core
does (`design-sequencer.md`, "Traps and error conditions"). One accessor
forms every combination of composite errors:

```c
/*
 * The OR of the committed composite errors of the cores whose bits are
 * set in cores, which is nonzero; *differs is set when they differ.
 */
static bool	seq_group_error(const seq_t *seq, uint8_t cores,
		    bool *differs);
```

It has three consumers, and each records `nexus-error-combine` where it
uses a value whose members differ:

- each core's NEXUS ERROR input in slot c, over its group, from the
  errors committed before slot c: the trap decision marks the entry when
  it takes vector 0 from NEXUS ERROR with `error_differs` set;
- status register 1 bit 31, the Nexus composite error, over the core's
  group, while bit 0 stays the core's own: a host's read carries
  `GROUP_ERROR` (section 6.3), as any other read of the register would;
- the host's exception, over W(h) (section 6.4).

A member whose own composite error is set marks the entry too, though
its own error would trap it alone: that is the case in which this
recorder records more than a result needs. The trap decision is
`design-sequencer.md`'s: vector 0 when traps are enabled and either the
executing word has even parity with UCSR0 bit 6 clear, or NEXUS ERROR is
true.

**A member that does not execute** keeps an error line that one of its
section's last three bundles asserted out of its error latch until it
runs again, and so out of its composite error, NEXUS ERROR, status bit
31 and the host's exception, where a latch clocked through the halt
would have put it (`halted-section-unclocked`, section 6.2). None of
these consumers records the reading, and none looks at the halted
section: the halt sample the member took when it stopped, or when it was
restored not running, recorded the entry once, if a line was pending,
and nothing can make a line pending in a section whose core runs no slot
(section 6.2). NEXUS ERROR stays the OR of the committed composite
errors, which `seq_group_error()` forms for every consumer.

**A parity error in a gang.** Core 2 executes a word with even parity in
slot c. The parity error is a direct input of its trap logic, so it
decides vector 0 in slot c and takes it in slot c + 1. The error latches
at slot c's commit; in slot c + 1 the group's NEXUS ERROR is true, so
the other members decide vector 0 then and take it in slot c + 2. The
faulty sequencer traps one slot before the others, as the December 1986
design review says of four sequencers (DEF5 p. 30; companion §4.7).
Every member's status register 1 shows bit 31; only core 2's shows bits
0 and 5, so a host that reads each member in turn can tell which one
failed. The members whose trap came through the Nexus mark
`nexus-error-combine`.

**Other errors.** Every error other than the microword's parity reaches
every member through NEXUS ERROR a slot after it latches, the faulty
core included, so the whole group traps in the same slot. A forced trap
is each core's own: in lockstep every member issues it in the same
slot, and its composite error arrives one slot after, when vector 3 has
disabled traps, exactly as for one core.

**Host traps.** A trap request is a UCSR0 write, which reaches every
member of the write group at once; every member takes the vector in the
same slot.

**Evidence.** The OR follows companion §4.7's inference of the error
path and TMC's December 1986 design review, under which the faulty one
of four sequencers traps first (DEF5 p. 30). Section 16.2 states the
entry.

### 6.6 The global

Each core's global output in slot k is bit 0 of its shift register when
its source latch selects the shift register, and otherwise the OR of its
section's two global lines (`design-sequencer.md`, "The Nexus signals";
`seq-global-path`), sampled at the section's own position: for a core
that executes in slot k that position is slot k, and for one that does
not, it is the next bundle its section would execute, so the sample
counts back in the section's own clocked bundles (section 6.11). The
global returned to core x is the OR of the outputs of G(x)'s members
(*inference*, below), which core x's computation forms from the members'
committed source latches and shift registers and the slot's samples;
SAVE-GLOBAL and SHIFT take it in the same slot, so the round trip adds
no cycle (`design-array.md` §6.10).

**Members that do not execute.** A member that runs no slot still sends
its output, from its committed source latch and shift register or from
its section's lines as its last clocked bundles left them; that it sends
anything, and what its section's lines then are, is part of
`halted-section-unclocked` (section 6.2). The input `global_halted` is
set when the members that do not execute decide the OR: the OR of their
outputs is 1 and that of the executing members' outputs is 0. A word
that uses the returned global with `global_halted` set marks the entry;
in every other case the halted members' outputs cannot change the
result.

**The OR is an inference.** That the returned global is the OR of the
members' outputs is an *inference* (manual §7.6; evidence map §7.4).
The 1991 microcode relies on it: after 32 shifts with the shift
register selected, every member holds the OR of all members'
registers, which it uses to check that the sequencers agree and to
broadcast a value. That the OR runs over the sequencers attached to one
host follows the partitioning patent's global circuits (manual §7.6,
after P627 FIG. 5). TMC's shift-register diagnostic tests a lone
sequencer only (research survey §33, finding 3). The reading is part of
`nexus-signal-path`, recorded at every use of the returned global
(section 6.4). The OR needs no recorder of its own: members' outputs
differ whenever the sections' data do, and the OR is then the intended
result.

UCSR0 bit 26, read by a host, is the source's returned global at the
read's cut, with the members that are not running in the place of those
that do not execute: `cm2_seq_sample()` samples the members' lines
there, before preparation, and preparation forms the OR and
`HALTED_SECTION` from them (section 6.3).

### 6.7 Lockstep, synchronization and diverging control flow

**Lockstep.** Design §9.2 infers that ganged sequencers step in the same
cycle (manual §3.2). Three mechanisms on the board fit the inference,
and each is itself an inference (research survey §52, finding 15):

- **One clock.** The Nexus supplies every sequencer's high- and
  low-speed clocks and its refresh request (SEQSCH sheets 20, 42), and
  the documentation of TMC's Nexus code describes its clock setter as
  setting all the sequencers' clocks (manual §3.3), so the members'
  microcycles start from the same edges.
- **Realignment.** SYNC-CNTL forces the sequencer's clock to
  synchronize with the Nexus's low-speed clock (manual §3.3; companion
  §3.8), and cold boot's chip-offset routine pads its two data-dependent
  paths to one word each and sets SYNC-CNTL on both of its branches
  (manual §3.2).
- **Flow from the composites.** A sequencer waits on its FIFOs through
  conditions 6 and 7 and the input FIFO's read PAL, which take the
  FIFO lines the Nexus returns, composites from all the sequencers
  (DEF5 p. 16; companion §2.3, §2.10), so a gang waits on its FIFOs
  together.

The model makes lockstep true by construction: every running core
executes one word in every slot, so the members of a gang, which start
together because RUN reaches them in one write, execute in the same
slots for as long as they run. The shared slot is the one clock; a
slot ends on the next LS edge whenever an executing core sets SYNC-CNTL
(`design-timing.md` §6.3); and each core's own FIFO lines are the
composites, because the members' lines are equal (invariant M6).

**Synchronization.** Every dispatch cycle variant sets SYNC-CNTL in its
wait loop, and two variants check after every routine that all
sequencers hold the same registers (companion §4.4). The check works
through the global OR of section 6.6 and needs nothing else.

**Diverging control flow.** Cold boot's chip-offset routine has each
sequencer branch on the word its own section returns; both paths are
one word long, both conditional branches set SYNC-CNTL, and the path
that records nothing is there to keep the sequencers in step (manual
§3.2). The router's backward pass loops on a count each sequencer reads
from its own section (`design-array.md` §16.3, question 2). Cores on
different paths keep executing one word each per slot; their records
differ, and the array runs each section on its own decoded cycle
(section 6.11). What keeps real sequencers in step when their paths
differ in length is unknown (manual §22, question 18); the model keeps
them slot-aligned regardless, under the shared-slot reading of section
6.8.

**A gang out of step at its FIFOs.** Paths of different lengths can make
one member pop its input FIFO or push its output FIFO in a slot in which
another does not. The members' FIFO lines then differ, and the lines the
Nexus returns and reports would combine unequal values; or, when the
output chips are full, one member holds a pending word that another
does not, and the next group POP would move it into one member's chips
only and leave the members' lines differing. No source gives the
combination, and each candidate fails:

- a combination that holds every member back until all can go on
  deadlocks: when one member's output FIFO is half full and another's is
  empty, condition 6 keeps every member from pushing, while the host's
  pop waits for the empty member;
- each member's own lines for the cores still leave the host's
  operations acting on every member, so a member whose input FIFO is
  full drops a push the others take, and the host's pop waits on a
  member whose microcode may be waiting on the others;
- the lowest member's lines everywhere let the other members fall
  behind or overflow unseen.

The evidence says the software avoided the state. TMC pads
data-dependent paths to one length to keep the sequencers in step
(manual §3.2). Its 1987 wish list planned that software keep per-section
data identical, so that all sequencers take the same path, and wished
for a Nexus check of their step (manual §22, question 18, after DEF5
p. 24), which the hardware therefore lacked. The model makes the check
TMC wished for: a slot that would leave a group's states unequal raises
the modeled stop `gang-skew` before it commits (section 6.2), and so
does an R0 write that would join cores whose states differ (section
6.12). Design D7 makes a control gap a modeled stop unless an inference
is argued, and none can be argued here without the Nexus drawing. The
stop names the group, the two cores, the first line that differs, or
`ofifo_pending_valid`, and each core's value.

The invariant leaves nothing to assume about the members' counts: they
agree by construction, and the run stops at the first event that would
make them differ. That answers the part of `design-array.md` §16.3's
question 2 that concerns the FIFOs, without an inference that the counts
agree.

### 6.8 Timing of a shared slot

`design-timing.md` §6.2's slot function takes the mask with the records
and reduces over the sections in it:

- the length is the longest `len_s` among the clocked sections;
- the slot ends on an LS edge when any clocked section's pending record
  sets SYNC-CNTL;
- refresh follows when every clocked section's pending record allows it;
- each clocked section's pending record becomes the record of its word;
  an unclocked section's stays, and times that section's next executed
  slot, as a halt keeps the pending records of one sequencer
  (`design-timing.md` §6.6);
- page faults are counted for the clocked sections.

The reduction is a labelled reading of the cost model, identified by its
version rather than by the registry (`design-timing.md`, decisions):
every sequencer has its own clock state machine on the Nexus's high- and
low-speed clocks (SEQSCH sheets 20, 42; `design-timing.md` §6.7), and
ganged sequencers are inferred to step in the same cycle (manual §3.2).
`design-timing.md` §16.2 lists it.

**Independent partitions share the slot.** Their cores execute in the
same slots, so a slot lasts as long as the longest record among all
executing cores, whichever partition they serve. Real partitions run on
the same Nexus clocks, but each sequencer times its own words (manual
§3.3; `design-timing.md` §6.7). The coupling stretches a partition's
modeled time where the other partition's words are longer: two
partitions issuing 4-tick and 14-tick words side by side both see
14-tick slots. Partitions share one clock by the project owner's
decision, and the user-facing documentation states the coupling.
Section 15 explains why separate timelines lost.

The coupling reaches what a host sees at a stamp, not only time. Say
core 0, alone in its group, runs words that each take 4 ticks: the
first, at tick 0, clears a register, and each word of the loop after it
adds one to it. Core 1, in another partition, starts at tick 8 with
words that take 14. On a machine of one sequencer core 0's slots begin
at ticks 0, 4, 8, 12 and so on; on the shared machine the slot that
begins at tick 8 also executes core 1, lasts 14 ticks, and core 0's next
slot begins at tick 22. At 7 MHz an access stamped 429 ns has cut tick
13: after the clearing word at tick 0, the first machine has run the
loop's words that begin at ticks 4, 8 and 12, the second those at 4 and
8, so the count the access reads is 3 on one and 2 on the other, though
core 0 executes the same words in the same order on both (invariant M1).

**A stop halts every partition.** A modeled stop in any core, a
`gang-skew` in any group or an array stop of any bundle halts the whole
machine, because the cores share the slot and the array: every partition
stops at the same slot.

### 6.9 Section placement and chip offsets

Section x's chips answer to physical chip addresses x·P/(16S) onward,
because the array numbers its chips from physical chip 0 across all
sections (`design-array.md` §6.8, §7.1). The 1991 Lisp boot code guesses
exactly this before it probes: if the attached partition's first
sequencer, on Nexus port n, is configured for m processors, its
processor offset is n × m, or n × 8,192 when that is larger, for what a
comment calls board-over-board systems [ARC61 tape 2, cm-optional
`boot/beta/f6101/boot.lisp`]. On every pair of design §9.4 the two
agree with the table of section 5.1. Cold boot then finds each
sequencer's chip offset by probing, with each section answering for its
own chips alone (manual §16.4, step 8; `design-array.md` §6.8), so a
partition on a nonzero port finds its first chip where the boot code's
guess puts it: chip 2,048 for host 1's gang of sequencers 2 and 3 on a
65,536-processor machine. This answers `design-febi.md` U10's question
of the physical chip offset of a nonzero port.

**Register 2 holds the loader's values.** How the boards decode the high
chip-select bits is unknown. On the sequencer board, register 2's latch
drives its bits 1:0 as UC ID, bits 4:2 as DIM ENA and bits 6:5 as BOARD
CONFIG (SEQSCH sheet 6). UC ID and BOARD CONFIG enter the CHIPSEL PAL,
which forms chip-select bits 11:8 and takes Y-bus bits 11:8 among its
inputs, and the QTR PAL, which drives QTR and takes a delayed copy of
chip-select bits 11:8 among its inputs; DIM ENA and BOARD CONFIG enter
the DIM PAL (SEQSCH sheets 33, 34; manual §5.8). No PAL's equations are
drawn (manual §22, question 15), so on the board the placement and the
tag can both depend on register 2. The 1991 loader writes each attached
sequencer's register 2 by itself, with the sequencer's Nexus port as its
ID, the configured processors per sequencer and the attached partition's
size (manual §10.3; research survey §52, findings 4 and 5):

```text
register 2 = n | dim << 2 | config << 5 | mem << 8
```

Here n is the sequencer's Nexus port; config is 0 for 16,384 processors
per sequencer, 2 for 4,096 and 1 for any other number; dim is 0 for an
attached partition of 65,536 processors, 1 for 32,768, 2 for 16,384, 3
for 8,192 and 4 for any other size; and mem is 0, 1 or 2 for 64K, 256K
or 1M bits per processor, the 1-Mbit code until cold boot's memory probe
and the probed code after it (the loader's board-checkout flag, which
forces config 1 and dim 0, aside). On the machines of design §9.4, with
m for mem:

| Machine | Attached | config | dim | Register 2 of sequencer n |
|---|---|---:|---:|---|
| 8192/1 | 0 | 1 | 3 | 0x2C \| m << 8 |
| 16384/1 | 0 | 0 | 2 | 0x08 \| m << 8 |
| 16384/2 | 0-1 | 1 | 2 | 0x28 \| n \| m << 8 |
| 16384/2 | one | 1 | 3 | 0x2C \| n \| m << 8 |
| 32768/2 | 0-1 | 0 | 1 | 0x04 \| n \| m << 8 |
| 32768/2 | one | 0 | 2 | 0x08 \| n \| m << 8 |
| 32768/4 | 0-3 | 1 | 1 | 0x24 \| n \| m << 8 |
| 32768/4 | 0-1 or 2-3 | 1 | 2 | 0x28 \| n \| m << 8 |
| 32768/4 | one | 1 | 3 | 0x2C \| n \| m << 8 |
| 65536/4 | 0-3 | 0 | 0 | n \| m << 8 |
| 65536/4 | 0-1 or 2-3 | 0 | 1 | 0x04 \| n \| m << 8 |
| 65536/4 | one | 0 | 2 | 0x08 \| n \| m << 8 |

The model's placement (`design-array.md`'s `chip-select-decode`) and its
tags (`nexus-read-arbitration`) are those that register 2 gives with the
loader's values, and neither reads register 2; both entries' statements
say so (sections 7.3, 16.2). Register 2's sequencer ID, machine-size and
processors-per-sequencer fields are stored and read back
(`design-sequencer.md`, "Scratch RAM, registers 2 and 3, and the
sequencer EEPROM") and change nothing in the route, the placement or
the tags. Another value is outside both readings (section 2.3). The
model neither stops nor records at its write: no recovered program
writes one, and every result that rests on the placement or on a tag
records `chip-select-decode` or `nexus-read-arbitration` already, whose
statements name the condition. The machine-size code is the attached
partition's, not the machine's: a plain `cmattach` on a
65,536-processor machine attaches sequencer 3 alone, and cold boot
writes it size code 2 (section 6.14). What the code enables on the cube
wires through the DIM PAL is `design-router.md`'s (section 7.6).

### 6.10 Idle skipping, run-ahead and quiescence

**Idle skipping** (`design-sequencer.md`, "Idle skipping") covers the
running cores. A period is found when every running core is back at its
head within 32 slots (`CM2_ARRAY_PERIOD_MAX`), the head named by any
core's branch back, so that groups looping out of phase are covered
(`design-sequencer.md`, "Cores out of phase"); cores that do not run are
outside the period and
unchanged by it, and their sections are outside every bundle's mask. Run
states change only at commits (`design-sequencer.md`, "Reset, RUN, the
reset word, breakpoints") and the route only at host commits: a host
commit ends a skip, and a slot that holds a core at a breakpoint has the
effect `SEQ_FX_HOLD`, which no slot of a skipped period has. So the mask
is the same in every bundle of a period, and so are the ORs, because an
eligible period latches no error. An eligible period changes no FIFO, so
it keeps every group in step. The array's repeat of an idle bundle
advances each clocked section's count of bundles with its cycle count
(section 7.3).

**Run-ahead** needs nothing of its own: the mask travels in the bundle,
and the counts of clocked bundles are the array's, advanced by each
bundle it executes.

**Quiescence.** A section outside the mask contributes nothing to a
bundle, so it never makes a bundle active, and quiescence's "last three
bundles" counts the bundles that clocked each section
(`design-array.md` §6.15).

### 6.11 The array side

The array keeps D22's one step per bundle, and reads the mask in its
step driver alone:

- **No cycle for an unclocked section.** A section outside the mask
  gets no decoded cycle: no part acts in it, its sense pipeline does not
  advance and nothing is recorded for it.
- **Per-section counting.** Each section keeps a count of the bundles
  that clocked it, beside its pipeline and snapshotted with it. The
  pipeline's entries are indexed by that count. Every latency of section
  s counts its own clocked bundles: where `design-array.md` §6.10 says
  bundle M − j, section s takes the j-th last bundle that clocked s
  before M. In a machine of one section, and in a gang whose sections
  are always clocked together, that bundle is M − j itself.
- **The error latch.** Every slot a core executes latches its section's
  error lines, those of the third-last bundle that clocked the section.
  The scheduler keeps, for each section, the `may_raise_error` marks of
  the last three bundles that clocked it. When one is set, the slot
  makes an error inspection of the section, and it samples the lines
  only when the inspection finds one that one of the three bundles
  asserted; otherwise the latch takes zero without a sample. The marks
  decide when work runs, never a value (`design-sequencer.md`, "Sense
  samples, the error latch and run-ahead").
- **Decoding.** Sections share a decoding only among the clocked ones.
- **Sharding.** A bundle is eligible for the parallel path when each
  clocked section is: every clocked section's record decodes to a
  cycle, and each shard runs the blocks of a section on that section's
  cycle, with that section's selection and section-wide values. The
  sections need not agree. Workers leave the blocks of unclocked
  sections untouched. Unclocked sections change nothing on either path,
  and every block runs its own section's cycle on both, so the paths
  stay equal (invariant M7).

`design-array.md` §6.13 states the same eligibility (section 7.3).

**Gate G5.** A gang in lockstep issues bundles whose clocked sections'
records agree, so the array decodes once and shards the whole machine
as one: a 65,536-processor machine of four ganged sequencers costs the
array what plan gate G5's baseline assumes for 65,536 processors on the
packed engine's shards (plan, gate G5; `design-array.md` §12.1).
Independent partitions shard as well, with one decoding per distinct
record. The cores' own cost lies outside that baseline (section 12).

### 6.12 Regrouping

A host's R0 write is prepared and committed by the FEBI between slots
(`design-febi.md` §8.2, under the access cut). Before it commits, the
Nexus derives the route of the value the write would leave and calls
`cm2_seq_route_in_step()`, which compares the committed group states of
each of its groups through `seq_group_states_in_step()`, the slot's
comparison. If a group of that route is out of step, the
FEBI raises `gang-skew` through its own stop path, as it stops on other
control accesses it cannot model, with the skew the check returned, and
R0 keeps its value. Otherwise the write commits; the Nexus derives the
route again and calls `cm2_seq_route_changed()`, which advances the host
generation, and with it the derived epoch, so no preparation and no loop
summary made under the old route survives; and the commit is
a sampling boundary for every unit, because it can change every host's
lines. No core state moves.

Checking before the commit, rather than at the first use of the joined
group's lines, needs no list of uses: the FEBI samples every host's
lines at the R0 commit's own boundary, so a check at the first use
would meet the unequal lines at once, and a pending word on part of the
group would surface only at a later POP. Checking before the commit keeps
R0 unchanged and names the write that caused the stop.

The software regroups in four ways (manual §3.3; research survey §16.2,
finding 19, and §52, findings 1 to 4 and 6; ARC611
`etc.sun4/coldboot-paris` and `bin.sun4/cmattach`, static analysis):

- **attach:** `_CMI_attach_uccs_perhaps_forcefully(mask, force)`, which
  `cmattach` and the cold-boot program share, walks the sequencers of
  its mask from 3 down to 0. Unless forced, it gives up when one of them
  has its write port enabled for another host. It points its host's read
  port at each in turn, with the direct bit only when the mask holds one
  sequencer, so the read port ends on the lowest. Then
  `_CMI_set_nexus_ucc_ports(h, mask)` points every write port of the
  mask at host h with the disable bit clear; moves every other write
  port that named h, enabled or not, to the lowest host other than h
  that no enabled write port names (`_CMI_find_unused_host`), with the
  disable bit set, so each becomes a group of its own; and leaves the
  rest alone, in one R0 write whose mask covers exactly the fields it
  changes. A 65,536-processor machine attached whole from host 0 ends
  with all of R0's port fields 0 (section 6.1);
- **free:** the driver frees sequencers by setting their disable bits,
  which makes each a group of its own;
- **one at a time:** `_CMI_do_for_each_ucc_writing(fn, mask)` keeps R0
  and, for each sequencer n of the mask in ascending order, points host
  h's read port at n with the direct bit, narrows host h's write group
  to n with `_CMI_set_nexus_ucc_ports(h, 1 << n)`, points the unused
  host's read port at each other member in ascending order, so that it
  ends on the highest, and calls fn(n); it then writes the kept R0 back
  under a mask of all 24 port bits. For host 0 on a 65,536-processor
  gang, with 5 for a write port that names host 1 with the disable bit
  set:

  | Step | Host 0's read port | Write ports 3, 2, 1, 0 | R0 bits 11:0 |
  |---|---|---|---|
  | before | sequencer 0 | 0, 0, 0, 0 | 0x000 |
  | n = 0 | sequencer 0, direct | 5, 5, 5, 0 | 0xB68 |
  | n = 1 | sequencer 1, direct | 5, 5, 0, 5 | 0xB45 |
  | n = 2 | sequencer 2, direct | 5, 0, 5, 5 | 0xA2D |
  | n = 3 | sequencer 3, direct | 0, 5, 5, 5 | 0x16D |
  | after | sequencer 0 | 0, 0, 0, 0 | 0x000 |

  Host 1's read port changes in each round as well, and the last write
  restores it;
- **read each in turn:** `_CMI_do_for_each_ucc` points host h's read
  port at each attached sequencer in turn with the direct bit, then
  writes the saved R0 back; the groups do not change.

Each is an ordinary sequence of R0 writes, and the model needs no case
for any of them. The writes that join sequencers into a gang meet the
in-step check. In a normal cold boot the loader calls
`_CMI_do_for_each_ucc_writing` only from `__CMI_initialize_ucc`, with
`_CMI_setup_ucc_reg_2` as its routine, in every restart. The restart's
reset pulse, UCSR0 0x1CE, 0x1CF and 0x1CE to the whole gang, resets
both FIFOs of every member first (manual §10.2, §16.4; research survey
§52, finding 5), and the routine writes register 2 and leaves the FIFOs
alone, so the write that rejoins the gang meets empty FIFOs and passes
the check. Its other caller, `_CMI_analyze_cm_error`, runs only after
an error and without that reset. Its rejoin, like the restore of the
diagnostic `_CMI_get_ucc_state`, which cold boot runs on each sequencer
in turn after an HBUS timeout and which traps each one and reads what it
returns, passes the check when the sequencers' FIFOs end alike, their
pending output words included, and otherwise stops naming the one that
differs. A grab, or CM:Power-Up's write of R0 = 0 (research survey
§16.2, finding 19), that joins sequencers whose FIFOs earlier users left
different also stops, before the warm boot that would have cleared them
(manual §16.4); section 16.1 weighs that risk.

### 6.13 Several FEBI units

A machine of U units has U FEBI register blocks, each with its own CSR,
HSTAT, vector, EEPROM, retained transaction state and interrupt request,
each as `design-febi.md` specifies its one unit (its §5, §9.1). Unit u
answers at `febi-vme-base` plus 65,536 × u (design §9.4), is cabled to
host port u (section 5.1) and reads u in R0 bits 30:29. An access names
its unit and its offset in the unit's 64 KB block, and the session has
bounded the unit below U before the FEBI model sees it
(`design-frontend.md` §5.1; §6.5, step 2). Every unit reaches the one
Nexus, so the units share R0 to R3 and the route, and the access cut
orders their accesses like any others, because they arrive in the one
access stream (design D18).

Five rules cover what a single unit does not:

- **Placement.** The configuration admits `febi-vme-base` only when all
  U blocks fit in A24 space: base ≤ 16,777,216 − 65,536 × U, checked
  before any addition, as `design-febi.md` §14.1 checks one block.
- **Interrupt acknowledge.** An IACK at level L is offered to the units
  in ascending unit number; the first whose request is at level L
  claims it and returns its vector, and the others keep their requests,
  which stay asserted until their own conditions clear
  (`febi-irq-latched`; `design-febi.md` §9.1, §9.2). The VME bus passes
  an acknowledge down its daisy chain in slot order [VMEC1 chapter 4,
  rule 4.4, through `design-frontend.md` §6.1], and the configuration
  names no slots, so ascending unit number is a choice (*inference*
  `febi-unit-chain`), recorded when two or more units request the
  acknowledged level. The interrupt levels the funnel exports are the
  union of the units' requests (`design-frontend.md` §5.1).
- **Bus reset.** A VME bus reset reaches every unit at the access cut,
  in one commit (`design-frontend.md` §6.5, step 7). As for one unit, it
  resets neither the Nexus nor any sequencer (`design-febi.md` §10.1).
- **Posting.** Unit u's posting window is the input-FIFO window of its
  own block, offsets 0x4000 to 0x43FF (`design-febi.md` §6.5), and the
  session lists one window per unit (`design-frontend.md` §5.2). The
  session has one credit for all its windows, so the credit is the
  least of the units' credits, each computed by `design-febi.md` §6.5's
  rule from the capacity `cm2_seq_host_lines()` gives for the unit's
  host (section 6.4), once the unit's own admission passes an immediate
  push. A unit whose admission refuses one, for want of a write group
  or with its HBUS disabled for example, grants none and so holds the
  session's credit at zero: writes then go synchronously, which costs
  time, never correctness.
- **Disconnected image.** The image's entries mask an offset within a
  64 KB block, so the same entries answer in every unit's block
  (`design-febi.md` §10.2).

With one unit every rule is `design-febi.md`'s.

### 6.14 Worked examples

**Scratch-RAM sizing on a gang of four.** All four write ports name
host 0 with the disable bit clear. The loader passes
SET-SCRATCH-RAM-COUNTER the value 0xFFFFFF, of which the
macroinstruction's word keeps 0xFFFFF; W(0) is {0, 1, 2, 3}, so every
core receives it. For x = 0 to 3 the loader writes R0 so that host 0
reads sequencer x with the direct bit, pushes GET-SCRATCH-RAM-COUNTER,
which every core receives and answers with its own counter, 0x3FFF on a
16K-word scratch RAM, and pops: `source` = x, `cores` = G(x) = {0, 1,
2, 3}, so the pop waits until every core has answered, removes one word
from each and returns x's. After the fourth round every output FIFO is
empty, and the loader keeps the smallest answer, 0x3FFF, for 16,384
words (manual §16.4, step 8; research survey §52, findings 6 and 22).
Each pop records `nexus-gang-read`; every R0 write in the loop changes
only a read port, so the groups never change.

**Cold boot of a 65,536-processor gang.** The machine is 65536/4 with
one FEBI unit and 64K bits per processor; the guest's configuration
file gives four `:sizes` entries of 16,384 and the rev 3 Nexus, and the
user attaches with `cmattach -p64k` (section 7.7). The attach leaves
R0's port fields 0, the route of section 6.1's last example. Cold boot
then reaches these answers (manual §16.4; research survey §52, findings
5, 6, 10 and 11):

1. Every restart writes register 2 to each core alone, n | m << 8 for
   core n (section 6.9): 0x200 + n before the memory probe, n after it.
2. Step 2 downloads the image once, to the whole gang.
3. Step 5's chip probe writes 0x88 to chip 32b, the first chip of
   board b, and reads it back without the direct bit, one board after
   another: chip 0 answers, so OFF is 0. The upward search runs while
   b ≤ 128; at b = 128 the chip select is 0x1000, board 0's status
   register, whose tag is 0, so core 0 answers with that register,
   which is not 0x88, and the search stops: LIM is 4,096, RD 12, the
   cube address 16 bits long and the machine 65,536 processors. The
   probe's write of 0x88 aimed at that register is a LOADI and a
   STORE, and the LOADI changes nothing on the board (inference
   `board-status-loadi`; `design-array.md` §7.2; research survey §55).
   SET-PHYSICAL-REGISTERS then gives
   every core RD 12 and offset 0 in one write.
4. The memory probe reads 0x40 from the first chip of every one of the
   128 boards: 64K bits.
5. Step 8's scratch-RAM sizing, as above, gives 16,384 words.
6. The chip-offset search, FIND-UC-CHIP-OFFSET-INTERNAL, pushes one
   word without an argument and reads nothing back. Each core finds its
   own section's first chip, 0, 1,024, 2,048 and 3,072, which only the
   native API's inspection of each core's scratch RAM shows.
7. The hot-board check reads each core's UCSR1 with the direct bit, R3
   once, and the status registers of boards 0 to 127 without it, each
   answered by the core whose section holds the board; nothing reports
   a thermal warning.
8. The memory check reads the ERROR register of chips 0 to 4,095
   without the direct bit, each answered by its holder: 0xE in every
   chip.
9. The configured and probed processor counts agree, so no warning is
   printed. The attachment's shared record holds the attached mask 0xF
   (word 4), 4 sequencers (word 8), 65,536 processors (word 0xC), OFF 0
   (word 0xC8), the probed memory size (word 0xCC) and the scratch-RAM
   limit of 16,384 words (word 0xD0).

`cmattach` then prints "Attached to 65536 CM2 processors on sequencers
0-3, microcode version 6104", a line without a final period, as the
one-sequencer banner in historical/qemu/runs/coldboot-spike-4's
console log ends. The reads without the direct bit in steps 3, 4, 7 and 8
record `nexus-read-arbitration`, because the members'
replies differ. Under a lowest-member rule core 0 would answer every
read, boards 32 to 127 would read 0xFFFF, and the run would find LIM
1,024, RD 10 and 16,384 processors, with the processor-count warning
(research survey §52, finding 12).

**A plain `cmattach` on the same machine.** With neither `-p` nor `-S`,
`cmattach` asks for 512 to 65,536 processors and, the minimum being at
most 512, tries single sequencers only, sequencer 3 first; sequencer 3
is free and in range, so it attaches it alone (section 7.7; research
survey §52, finding 7). Host 0's read port names sequencer 3 with the
direct bit, W(0) = {3}, and sequencers 0, 1 and 2, whose write ports
named host 0, move to host 1 with the disable bit set, each a group of
its own. Cold boot reads with the direct bit throughout. The chip probe
finds OFF 3,072, since the chips below belong to other sections and
read section 3's undriven bus, and stops at chip select 0x1000, board
0's register, outside section 3, so LIM is 1,024. Core 3's register 2
is 0x08 | 3 = 0x00B with 64K bits (section 6.9), and the banner reads
"Attached to 16384 CM2 processors on sequencer 3, microcode version
6104". The tag decides nothing in a group of one.

**A partition of sequencers 2 and 3 on host 1.** `cmattach -S2-3`
through unit 1 points write ports 2 and 3 at host 1 and host 1's read
port at sequencer 2 without the direct bit. Each probe read answers
from the member whose section holds the chip, or from core 2 when the
chip lies in sections 0 or 1: the lowest board that answers 0x88 is
board 64, so OFF is 2,048; chip select 0x1000 names board 0, outside the
group, so core 2 answers with its undriven bus and the search stops: LIM
2,048, 32,768 processors. Each member's register 2 is 0x04 | n | m << 8.

**A gang's parity error.** Section 6.5's timeline: core 2 takes vector
0 in slot c + 1, cores 0, 1 and 3 in slot c + 2, and their bundles of
slot c + 1 mark `nexus-error-combine`.

**A gang out of step.** A 32,768-processor machine whose host 0 drives
the gang {0, 1}. Both input FIFOs hold three words in their chips behind
a full holding register, and a routine loops on a count each core reads
from its own section, 5 in section 0 and 6 in section 1. In the slot in
which core 0 leaves its loop and pops its holding register, core 1 runs
the loop's last pass. Core 0's holding register would refill from its
chips, leaving them two words against core 1's three, so
`ififo_capacity` would read 510 against 509. The in-step check of
phase 2 finds the difference before any sample; the slot commits
nothing, and the run stops with:

```text
gang-skew at cycle 81234: group {0, 1} of host 0:
  ififo_capacity: sequencer 0 510, sequencer 1 509
```

**A partition beside an idle sequencer.** A 32,768-processor machine of
two sequencers: host 0 has grabbed sequencer 0, sequencer 1's disable
bit is set and its RUN bit clear. Every slot's mask is 1; section 1's
chips, memory and pipeline stay as they are; sequencer 0 and section 0
behave as the only sequencer of a 16,384-processor machine would
(invariant M1), and modeled time is the same as for it, because no
other core executes.

**Two partitions.** A 65,536-processor machine: host 0 drives {0, 1},
host 1 drives {2, 3}, both running. Every slot's mask is 15. While host
0's partition executes 4-tick words and host 1's a 14-tick READ, that
slot lasts 14 ticks for all four cores (section 6.8). The array decodes
each partition's agreeing pair of records once and, when the bundle is
otherwise eligible, shards it with each block on its own section's
cycle (section 6.11).

**One sequencer at a time.** On a gang of four of host 0, a restart's
reset pulse empties every FIFO, and `_CMI_do_for_each_ucc_writing` runs
`_CMI_setup_ucc_reg_2` for each sequencer. For sequencer 1, R0's write
ports become 5, 5, 0, 5 (bits 11:0 0xB45, section 6.12), which leaves
{1} as host 0's write group and 0, 2 and 3 as groups of one, so the
register write, 0x001 | m << 8, reaches core 1 alone. After the fourth
sequencer, the saved R0 joins the four again; the register writes left
every FIFO alone, so the in-step check passes and the write commits.

## 7. Interfaces

Each subsection gives this design's interface with one subsystem and
what the document that owns the subsystem states for it, so that a
reader of either document finds the same contract.

### 7.1 The sequencer (`design-sequencer.md`)

```c
/*
 * Take the array samples op rests on at its cut (section 6.3): for a
 * UCSR0 READ, the global lines of each member of the read group whose
 * global source is the array; nothing for any other operation. A
 * write's halt samples follow its commit (section 6.2).
 */
cm2_status_t	cm2_seq_sample(const seq_t *seq, const seq_env_t *env,
		    const cm2_nexus_route_t *route, const cm2_seq_op_t *op,
		    cm2_seq_samples_t *samples, cm2_error_t *error);

/*
 * Resolve op's target from route, prepare the operation on every core
 * of it and choose the answering member, for a POP without the direct
 * bit by seq_tag_source(). Pure: reads committed state, route, timing,
 * op and the samples taken for it; writes only *prepared.
 */
void	cm2_seq_prepare(const seq_t *seq, const cm2_nexus_route_t *route,
	    const cm2_timing_state_t *timing, const cm2_seq_op_t *op,
	    const cm2_seq_samples_t *samples, cm2_seq_prepared_t *prepared);

/* The lines host's HSTAT, interrupts and credit read (6.4). Pure. */
void	cm2_seq_host_lines(const seq_t *seq,
	    const cm2_nexus_route_t *route, uint32_t host,
	    cm2_seq_lines_t *lines);

/*
 * Whether every group of route is in step, by committed group states.
 * On false, *skew names the lowest group out of step (6.7). Pure.
 */
bool	cm2_seq_route_in_step(const seq_t *seq,
	    const cm2_nexus_route_t *route, cm2_seq_skew_t *skew);

/*
 * An R0 write committed: advance the host generation, so the epoch. An
 * entry point, refused on a failed sequencer.
 */
cm2_status_t	cm2_seq_route_changed(seq_t *seq, cm2_error_t *error);

/* The next start tick while a core of the group runs; else UINT64_MAX. */
uint64_t	cm2_seq_next_change(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared,
		    const cm2_timing_state_t *timing);
```

Contracts:

- `cm2_seq_sample()`: called by the FEBI at the access's cut for every
  sequencer operation, before `cm2_seq_prepare()`; it resolves the group
  by the same function. It observes and samples the array only for a
  UCSR0 READ whose group has a member whose source latch selects the
  array; the samples carry the current epoch. For a PUSH it takes
  nothing, changes nothing and cannot stop or fail. A strict-mode stop
  at a sample sets `samples->stopped`, and the FEBI ends the access
  before preparation. A failed drain returns the array's status.
- `cm2_seq_prepare()`: `route` is the route of committed R0 for this
  machine, and `op->host` is below 4 (otherwise `cm2_fatal()`); the
  samples' epoch is the current one (otherwise `cm2_fatal()`). It sets
  `cores`, `source` and `arbitrated` by section 6.3's rule, `source`
  −1 for every outcome but ACCEPTED, an outcome that
  `cm2_seq_outcome_allowed()` admits for the operation
  (`design-sequencer.md` §7.2) with section 6.3's provenance, and the
  whole reply, a UCSR0 read's bit 26 included. Its `epoch` is derived,
  never maintained: `timing`'s `next_start_tick` plus the host
  generation. Every slot, stepped or skipped, moves the next start
  later; every host commit and every R0 commit advances the host
  generation; so the sum changes at every change of committed state.
- `cm2_seq_commit()` makes every refusal before it changes anything: a
  NO_TARGET, DROPPED or WAIT outcome, an epoch other than the current
  sum, or a member whose formed registers `seq_core_check()` refuses
  fails with `CM2_ERR_INTERNAL` and changes nothing. Only then does it
  hand the operation to `seq_host_batch()`, which opens the operation's
  batch, keyed by the generation it is about to commit, advances the
  host generation once, to that value, applies the prepared operation
  to every core of `cores` in that batch and ends it, before it returns,
  in one stop transition, which takes the halt sample of each member the
  operation stopped (`design-sequencer.md` §7.1); a strict-mode stop
  there sets `committed->stopped`, with the operation committed on every
  member.
- `cm2_seq_host_lines()`: `host` is below 4; it gives section 6.4's
  values, the absent values included.
- `cm2_seq_route_in_step()` reads committed group states only; the FEBI
  calls it before an R0 write commits, and restore after it derives the
  route.
- `cm2_seq_route_changed()` is called by the Nexus after every committed
  R0 write and at no other time.

What `design-sequencer.md` states for this design, by section title:

- "The FEBI interface": the declarations above, which name a host and a
  route rather than a core, with the derived epoch and the samples a
  UCSR0 read rests on, and the header `seq_port.h` that holds the types
  the FEBI shares; `cm2_seq_op_t`,
  `cm2_seq_prepared_t` and `CM2_SEQ_NO_TARGET` as section 5.4 gives
  them; the answering member by section 6.3's rule, through
  `seq_tag_source()`, private to the preparation; the provenance bits of
  section 5.4, with `CM2_SEQ_PROV_NEXUS` naming `nexus-signal-path`; and
  `cm2_seq_lines()` for one core, for inspection.
- "The FIFOs and their interface": `cm2_seq_lines_t` expanded from
  `CM2_SEQ_FIFO_LINES`, with no `time_share` member, and
  `cm2_seq_skew_t` with `cm2_seq_fifo_lines_equal()` (section 5.3); the
  output chips as their own ring type, `seq_ofifo_t`, whose slots hold a
  word and its quarter tag and whose one way in, `seq_ofifo_push()`,
  takes both; `cm2_seq_word_t` without a tag; `seq_quarter_tag()` in
  `seq_units.h` (section 5.4).
- "The FIFOs": conditions 6 and 7 read the core's own lines, which in a
  group in step are the Nexus's returned lines, under
  `nexus-signal-path`; an output push stores the quarter tag of the
  core's committed chip-select register beside the word, in the chips
  or in the pending registers, and a pop that moves the pending word
  into the chips moves its tag with it (section 5.4).
- "Scratch RAM, registers 2 and 3, and the sequencer EEPROM": on the
  board, bits 1:0, 4:2 and 6:5 drive UC ID, DIM ENA and BOARD CONFIG
  into the CHIPSEL, QTR and DIM PALs (SEQSCH sheets 6, 33, 34); the
  model stores and returns them, and its placement and tags are those
  of the loader's values (section 6.9).
- "The sequencer's internal interface": `seq_params_t.section_chips`,
  a power of two up to 4,096, which the machine sets from
  `cm2_array_section_chips()`, and its log2 in `seq_memories_view_t` as
  `section_shift` (section 5.4).
- "One slot, step by step": each core forms `seq_nexus_in_t` from the
  slot environment in phase 2, the in-step check and `gang-skew` follow
  every core's first computation and precede any sample, and phase 4
  steps the count of slots since the core was last not running (section
  6.2); a core that does not execute leaves its section out of the mask.
- "Reset, RUN, the reset word, breakpoints": the write that sets RESET
  forms no bundle; each core it reaches executes the reset word in its
  first slot after the reset is released, and that slot's mask names it
  (section 5.5).
- "A core's registers" and "Snapshot state": the count, 0 to 3, refused
  above 3 at restore; restore's in-step check; the output words' tags,
  in the schema's owner `seq_ofifo_word` and the register
  `ofifo_pending_quarter`, refused above 3, the pending tag zero while
  no word is pending (section 5.6).
- "The loop summary": the route in the slot environment, beside every
  core and every section's pending record.
- "Traps and error conditions": NEXUS ERROR and status register 1 bit
  31 from `seq_group_error()` over the core's group (section 6.5).
- "The Nexus signals": the returned global as the OR over the group, an
  inference (section 6.6), and the FIFO lines as the core's own in a
  group in step (section 6.4), for every sequencer count of design §9.4.
- "Inference marks and recording": the bits `nexus-signal-path`,
  `nexus-error-combine` (section 6.5's trap case) and
  `halted-section-unclocked` (section 6.2's cases), with the cases in
  which sections 6.2 and 6.5 record more than a result needs.
- "Sense samples, the error latch and run-ahead": error latches that
  count each section's own clocked bundles, inspected only when one of
  the section's last three bundles carries the `may_raise_error` mark
  and sampled only when one of them asserted a line (section 6.11); the
  halt sample a core takes whenever it stops running or is restored not
  running, which records `halted-section-unclocked` when its section has
  an error line pending, once for every result that rests on the line
  (sections 6.2, 6.5, 16.2).
- "Modeled stops": `gang-skew`, raised by a slot that would leave a
  group out of step or by an R0 write that would join cores that are not
  in step, because no source gives the Nexus's lines for a gang whose
  FIFOs differ (section 6.7). A slot's `gang-skew` is the sequencer's
  stop, whose record holds the skew, `host` −1 and, as `core`, the
  group's lowest member, and halts the machine as any stop of a slot
  does; an R0 write's is raised by the FEBI through its own stop path,
  with the sequencer's stop code (design D26), before the write
  commits.
- "The scheduler": the committed route, passed to every slot.
- "Idle skipping": the ORs as constants of a period, and an R0 commit
  that ends a skip through the host generation (section 6.10).
- "Registry entries": `nexus-signal-path`, `nexus-error-combine`,
  `nexus-gang-read`, `nexus-read-arbitration` and
  `halted-section-unclocked`, named as this document's entries.
- "Performance": about 31 MiB for four cores (section 12).

### 7.2 The FEBI and the Nexus (`design-febi.md`)

```c
/* The route of committed R0 for a machine of sequencers cores. */
void	nexus_route_derive(uint32_t r0, uint32_t sequencers,
	    cm2_nexus_route_t *route);
```

Its precondition is `sequencers` of 1, 2 or 4; it reads only its
arguments and fills every member of `*route` (section 6.1).

What `design-febi.md` states for this design:

- §1.4 and §14.1: the configuration admits every pair of design §9.4 and
  one to four units.
- §3.2: the Nexus model owns the route beside R0, as derived state
  (section 5.2).
- §5, §9.1, §9.2 and §10.2: several units under section 6.13's rules,
  with `febi-unit-chain` as this document's entry.
- §5.2 and §6.1: an R0 commit is a sampling boundary for every unit
  (section 6.12).
- §6.2 and §6.3: a host operation's target comes from
  `cm2_seq_prepare()`, and `CM2_SEQ_NO_TARGET` is the missing target,
  left unacknowledged.
- §6.5: each unit's credit is the capacity `cm2_seq_host_lines()`
  gives when the FEBI's one admission passes an immediate push, and 0
  otherwise; the session's credit is the least of the units' (section
  6.13).
- §7.3 and §8.2: with several sequencers, writes reach W(h); reads act
  on G(r(h)) and answer from the member section 6.3's rule names; the
  input side and the exception come from W(h), the output side from
  r(h) (section 6.4); there is no time-sharing source, since no
  register reads it.
- §8.2: before an R0 write commits, the Nexus derives the route of the
  written value and calls `cm2_seq_route_in_step()`, and a group out of
  step makes the FEBI raise `gang-skew` through its own stop path, with
  the skew the check returned and R0 unchanged; after it commits, the
  Nexus derives the route and calls `cm2_seq_route_changed()`. R0 bits
  30:29 read u on unit u.
- §7.3, §8.2 and §16.2: `nexus-signal-path` is the entry for the
  Nexus's routing and signals, owned by this document, whose statement
  includes the one-sequencer case and the read port's sequencer field,
  which selects nothing without the direct bit; the FEBI records it at
  a read without the direct bit whose field names a sequencer other
  than r(h) (sections 6.1, 16.2).
- §10.1: the write that sets RESET forms no bundle; the reset word's
  slot carries the reset to the array side (section 5.5).
- §16.1: the FEBI records `GANG_READ`, `ARBITRATION`, `GROUP_ERROR` and
  `HALTED_SECTION` as it records every sequencer provenance bit.
- §16.3: U10 is answered by section 6.9.

### 7.3 The array (`design-array.md`)

The array's interface takes the mask and the groups in the bundle and
refuses bad ones: `cm2_array_issue()` returns `CM2_ERR_INVALID`, with
the array unchanged, for a mask that is zero or names a section the
machine lacks, and for groups that are not canonical
(`cm2_bundle_groups_canonical()`); `cm2_array_repeat()` returns
`CM2_ERR_INTERNAL`, issuing nothing, for a period whose bundles clock
different sections, which no producer issues. What `design-array.md`
states for this design:

- §5.1 and §6.1: the bundle carries `clocked`; the step driver decodes
  and steps only the clocked sections, and seeks agreement among them
  only.
- §5.6: `recent[]` is indexed by the section's count of clocked bundles
  modulo 3; the count sits beside the pipeline and is recorded and
  restored through the same function.
- §6.10: bundle M − j of section s is the j-th last bundle that clocked
  s before M, in the sample table and in the recording rules; the
  Nexus's OR over a gang is section 6.6's.
- §6.8 and §7.1: the machine creates its array with `first_chip` 0
  (section 5.1), so section x starts at physical chip x·P/(16S);
  `first_chip` stays a creation parameter for the test machines of
  invariant I14. `cm2_array_section_chips()` returns the chips per
  section, P/(16S), the value the array computes once at creation and
  places chips by; the machine hands it to `seq_create()`, so the
  quarter tag's bits come from the same value (section 5.4, invariant
  M8).
- §6.13: eligibility holds per clocked section; each shard runs each
  section's blocks on that section's cycle, with per-section
  section-wide values, and leaves the blocks of unclocked sections
  untouched (section 6.11).
- §6.15: quiescence's last three bundles count per section;
  `cm2_array_repeat()` advances each clocked section's count with the
  cycle count.
- §7.1: `cm2_array_issue()` refuses a bad mask or groups that are not
  canonical with `CM2_ERR_INVALID`; `cm2_array_sample()` takes each
  section's position from its count; a sequencer reset reaches the
  array only through the reset word's slot bundle.
- §7.3: every clocked section steps in the same cycle, and a section
  outside the mask does not step; diverging control flow is section
  6.7's.
- §5.8 and §5.9: test programs may name `clocked`, every section by
  default, and each clocked section's group with `group.s=`, by default
  one group named by the lowest clocked section.
- §16.2: `chip-select-decode` states section 6.9's placement for
  register 2 holding the loader's values, each sequencer's ID its Nexus
  port and its processors-per-sequencer code the configured size; its
  evidence adds that register 2's ID and configuration fields drive UC
  ID and BOARD CONFIG into the CHIPSEL PAL (SEQSCH sheets 6, 33).
- §16.3, question 2: answered by section 6.7. Cores on different paths
  keep executing with their own records; a group's FIFO lines stay equal
  or the machine stops with `gang-skew`; an error in one section traps
  the whole group, the faulty core first for a parity error (section
  6.5); no inference that counts agree is needed.
- §12.1: independent partitions shard, with one decoding per distinct
  record.

### 7.4 The cost model (`design-timing.md`)

What `design-timing.md` states for this design:

- §6.2: `cm2_timing_slot()` takes the mask and reduces over the clocked
  sections, keeping each unclocked section's pending record (section
  6.8).
- §6.6: halted time is the machine's when no core runs; a core that is
  not running keeps its pending record while other cores run.
- §6.7: the slot that several sections share is section 6.8's, for
  every sequencer count of design §9.4.
- §16.2: the shared slot is a labelled reading of the version: "a slot
  that several cores share lasts as long as the longest of their
  records, ends on an LS edge when any of them sets SYNC-CNTL, and is
  followed by refresh when all allow it", from this document's section
  6.8; its evidence is that every sequencer's clock state machine runs
  on the Nexus's clocks (SEQSCH sheets 20, 42) and that ganged sequencers
  are inferred to step together (manual §3.2); the Nexus drawing and the
  clock state machine's program would settle it.

`halted-section-unclocked` is a registry entry of this document, not a
labelled reading of the cost model: it decides array state, not time.

### 7.5 The bundle (`design-microword.md`)

§5.5's bundle carries `clocked` and `group` (section 5.5). Formation
fills each section's record and timing record; the mask and the groups
are set by the slot's effects phase from the cores that execute and the
route, not by any core's formation, so no core can set another's bit or
join another's group. The mask lies outside the section records, which
the field table generates, so the records' rule that zero is idle does
not reach it: a zero mask is refused instead. A sequencer reset forms no
bundle of its own; the cores it reaches execute the reset word, whose
slot bundle names them in its mask like any core that executes.

### 7.6 The router (`design-router.md`)

The cube wires and the NEWS grid join sections (manual §3.2), so this
design asks `design-router.md` to define, for every wire whose ends lie
in two sections, what a clocked chip receives from a chip of an
unclocked section and across a boundary between two groups, and that
the result is a function of the bundle and the state before it,
whatever order sections and shards are stepped in (design D22).
`design-router.md` §6.1 answers, under design D29:

- A wire joins two chips only when both ends' sections are clocked and
  in one group, which the bundle names (section 5.5). Any other wire is
  cut: the pin carries only the latching chip's own drive, 0 when it has
  none, and the chip records the inference `cube-group-cut`. No source
  settles what crosses a cut wire, and a stop would halt routing and cold
  boot in any partition whose neighbour idles: the 1991 software latches
  all twelve cube pins in every llsr and every cube swap, and CMIS calls
  the values of pins a transfer does not use undefined and discards them
  (CMIS p. 42).
- Register 2's machine-size code reaches the DIM PAL as DIM ENA, beside
  BOARD CONFIG and THIS QTR, and the PAL drives the lines the drawing
  names XDIM 8 ENA to XDIM 11 ENA (SEQSCH sheets 6, 34; DEF5 p. 16 calls
  the field dimension enables). The PAL's equations are not drawn, so
  the code changes nothing on the wires. The loader writes the attached
  partition's size code (section 6.9), so for its values the code and
  the group cut describe the same partition, and the group cut makes
  each group the machine it would be alone (design D25).
- A section's chips send, and raise their sends' stops, only when a
  clocked section of their own group latches, which the step derives
  from the bundle's records and groups alone; so what a group's chips do
  never depends on another group's latch.
- One resolution over every chip's drive, run once per latching bundle
  after every drive, makes the result independent of the order in which
  sections and shards are stepped.

### 7.7 The front end (`design-frontend.md`)

The front end's part of this design:

- §5.1 and §5.2: units are FEBI windows of the one front end, at
  `febi-vme-base` plus 65,536 × u (design §9.4), with one posting window
  each, in its one access stream; the session's one credit is the least
  of the units' credits (section 6.13).
- §6.5, step 7, and the module table: a bus reset reaches every unit in
  one commit, and an acknowledge is offered to the units that request
  its level in daisy-chain order, which the FEBI model takes as
  ascending unit number (`febi-unit-chain`).
- §6.9: the guest-configuration generator describes the whole machine:
  S sequencers on Nexus ports 0 to S − 1 with P/S processors each, which
  of them have FPUs, the rev 3 Nexus, and, for each unit u, the guest's
  host name on host port u, with u as the FEBI number. The 6.1 runtime
  matches only host entries that give the FEBI number, and in exclusive
  mode checks that an entry's position in the host list equals the host
  port the Nexus reports (manual §16.6; research survey §35). The exact
  keys follow manual §16.6. The sequencer count comes from `:sizes`
  alone, the position of its last non-`nil` entry plus one; `:uccs` is
  not read (manual §16.6), so a 65,536-processor machine needs four
  `:sizes` entries of 16,384 and nothing else that names four
  sequencers (research survey §52, finding 13).
- The launcher's scenarios and the user-facing documentation: a plain
  `cmattach` attaches the highest-numbered free sequencer alone,
  sequencer 3 of 16,384 processors on a 65,536-processor machine. The
  whole machine needs `cmattach -p64k`, which `-p64K` and `-p65536`
  spell the same, or `-S0-3`; `-p` asks for at least that many
  processors and may not be combined with `-S` (manual §16.3; UG61
  pp. 37, 41, 233; research survey §52, findings 7 and 8). The banner
  then reads "Attached to 65536 CM2 processors on sequencers 0-3,
  microcode version 6104" (research survey §52, finding 9). A
  scenario that boots the 65,536-processor machine attaches with
  `-p64k` and checks that banner (section 6.14). On the
  32,768-processor machine of two sequencers a plain `cmattach`
  attaches sequencer 1 alone, and `-p32k` or `-S0-1` attaches the
  pair, whose banner reads "Attached to 32768 CM2 processors on
  sequencers 0-1, microcode version 6104" (derived for two sequencers
  from research survey §52, findings 7 to 9, which read the four).

### 7.8 Configuration

This design has no key of its own. `processors` and `sequencers` take
the pairs of design §9.4, and `febi-units` 1 to 4, with the base check
of section 6.13. No key names a partition, a group or a cabling:
partitions come from R0 (section 6.1), and the cabling is part of the
topology (section 5.1). The quarter tag's bits follow from `processors`
and `sequencers` (section 5.1), so no key names them either.

### 7.9 The native API, `cm2-emu boot` and tools

- The native API's register calls name a FEBI unit and enter the
  funnel like any access (design §9.3), so they follow R0 too.
- `cm2-emu boot` loads through unit 0 as the recovered loader does
  (`design-sequencer.md`, "`cm2-emu boot`, the native loader"). It writes
  R0 with 0, so host 0's write group holds every core. It writes
  register 2 to each core in turn with that core's own sequencer ID,
  routing host 0's writes to one core at a time and then writing R0
  back to 0, as the loader does through `_CMI_do_for_each_ucc_writing`
  and `_CMI_setup_ucc_reg_2` (section 6.12). Its value is section 6.9's
  for the whole machine attached, n | dim << 2 | config << 5 | mem << 8
  with dim the machine's size code and mem the configured memory's
  code, the value cold boot leaves on a correctly configured machine.
  Its R0 values differ from the loader's in fields the register writes
  do not use: it disables the other write ports with host 0's number
  rather than an unused host's, and leaves host 0's read port alone.
  Every one of these R0 writes splits or rejoins cores whose FIFOs the
  reset emptied, so none meets `gang-skew`. One download then fills
  every core's control store, and `cm2-emu boot` checks every core's
  store digest (`design-sequencer.md`, "Control-store identity") rather
  than reading one reply per word as the loader does. It accepts the
  strict switch `-I`.
- The native API's inspection of state (design §9.3) reads the route:
  each group, each host's write group and read source, each core's run
  state and each group's FIFO lines; where it shows a core's output
  words it shows their quarter tags with them, and its inspection of
  each core's scratch RAM shows the chip offset each core found
  (section 6.14). A trace shows each bundle's mask and groups beside
  its records.

### 7.10 Snapshots and traces (`design-snapshot.md`)

The core's count of slots since it was last not running and its output
words' quarter tags belong to the core's snapshot; each section's count
of clocked bundles belongs to the array's; traces carry each bundle's
mask and groups. The scheduler's error marks are no state and stay out
of both (section 5.6). Restore derives the route, refuses a group out of
step and refuses a tag above 3 (section 5.6). `design-snapshot.md` owns
both formats: the snapshot's layout digest covers the two counts and the
tags, the slots' count and the tags through the sequencer's schema and
the clocked bundles' through the array's item tables (decision D28), and
a trace's format version covers the mask and the groups.

### 7.11 The architecture (`design.md`)

What `design.md` states for this design:

- **D2:** the bundle's section records are generated from the field
  table, and the mask of the sections it clocks, which no field
  declares, is set by its producer (section 5.5).
- **§4.1:** in a machine of several sections each sequencer drives its
  own section, with the mask beside the records; a sequencer reset
  reaches the array side only through the reset word, which the
  sequencer executes in its first slot after the reset is released.
- **§4.2:** each sense output's latency, the error's included, counts
  the bundles that clock the output's section (section 6.11); the write
  that sets RESET forms no bundle.
- **§9.2:** the Nexus model connects up to four front ends, the FEBI
  units of the one modeled front end, to the sequencer sections; R0's
  ports group the sequencers into partitions; every host operation acts
  on one whole group; a POP without the direct bit answers from the
  member whose section its word's quarter tag names (*inference*,
  section 6.3); a gang stays in step, with equal FIFO lines and a
  pending output word on all or none, or the machine stops; diverging
  control flow, independent partitions and several front ends are
  sections 6.7, 6.8 and 6.13's.
- **§9.4:** `processors` and `sequencers` name a machine the CM-2 was
  built as; unit u is cabled to Nexus host port u; every unit's block
  lies inside A24 space (section 6.13).
- **§14:** the row for this document.
- **§15, D25:** partitions are derived from committed R0, never
  configured; every host operation acts on one whole group through one
  prepared operation; a POP without the direct bit answers from the
  member that its word's quarter tag names, a tag the push forms from
  the pushing core's chip select and the section size that places the
  sections; the members of a group stay in step, with equal FIFO lines
  and a pending output word on all or none, or the machine stops with
  `gang-skew`; each section changes only in bundles its own sequencer
  clocks. The reason: a group of one executes as the single-sequencer
  machine by construction, its slots falling later in modeled time
  where other partitions' words are longer (section 6.8); a gang's read
  of a chip answers from the section that holds it, as the 1991 cold
  boot needs to size a gang (section 6.3); no Nexus composite of unequal
  FIFO lines is needed, which no source gives; and the sequencer, the
  FEBI, the array and the cost model each read one derived fact instead
  of a list of partition cases (section 3.1).

### 7.12 The front panel (`design-panel.md`)

`design-panel.md` states that the machine's array starts at physical
chip 0 (section 5.1), so its `first_chip` is 0 and light m is physical
chip m across every section, and that the row of its reading D4 on how
ganged sections number their chips rests on section 6.9's placement. A
light whose section a bundle does not clock keeps its latch, and its lit
cycles go on counting the machine's cycles, as a latched LED stays lit.

## 8. Compatibility and migration

A machine of one sequencer and one unit behaves as `design-sequencer.md`
and `design-febi.md` specify, through the interfaces section 7 gives in
their group form (requirement N2, invariant M1). What this design adds
is visible only between modules, and each item reduces to those
documents' form on such a machine:

- `cm2_seq_op_t` names a host, and the sequencer resolves the group;
  with one sequencer and power-up routing the group is {0} and the
  source 0.
- The output chips become their own ring type, which keeps a quarter
  tag beside each word, and the sequencer takes the array's chips per
  section at creation; `cm2_seq_word_t` and the FEBI's view of a word
  do not change. A machine of one sequencer stores a tag with every
  output word, and the tag never decides anything, since a group of one
  has one member to answer (invariant M1).
- The bundle carries `clocked`, which is 1 in every bundle of a machine
  of one section. Traces carry the mask and the groups; the array's
  snapshot carries each section's count of clocked bundles, and the
  sequencer's its cores' counts of slots and its output words' tags
  (section 5.6), so `design-snapshot.md`, which owns both formats,
  covers them by the snapshot's layout digest and the trace's format
  version. A snapshot whose layout lacks the tags fails the layout
  digest and is refused, as any snapshot of another layout is (decision
  D28).
- The registry entry `nexus-signal-path`, which `design-febi.md` §7.3
  and §8.2 and `design-sequencer.md` ("Inference marks and recording")
  record for one sequencer, states the Nexus's routing for every
  sequencer count, the read port's sequencer field included; on a
  machine of one sequencer its statement reduces to theirs (section
  16.2).
- `design-sequencer.md`'s labelled reading of a sample across a halt is
  the entry `halted-section-unclocked`, so a one-sequencer run records
  it in the first slots after the core runs again, where those slots
  sample their section's read data or global lines or latch a nonzero
  error (section 6.2).
- `cm2_seq_lines_t` has no `time_share` member; nothing outside the core
  reads the time-sharing state (section 5.3).

Snapshots carry nothing else of this design's: R0 is canonical in
`design-febi.md` and the route is derived. Configurations take no key.
Recorded access streams keep their format, because every access names
its unit and its offset (`design-frontend.md` §5.1).

## 9. Failure handling, diagnostics and debuggability

Each failure, with how it is detected, what it leaves and what the user
sees:

- **Invalid configuration** (a pair outside design §9.4, a unit count
  outside 1 to 4, a base whose U blocks do not fit in A24 space): the
  configuration parser refuses it before a machine exists, with a
  message naming the key (`design-febi.md` §14.1; section 6.13).
- **A host operation with no target** (an empty write group, no read
  source): the preparation's outcome is `CM2_SEQ_NO_TARGET`, and the
  FEBI leaves the transaction unacknowledged, so the guest's access
  takes the bus timeout path of `design-febi.md` §6.3; no core changes.
- **A member stops** (`control-store-busy`, `register-mode-3`,
  `nvm-access`, `push-in-reset`): the group's preparation is STOP; the
  commit raises the stop and halts the machine with no member changed,
  and the message names the core, for example
  `sequencer 2: control-store-busy`.
- **A gang out of step** (`gang-skew`). Raised by a slot, it is the
  sequencer's stop: its record holds the skew, `host` −1 and, as
  `core`, the group's lowest member; it leaves the slot uncommitted and
  halts the machine at the slot's start, with the previous slot's
  bundle drained, as any stop of a slot does. Raised by an R0 write, it
  is the FEBI's stop, with the skew `cm2_seq_route_in_step()` returned:
  it leaves R0 unchanged and ends the access as a stopped run
  (`design-febi.md` §7.1). The message names the cycle or the R0
  write and its host, the group, the two cores, the first line that
  differs and each core's value (section 6.14).
- **An invalid snapshot** (a core's count above 3, a group out of step,
  an output word's tag above 3, a pending tag other than 0 while no
  word is pending): restore refuses it with the snapshot error, naming
  the core, the group and the line, or the field, and no machine is
  built.
- **A caller bug** (a host above 3; a commit of a NO_TARGET, DROPPED,
  WAIT or stale preparation; a section size other than 512 or 1,024
  chips at creation): `cm2_fatal()` for the first and the last,
  `CM2_ERR_INTERNAL` with nothing changed for the others, as for any
  operation out of range (`design-sequencer.md`, "The FEBI interface").
- **A malformed bundle** (a mask that is zero or names a section the
  machine lacks, or groups that are not canonical):
  `cm2_array_issue()` refuses it with `CM2_ERR_INVALID`, and the array
  is unchanged; a repeat whose period mixes masks, which no producer
  issues, is refused with `CM2_ERR_INTERNAL`, issuing nothing.
- **A read answered by a member that does not hold the data** (members'
  tags that differ, or a tag naming no member): not a failure of the
  model, which answers by section 6.3's rule; the read records
  `nexus-read-arbitration` wherever the members' replies differ, so a
  maintainer finds every value the choice decided.

Every value of R0 is a valid route, so no guest write puts the Nexus in
an error: a host with no group sees its operations time out, as
`design-febi.md` §6.3 models an access with no target
(`febi-missing-target`), and a write that would join unequal cores stops
the machine. `gang-skew` is this design's one modeled stop; the router
design answers section 7.6 with a recorded inference, not a stop.

**Diagnostics.** A stop names its core or its group. The native API's
inspection of state (design §9.3) reads the route, each core's run
state, each group's FIFO lines and the tag of any output word it shows;
traces show every bundle's mask, groups and records, and the array's
agreement test shows where members' records diverged. The inference
record shows `nexus-gang-read`, `nexus-read-arbitration`,
`nexus-error-combine` and `halted-section-unclocked` at the cycle they
first decided a result, so a maintainer can find where a read relied on
the gang rule, where a tag chose the answering member, where an error
trapped through the Nexus and where a halted section mattered. A cold
boot that sizes a gang smaller than configured prints the loader's
processor-count warning, and the record then shows which probe reads the
tags decided.

## 10. Security

The project's posture here is the user's: "This is a fun toy, not
security project". The design holds to design §2.4's guarantee that no
guest action causes host undefined behavior:

- **Inputs.** R0's port fields come from guest writes; derivation reads
  2-bit numbers and single bits, so every index is below 4 by
  construction, and it masks every group with the existing sequencers.
  A quarter tag comes from the guest's chip-select value, reduced
  modulo 4 when it is formed, and from a snapshot, where restore
  refuses a value above 3. The session bounds the unit below U before
  the FEBI model sees it (`design-frontend.md` §6.5, step 2;
  `design-febi.md` §10.3).
- **Funnel.** The route and the tag are the only paths from a guest
  value to a core index. The route's masks name existing cores only, by
  derivation; every reader of a host's entries checks the host below 4
  before indexing them (section 5.4); and `seq_tag_source()`, the one
  function that turns a tag into a core, uses it as a core index only
  after finding its bit in the group's mask.
- **No recursion, no parser, no subprocess, no secret.** The design adds
  no input format; the in-step check compares bounded counts.
- **Residual.** A guest can couple two partitions' modeled time, can
  read another partition's sequencer with R0's direct bit, which exists
  for that (section 6.1), can choose which member of its own group
  answers a POP through its chip selects, and can stop the machine with
  an R0 write that joins unequal cores; a crafted snapshot can hold
  tags that no push formed, which choose the answering member the same
  way. None of these crosses the host boundary.

## 11. Verification and testing

### 11.1 Map

| Requirement or invariant | Tests |
|---|---|
| F1, N2, M1 | 11.2 topology; 11.3 group-of-one differential |
| F2, M2, M5 | 11.2 route, group operations, answering member; 11.3 group logs |
| F3, M3 | 11.3 lockstep, call order |
| F4, M6 | 11.2 in-step checks; 11.3 in-step property |
| F5 | 11.2 host lines, recording |
| F6, F7 | 11.2 traps, global; 11.5 pinned |
| F8 | 11.5 loader patterns |
| F9, M4 | 11.2 frozen section |
| F10 | `design-array.md` §11.2 chip selection; 11.5 |
| F11 | 11.2 units |
| F12 | 11.2 recording |
| F13 | 11.2 gang probe; 11.5 the 65,536-processor cold boot |
| M8 | 11.2 quarter tags, gang probe |
| N1, M7 | 11.4 engine pairs |

### 11.2 Unit tests

- **Route.** Every value of R0's twelve write-port bits, with every
  read-port field of each host, for S = 1, 2 and 4: groups partition
  the sequencers; W(h) holds exactly the enabled sequencers naming h;
  r(h) follows section 6.1; nothing names a sequencer at or above S.
- **Topology.** Each pair of design §9.4 builds a machine with S cores,
  S sections of P/S processors and section x's first chip at
  x·P/(16S); unit u reads u in R0 bits 30:29.
- **Group operations.** A push to a group whose members are full is
  dropped on all; a POP on a gang removes a word from every member and
  returns the answering member's; a READ of UCCSD while one member runs
  stops with that core named; a host with no write group gets NO_TARGET
  for a push; the host generation, and with it the derived epoch,
  advances once per commit; a preparation committed across an R0 write
  or across a slot fails with `CM2_ERR_INTERNAL`.
- **Quarter tags.** For the machine of every pair of design §9.4, built
  through the machine's creation path, and all 8,192 chip-select values,
  the tag `seq_quarter_tag()` forms from the sequencer's
  section shift names the section in which `selected_chip()` finds the
  chip or board in the machine's array, wherever one does (invariant
  M8). A word pushed to the chips and a word pushed as the pending word
  carry the tag of the chip select committed before the pushing slot:
  a push after the word that loads the register takes the loaded
  value, and a word assembled from halves takes the register as its
  push finds it. That no word is tagged from a chip select it loads
  itself holds by construction: a microword has one Y-bus destination,
  so a word that loads the chip-select register pushes nothing. A
  pending word keeps its tag when a POP moves it into the chips, the
  chip select having changed in between; a ring that wraps past slot 511 keeps
  each tag with its word. Restore refuses an output word's tag of 4 or
  more and a pending tag other than 0 while no word is pending, and a
  snapshot's tags survive a save and restore unchanged.
- **Answering member.** On a gang of four: a POP with the direct bit
  returns the named member's word whatever the tags; a POP without it
  returns the word of the member the lowest member's oldest tag names,
  for each of the four tags; a tag naming a sequencer outside a gang of
  two returns the lowest member's word; when the members' oldest words
  carry different tags, the lowest member's tag decides; a register read
  without the direct bit returns the lowest member's value; a group of
  one returns its member's word for every tag. `ARBITRATION` is set on
  each of these reads exactly when the members' replies differ, and
  never on a read with the direct bit. A POP that waits or a READ that
  stops leaves `source` at −1.
- **Read port field.** A read without the direct bit whose read port
  names a sequencer other than r(h) records `nexus-signal-path`, on one
  sequencer and on a gang; one whose field names r(h) records it only
  where another rule does (a UCSR0 read, a host line).
- **Gang probe.** A 65,536-processor gang runs a test routine that
  takes a chip-select value from its input FIFO, writes 0x88 to the
  temporary bit of the chip it names, reads it back and pushes the
  value, cold boot's chip probe (manual §16.4, step 5). Driven through
  native-API host operations for b = 0 to 128 with chip select 32b,
  reads without the direct bit return 0x88 for boards 0 to 127, and at
  0x1000 board 0's status register, answered by core 0. The same reads
  with the direct bit naming sequencer 0, the answer a lowest-member
  rule gives, return 0x88 only below chip 1,024, which pins why the
  reading matters (section 6.14).
- **Host lines.** The input side from the lowest member of W(h), the
  output side from r(h), the exception as the OR over W(h) with the
  channel error, absent values for an empty group; for random in-step
  states, HSTAT's input ready holds exactly when a push is accepted, and
  the credit never exceeds the pushes that succeed.
- **In-step checks.** A slot in which one member of a gang pops and the
  other does not raises `gang-skew`, issues no bundle and leaves every
  core and the cost model unchanged; an R0 write joining two cores with
  different output word counts raises `gang-skew` and leaves R0
  unchanged; the same write after the counts agree commits; the message
  names the line and both values. A slot that leaves one member of a
  gang holding a pending output word and another not, the other
  executing or halted, raises `gang-skew` naming `ofifo_pending_valid`,
  and so does an R0 write that would join such cores; pending words of
  different values keep a gang in step.
- **Errors.** `seq_group_error()` on one member gives its error and no
  difference; section 6.5's parity timeline, with traps disabled on one
  member, which then does not trap; `nexus-error-combine` marked by the
  members that trap through the Nexus. A gang of two whose member 1 is
  held at a breakpoint with an error line pending in its section: the
  hold's halt sample records `halted-section-unclocked`, with member 1's
  CM errors masked and unmasked; member 0's trap decisions read NEXUS
  ERROR as committed, take no vector 0 and record nothing; an HSTAT read
  and an interrupt decision over the write group carry no
  `HALTED_SECTION`; after member 1 runs again and latches the line,
  NEXUS ERROR traps the group.
- **Global.** Shift-register sources on four cores with distinct values:
  after 32 shifts each holds the OR; a halted member whose source is the
  array and whose frozen lines are 1, beside executing members whose
  outputs are 0, sets `global_halted` and the word marks
  `halted-section-unclocked`. In a gang of two whose member 1 runs again
  after a breakpoint hold, member 0's word that takes the returned
  global, sampling member 1's lines, marks the entry in member 1's first
  three slots and not after them, and member 0's word that samples only
  its own read data marks nothing. A UCSR0 read of a gang whose running
  member's section global is 0 while a member held at a breakpoint keeps
  a section global of 1 returns bit 26 as 1 and carries
  `HALTED_SECTION`; with both globals 0 it returns 0 and carries
  nothing; with both members taking the global from their shift
  registers it makes no array call (section 6.3).
- **Frozen section.** A four-section machine with core 2 halted: section
  2's digest, pipeline and count of clocked bundles are unchanged over
  random slots of the other cores; after RUN, core 2's first slot
  samples the values its pipeline held at the halt, and those of its
  first three slots that sample, and no slot after them, mark
  `halted-section-unclocked` (invariant M4). The write that halted core
  2 recorded the entry through its halt sample exactly when one of
  section 2's last three bundles asserted an error line, and a UCSR1
  read during the halt takes no sample and records nothing.
- **Units.** With two and four units: unit u reads u in R0 bits 30:29
  and its pushes reach W(u); an IACK that units 1 and 3 request at one
  level is claimed by unit 1 and records `febi-unit-chain`, and the next
  one at that level, once unit 1's conditions clear, by unit 3; a bus
  reset resets every unit; the credit is the least unit's, and zero
  while one unit has no write group; the disconnected image answers
  every unit's CSR and HSTAT; a base whose blocks pass 2^24 is refused.
- **Recording.** Each entry of section 16.2 is recorded in its stated
  cases, its over-records included, and in no case where the members
  agree, or, for `febi-unit-chain`, where one unit requests the level.
- **Register 2.** `cm2-emu boot` on each pair of design §9.4 leaves each
  core's register 2 at section 6.9's value for the whole machine
  attached, 0x000 to 0x003 plus the memory code on a 65,536-processor
  machine; a test helper composes section 6.9's value for a partition
  of any size, which the attach tests of section 11.5 compare.

### 11.3 Property and differential tests

- **Group of one.** Random host traffic, cold boot fixtures and random
  microcode on a one-sequencer machine and on a four-sequencer machine
  whose sequencer 0 is alone with the others halted: core 0, section 0,
  every reply, the record and modeled time match (invariant M1, first
  degree).
- **Group of one beside running partitions.** The same, with the other
  cores running random microcode of their own, and every host operation
  issued between the same pair of core 0's slots on both machines, at a
  stamp derived from each machine's own slot boundaries: core 0 after
  each of its slots, its monitor counting slots, section 0 and every
  reply match, while modeled time may not (invariant M1, second degree).
  A companion case issues one access at a fixed stamp, 429 ns, after
  section 6.8's loop, and expects the two counts that section gives, so
  the coupling it describes is pinned rather than hidden.
- **Lockstep.** A four-section machine whose sections hold identical
  memory and whose cores start identical, driven by random host traffic
  through W(0): every bundle's four records agree, every core's state
  equals the others', no stop occurs, and each section equals the one
  section of a one-sequencer machine given the same traffic.
- **Call order.** Random gangs with differing data and random
  regroupings between slots, cores computed in all 24 orders: identical
  results, stops included (invariant M3).
- **Group logs.** Random R0 writes and host operations: between R0
  commits, members of a group have identical operation logs
  (invariant M2).
- **In step.** Random host traffic, microcode with per-section data and
  random R0 writes on two- and four-sequencer machines: after every slot
  and operation every group is in step, and every stop is a `gang-skew`
  raised by the event that would have broken that (invariant M6).

### 11.4 Engine pairs

The pairs of design §12.1 run on two- and four-section machines with
random masks, diverging records, two partitions and regroupings:
sharded against one thread, run-ahead against lockstep, idle skipping
against stepping, the packed array against the scalar one and posted
against synchronous input-FIFO writes, each bit for bit with modeled
time (invariant M7).
The run-ahead and idle-skipping pairs also run on the sequencer's rig,
which builds two and four cores without the FEBI and derives each route
with `nexus_route_derive()` from an R0 value the test names
(`design-sequencer.md` §11.4).

### 11.5 Pinned tests and tests with the recovered files

- The parity timeline of a gang, citing DEF5 p. 30 and companion §4.7.
- The global OR after 32 shifts, citing manual §7.6.
- The loader's scratch-RAM sizing through the native API, followed by
  step 8's SPRINT configuration read, citing manual §16.4, step 8, and
  research survey §52, findings 6 and 23: every round answers 0x3FFF,
  no output word remains after the fourth, the read that follows
  returns the register the test wrote, and no stop occurs.
- The loader's R0 sequences, citing research survey §52, findings 1 to
  5: `cmattach -p64k`'s attach on a machine whose R0 is 0 leaves the
  route of section 6.1's last example; a restart's reset pulse, then
  the five R0 values of section 6.12's table, each followed by a
  register 2 write, reach only the target core with n | m << 8, and the
  restoring write passes the in-step check; the reads of each sequencer
  in turn answer from it.
- With the user's files (skipped, with a message, without them): cold
  boot of the 65,536-processor machine of four sequencers through
  `cmattach -p64k`, which prints section 6.14's banner and leaves
  section 6.14's shared record, with OFF 0, LIM 4,096, RD 12 and the
  chip offsets 0, 1,024, 2,048 and 3,072 in the four cores' scratch
  RAM, and `cmverify` on it, the plan's full-size criterion; a plain
  `cmattach` on the same machine, which attaches sequencer 3 with OFF
  3,072, LIM 1,024 and register 2 0x00B; `cmattach -S2-3` through unit
  1, which finds OFF 2,048 and 32,768 processors (research survey §52,
  findings 7 to 12). On the 32,768-processor machine of two sequencers,
  `cmattach -p32k`, which attaches the pair and prints the banner of
  section 7.7 with 32,768 processors, and a plain `cmattach`, which
  attaches sequencer 1 alone, 16,384 processors; on the
  16,384-processor machine of one sequencer, a plain `cmattach`, which
  attaches sequencer 0, 16,384 processors (derived from the same
  findings).

### 11.6 Fuzzing and sanitizers

A fuzz target drives random R0 writes, random host operations on random
units and random microcode on two to four cores: only modeled
conditions, `gang-skew` among them, never a crash, under
`make check-asan` and `make check-ubsan`. The sequencer's fuzz target
runs the same mix on its rig, by host rather than by unit
(`design-sequencer.md` §11.6). Sharded runs of machines of
several sections, two partitions included, run under `make check-tsan`.

## 12. Performance

**Cost model.** A slot costs, for each running core, its interpreter
step and its formation; for each group with a running member, the ORs of
errors and, when a word needs it, of global outputs; for each executing
core, its comparison in the in-step check; one call of the slot
function; and the array's step, which decodes once per distinct clocked
record.

| Part | Number | Kind and source |
|---|---|---|
| interpreter, per core | 25 ns | budget, `design-sequencer.md`, "Performance" |
| formation, per section | 4.1-5.4 ns | measured, host measurements §4 |
| slot function | 5 ns | budget, `design-timing.md` §12 |
| ORs, per group | 2 ns | estimate: two ORs over at most four bytes |
| in-step check, per executing core | 1 ns | estimate: ten small comparisons |
| mask | 1 ns | estimate: one OR per executing core |
| array, 64K, 8 shards | about 800 ns | estimate, `design-array.md` §12.1 |
| array, 64K, 1 thread | 1,976-2,081 ns | measured, host measurements §21 |
| R0 write: two derivations, one in-step check | 50 ns | budget |
| group prepare, 4 cores | 100 ns | estimate, upper bound |
| answering member by tag, per POP without the direct bit | 2 ns | estimate: one peek at a FIFO head and a mask test |
| quarter tag, per output push | under 1 ns | estimate: a division by a power of two and a mask, stored in the word's slot |

The sharded figure is the per-bundle term of a long run on eight shards,
about (600 + 170)n + 1,000 ns for n bundles, a projection that assumes
issue and the bookkeeping after the barrier, about 600 ns, stay serial
(estimate); the
single-thread figure is the packed engine's time per bundle of
`array-lls` and `array-context` (`design-array.md` §12.1; host
measurements §21).

**Numbers.** A 65,536-processor machine of four ganged sequencers costs
about 4 × (25 + 5) + 5 + 2 + 4 + 1 = 132 ns of sequencer work per slot
(estimate), plus the array's about 800 ns. Two partitions of two cost
about 4 × 30 + 5 + 2 × 2 + 4 + 1 = 134 ns, and the array shards their
bundles with two decodings instead of taking the serial path's 2 µs
(section 6.11). Modeled time per slot at 7 MHz is 4 to 25 ticks of
35.7 ns, 143 to 893 ns (`design-timing.md` §6.2), so on long sharded
runs of its shortest words the machine runs at about 0.15 of real
time, and near real time only on its longest words (estimate). The
array, not the interpreter, dominates. A host operation's fan-out
adds under 100 ns to a round trip of 5 to 9 µs (measured, research
survey §10, through `design-frontend.md` N3).

**Memory.** Four cores take about 31 MiB, four times the 7.7 MiB that
`design-sequencer.md` counts for one; the route is 16 bytes, each
section's count of clocked bundles 8 and each core's count of slots 1;
no structure scales with the group count. The output ring keeps a byte
per slot for the tags, 512 bytes per core, the core one more for the
pending word's tag, and the input ring nothing. The tags grow a
snapshot by one byte for each output word and one for the pending word,
at most 513 bytes per core and 2,052 for four (estimate, from the
schema's one-byte encoding of a 2-bit field, `design-state-schema.md`
§5.3).

**Budgets.**

- This design's additions, the ORs, the in-step check and the mask, take
  at most 15 ns per slot: four groups of one cost 4 × 2 + 4 × 1 + 1 =
  13 ns, the most any machine pays.
- An R0 write's derivations and in-step check take at most 50 ns.
- A slot of four running cores takes at most 150 ns of sequencer work
  on the primary host, a fifth of the array's about 800 ns at 65,536
  processors on eight shards, so the array, not the interpreter, sets
  the machine's speed (`design-array.md` §12.1).
  Plan gate G4 compares modeled time with host time; for machines of
  several sequencers, a measured four-core slot above this budget is the
  evidence that interpretation costs more than this design allows; it
  dominates only where it also exceeds the array's step for the same
  slot. The response this design offers is an interpreter that executes a gang's common word once with
  one data lane per core: a fast path with an off switch, defined as
  equal to computing each core.

**Benchmarks.** `cm2-bench` runs three workloads for this design, each
reported with host, OS, compiler, flags, fast-path set and the median
of five runs, as `design-array.md` §12.4 requires:

- `seq-slot-gang`: slots of four lockstep cores on 65,536 processors;
  baseline `seq-slot` with one core, times four.
- `seq-slot-partitions`: two partitions of two on 65,536 processors
  with differing records; baselines `seq-slot-gang`, and the same
  workload with `array-shard` off.
- `seq-host-group`: prepare and commit of a pop without the direct bit
  on a gang of four, so that the quarter tag chooses the answering
  member; baseline the same on one core.

## 13. Portability

The design is C17 over `<stdint.h>` and `<stdbool.h>`, with no platform
call, no thread of its own and no host-dependent value; the array's
shard workers stay behind `design-array.md`'s platform layer.

## 14. Dependencies

No dependency is added: the route, the in-step comparison, the ORs, the
mask and the quarter tag are a few functions in the sequencer's and the
Nexus's modules, and the comparison is expanded from a list in a header.

## 15. Alternatives considered

**The lowest member answers every read.** Without the direct bit the
lowest member of the group would answer, a POP as a register read, with
no tag in the words. It is the smallest rule, and it lost on
correctness: cold boot of a 65,536-processor gang reads every chip and
board without the direct bit, and only the holder's section answers, so
the gang would size as 16,384 processors with a warning, and every
program after it would use a quarter of the machine (section 6.14;
research survey §52, finding 12). The board stores a 2-bit value with
every output word and drives the oldest word's towards the Nexus
(section 6.3), which this design reads as the tag and uses instead.

**The AND of the members' words.** The sections that do not hold the
addressed chip read their undriven buses as ones, so the AND of the
members' replies would equal the holder's word on every probe read,
with no tag. It lost on evidence: no drawing shows a gate across the
four GBUSes' data, while the tag's path is drawn; it stacks a second
inference, `undriven-bus-ones`, under every reply; and where members
push different data it returns a word no member holds.

**Tags in the group state.** Unequal tags among a group's oldest words
could count as a difference that stops the run with `gang-skew`. The
in-step check protects the FIFO lines, which the tags do not touch, and
members that read their own sections' chips, each adding its own chip
offset, push unequal tags while staying in step, so the stop would end
runs whose every line agrees. Tags are data, like the words' values
(invariant M6), and section 6.3 decides which member's word answers.

**The tag inside the FIFO word.** `cm2_seq_word_t` could carry the tag,
so that the chips, the pending word and a POP's reply would hold it
with no ring type of their own. It lost on simplicity: the input FIFO's
words, a PUSH's or WRITE's operand and every reply would then hold a
field that means nothing for them, and each would need a rule keeping
it 0, a check at restore and a test. An output ring of its own makes a
tag on any other word unrepresentable.

**The section size computed twice.** The machine could compute the
tag's shift from `processors` and `sequencers`, as the array computes
its chips per section. Invariant M8 would then rest on the two
computations agreeing, which only the exhaustive test would catch.
Taking the array's own value makes the tag and the placement share it
by construction, and leaves the test as a check of the decode.

**The QTR PAL from register 2.** The tag could be computed from UC ID,
BOARD CONFIG and the chip select, as the PAL's inputs are drawn. The
equations are not drawn, so any function of register 2 is a guess with
nothing to choose among guesses; with the loader's values, the only ones
the 1991 software writes, the section bits are the reading (section
6.9).

**A stop or a record when register 2 differs from the loader's values.**
A core whose UC ID differed from its Nexus port could stop the run or
record an inference. The model's placement and tags do not read register
2, so a different value changes no modeled result: a stop would end a
run the model computes correctly by its own rules, and a record would
name a value nothing uses. Values other than the loader's are a non-goal
(section 2.3).

**The tag's timing as drawn.** Each core could keep the two-stage
delayed copy of chip-select bits 11:8 and a tag beside its high half
register, so the tag would follow the board's timing. The 1991 read
routines keep the chip select's section from its load through the push,
so the copies would change no value those routines produce, and they
would add state to every core's snapshot; the entry's statement says
which value the model takes instead (section 6.3).

**Combining rules for unequal FIFO lines.** The Nexus model could give
each FIFO line a rule over the group, the OR of lines that tell a
consumer to wait, the AND of lines that let it proceed and the minimum
of counts, with a refill gated while any member's input FIFO is empty,
and record an inference where members differ. It lost on correctness:
with a lagging member it deadlocks, as section 6.7 shows, unless the
members' counts agree, which is the invariant this design enforces
without the rules; and no source gives any of the functions.

**Each member's own lines, recorded.** Every core could refill from its
own chips and test its own lines, the host could see the lowest
member's lines, and each use of a line where members differ could
record an inference. It lost because the host's operations still act on
every member: a full member drops a push the host's lines promise, the
credit counts pushes some members lose, and a pop waits on an empty
member whose microcode may wait on the others.

**Checking at the first use of a joined group.** An R0 write that joins
unequal cores could commit, and the stop could come where a FIFO line
of the group is first used. It needs a check at every consumer of a
line, a list, and gains nothing: the FEBI samples every host's lines at
the R0 commit's own boundary (section 6.12).

**One timeline per group.** Each group would keep its own slot sequence
and timing state, and the scheduler would interleave groups in modeled
time, so independent partitions would time their words independently,
as real ones do. It lost on cost and risk: the array's cycle count,
which numbers the inference record and the traces, would become one
count per section; regrouping would merge and split timelines, aligning
their next starts by a rule no source gives; idle skipping, run-ahead
and the engine pairs would need a per-group form; and partitions share
one clock by the project owner's decision. The coupling of section 6.8
is the price, stated as a limitation.

**One core per gang.** A gang could be one core driving replicated
section records. It is wrong for the machine: ganged sequencers hold
different data and branch on it, each keeps its own chip offset and
time-sharing words, and partitions can be regrouped at run time
(design §9.2; manual §3.2; `design-array.md` §16.3, question 2).

**Idle records for cores that do not execute.** A halted core could
issue the idle record for its section, so the section would step every
slot another core runs. That makes a halted section's sense pipeline
and parts depend on what other partitions do, which no source supports,
and differs from one sequencer, whose halted array is not stepped at
all. The clocked mask makes the two the same by construction and
follows RUN entering the clock state machine.

**Fan-out in the FEBI.** The FEBI could prepare and commit the operation
once per member. Each commit advances the host generation, and with it
the derived epoch, so the members' preparations would go stale one
after another, and the all-or-nothing
outcome would live in the FEBI instead of beside the FIFOs; one
preparation over the group keeps one funnel and one commit.

**Configured partitions.** A configuration key could fix the groups and
leave R0 inert. The software regroups at run time, while attaching and
inside cold boot (section 6.12), so the route has to follow R0.

**A credit per posting window, or configured slots.** Each unit could
grant its own credit, so that an idle unit would not stop posting to
the others, and a configuration key could give each unit's VME slot to
order the acknowledge. The felink reply carries one credit
(`design-frontend.md` §5.2), so the first needs a protocol change, and
no source gives an installation's slots, so the second adds a key with
no value to put in it. Machines of several units are rare, the least
credit costs only time, and the acknowledge order matters only when two
units request one level at once (section 6.13).

**Shared control stores.** The four cores could share one decoded store
while their contents agree, copying it when one core's store is
written. Sharing would save the three other decoded copies, about
19.5 MiB of the 31, at the price of an identity check and a copy on the
store's write funnel; on the primary host that saving does not pay for
the mechanism.

## 16. Risks and open questions

### 16.1 Risks

- **Software leaves a gang out of step where the real machine went on.**
  *Likelihood:* low on the paths the 1991 software runs, which pad their
  branches; medium where software joins sequencers with leftover FIFO
  contents, as a grab after other users or CM:Power-Up's R0 write does.
  *Impact:* the run stops with `gang-skew` where the real machine
  continued; nothing is silently wrong. *Mitigation:* the stop names the
  slot or the write, the cores and the line; resetting the sequencers
  before joining them avoids it; the Nexus drawing would allow a
  sourced combining rule (section 16.3).
- **The Nexus does not choose a POP's answering member by the quarter
  tag.** *Likelihood:* low to medium; the reading is an inference of
  medium-high confidence (research survey §52, finding 16). *Impact:*
  depends on the rule the Nexus follows instead. Where the members'
  replies differ, a POP without the direct bit on a gang returns
  another value. Cold boot's sizing changes only under a rule that does
  not return the holder's value: under a lowest-member rule a
  65,536-processor gang sizes as 16,384 processors (research survey
  §52, finding 12), a high impact; under the AND of section 15 it sizes
  as 65,536, and only reads of data the members hold differently
  change. *Mitigation:* `nexus-read-arbitration` is recorded at every
  such read whose members' replies differ, which includes all of cold
  boot's probes on a gang; `seq_tag_source()` is the one function to
  change; the Nexus drawing or the QTR PAL's equations settles it, and
  a record of a ganged cold boot tells only whether a read returns the
  holder's value (section 16.3).
- **A register read without the direct bit answers from another
  member.** *Likelihood:* unknown. *Impact:* low. Members' registers can
  differ, as register 2's IDs and status register 1's errors do, and
  where they can, the 1991 software reads a gang's registers member by
  member with the direct bit; the driver's suspend, which reads without
  it, decides on status register 0's time-sharing bits and UCCSA's
  address, which members in lockstep share (*inference*; research
  survey §52.1, finding 24). *Mitigation:* recorded where the replies
  differ.
- **Reads pop only their source.** *Likelihood:* low. *Impact:* high:
  after the loader's scratch-RAM sizing every member would hold three
  stale answers, so step 8's SPRINT configuration read would return a
  counter and every later reply would come three words late (research
  survey §52, finding 23). *Mitigation:* recorded; the loader's pattern
  and the read after it are pinned (section 11.5).
- **The Nexus does not OR the composite errors.** *Likelihood:* low.
  *Impact:* low: which slot the other members trap in, or whether they
  trap. *Mitigation:* recorded where members differ; DEF5 p. 30.
- **The tag's timing differs.** *Likelihood:* low. *Impact:* low: only a
  routine that changes the chip select's section within the two words
  before an upper half's load, or between that load and the push, sees
  another tag (section 6.3). *Mitigation:* the entry's statement names
  the difference, and the 1991 read routines keep the section.
- **Partitions' modeled time is coupled.** *Likelihood:* certain when
  two partitions run. *Impact:* medium: their guests see stretched
  modeled time, which changes results only where they depend on time.
  *Mitigation:* the project owner's decision, stated in the user-facing
  documentation.
- **Halted sections are clocked on the board.** *Likelihood:* low.
  *Impact:* low: only samples of a section whose sequencer runs no slot
  or is in its first three slots after it runs again, and globals that
  halted members decide. *Mitigation:* recorded; the clock state
  machine's program.
- **The placement differs.** *Likelihood:* low. *Impact:* medium: the
  chip offsets cold boot finds, which the software probes rather than
  assumes, and, since the tag takes the same section bits, which member
  answers a read without the direct bit. *Mitigation:*
  `chip-select-decode`; the tag and the placement come from one section
  size (invariant M8), so a correction changes both together.
- **The interpreter dominates.** *Likelihood:* low while the array's
  step is about 800 ns on eight shards against at most 150 ns of
  sequencer work (section 12; `design-array.md` §12.1). *Impact:*
  medium: the interpreter sets the machine's speed once the array's
  serial per-bundle work falls below it. *Mitigation:* the 150 ns
  budget under gate G4, and the lane fast path.
- **An idle unit stops posting.** *Likelihood:* high when U > 1.
  *Impact:* low: every write of the session becomes synchronous, a round
  trip each (section 6.13). *Mitigation:* a credit per window in
  `design-frontend.md`'s protocol would remove it.

### 16.2 Registry entries

The entries this document owns, each with its owner section, which names
its recorder.

- **`nexus-signal-path`** (section 6.4). `design-febi.md` §7.3 and §8.2
  and `design-sequencer.md` record this entry for one sequencer as well
  (section 8). *Statement:* the Nexus groups the sequencers by R0's
  write ports: those whose port names one host with the disable bit
  clear form that host's write group, and one whose disable bit is set
  forms a group of its own. Writes reach their host's write group. Every
  member of a group receives, in the same slot and with no added cycle,
  the OR of the group's global outputs, and FIFO lines formed from the
  group's lines, equal to its own while the members agree. A host's
  lines come from its write group (input side, exception) and its read
  source (output side); a host without either sees the absent values; a
  direct read answers from the named sequencer, and without the direct
  bit the read port's sequencer field selects nothing. *Evidence:*
  manual §3.3, §7.6; companion §2.3, §2.10; P627 FIG. 5; research survey
  §16.2, finding 19; the driver and the loader leave the read port's
  sequencer field at different values for one gang (research survey §52,
  finding 14). *Recorded:* marked by the core in a word that tests
  condition 6 or 7 or uses the returned global, and recorded by the
  array with the bundle; by the FEBI at a UCSR0 read, wherever HSTAT or
  an interrupt decision uses a host line (the credit consumes no
  provenance, section 6.4), and at a read without the direct bit whose
  read port names a sequencer other than r(h) (section 6.1). Every UCSR0
  read records it, whether or not the host looks at bits 22 to 24, 26
  and 31: the over-record `design-sequencer.md` lists. *Research:* the
  Nexus schematic or its PAL equations.
- **`nexus-error-combine`** (section 6.5). *Statement:* NEXUS ERROR,
  status register 1 bit 31 and a host's exception are the OR of the
  committed composite errors of the consumer's group, for a host its
  write group. *Evidence:* companion §4.7; DEF5 p. 30. *Recorded:*
  marked by the core in the word of a trap decision that takes vector 0
  from NEXUS ERROR while the group's errors differ; by the FEBI at a
  UCSR1 read whose bit 31, or an HSTAT read or interrupt decision whose
  exception, comes from members that differ. A member whose own error
  is set marks it too, though its own error alone would trap it.
  *Research:* the Nexus's error logic; the sequencer's error PAL
  equations.
- **`nexus-gang-read`** (section 6.3). *Statement:* a host read acts on
  every sequencer of its source's group, and waits until each can.
  *Evidence:* the loader's scratch-RAM sizing has every member of a gang
  answer each round while the host reads one word, and the SPRINT
  configuration read that follows would return a stale counter if a
  read removed the source's word alone (manual §16.4, step 8; research
  survey §52, findings 6 and 23). *Recorded:* by the FEBI at a POP or
  UCCSD read on a group of two or more, also where a UCCSA write that
  follows makes the other members' cursor steps irrelevant.
  *Research:* the GBUS read strobe's path through the Nexus.
- **`nexus-read-arbitration`** (section 6.3). *Statement:* without the
  direct bit, a POP answers from the member of the read group whose
  section the quarter tag of the lowest member's oldest output word
  names, or from the lowest member when no member holds that section, a
  word's tag being the two chip-select bits above its section's chip
  bits as the pushing word finds the register; a register read without
  the direct bit answers from the lowest member; the tags are those of
  register 2 holding the values the 1991 loader writes, which the model
  does not read (section 6.9). *Evidence:* the
  documentation of TMC's Nexus code says that without the direct bit the
  sequencers decide (manual §3.3); the output FIFO latches the QTR PAL's
  QTR with each word's upper half, the PAL takes chip-select bits 11:8
  delayed by two clock stages among its inputs, and it drives MEM QTR to
  the Nexus with the oldest word's QTR among its inputs (SEQSCH sheets
  3, 34, 42; manual §5.8; research survey §52, findings 16, 18 and 19);
  cold boot sizes a gang through reads without the direct bit that only
  the holder's section answers, which size a 65,536-processor gang as
  65,536 under this reading, as under any rule that returns the holder's
  value, and as 16,384 under a lowest-member rule (research survey §52,
  findings 11 and 12); the driver's suspend reads a gang's status
  register 0 and UCCSA without the direct bit and decides on
  time-sharing bits and an address that lockstep makes the members share
  (research survey §52.1, finding 24). *Recorded:* by the FEBI at a read
  without the direct bit, POP or register read, on a group of two or
  more whose members' replies differ. *Research:* the Nexus drawing and
  the QTR PAL's equations (manual §22, question 6).
- **`febi-unit-chain`** (section 6.13). *Statement:* an interrupt
  acknowledge is offered to the units in ascending unit number, and the
  first that requests its level answers. *Evidence:* the VME daisy chain
  runs in slot order [VMEC1 chapter 4, rule 4.4]; nothing fixes the
  units' slots. *Recorded:* by the FEBI model at an IACK that two or
  more units request. *Research:* none settles it in general; an
  installation's slot order fixes it for that installation.
- **`halted-section-unclocked`** (section 6.2). *Statement:* a sequencer
  that runs no slot clocks no cycle of its section: the section's chips,
  memory and latches keep their state, and its sense pipeline and error
  latch advance only with the section's own clocked bundles; a sequencer
  that runs no slot still sends the Nexus its global output, from its
  committed source latch and shift register or its section's lines as
  they stand. *Evidence:* the clock state machine makes the processor
  boards' clock and takes RUN, BREAKPOINT, CONTINUE and COMP TRAP
  (SEQSCH sheet 20; research survey §16.3, finding 26;
  `design-timing.md` §6.3). *Against:* the constant clock that clocks
  the error-capture PALs may run while the sequencer is halted
  (companion §3.8). *Recorded:* marked by a core in a slot that samples
  the read data or global lines of a section whose sequencer has run
  fewer than three slots since it was last not running, or runs none,
  its own or another member's, and in a word whose returned global the
  non-executing members decide; recorded by the array at the halt sample
  a core takes whenever it stops running or is restored not running,
  when its section has an error line pending, which covers every result
  that rests on that line; by the FEBI at a UCSR0 read whose bit 26 the
  members that are not running decide. It records more than a result
  needs when a read-data or global sample after a gap meets earlier
  bundles that drove nothing the sample sees, after a gap in which no
  modeled time passed, at a global sample of another member whose lines
  decide nothing the word uses, and at a halt sample whose pending line
  nothing depends on before the core's own slots latch it. *Research:*
  the clock state machine's program.

The shared slot is a labelled reading of the cost model's version, not
a registry entry (section 6.8). The section placement, and with it the
section bits the quarter tag takes (invariant M8), rest on
`design-array.md`'s `chip-select-decode`, for the register 2 values the
loader writes (sections 6.9, 7.3).

### 16.3 Open questions

1. **What does the Nexus return when a gang's FIFO lines differ?**
   *Recommended:* stop with `gang-skew` (section 6.7). Settled by the
   Nexus drawing, the GBUS PALs' equations or a trace of a real gang's
   FIFO lines; a sourced function would let the stop give way to a
   recorded inference.
2. **Does the Nexus OR the composite errors?** *Recommended:* yes,
   recorded where members differ. Settled by the Nexus drawing or a run
   of the trap diagnostic on a ganged machine.
3. **Do halted sequencers clock their sections?** *Recommended:* no, as
   one sequencer's halted time has it, recorded. Settled by the clock
   state machine's program (SEQSCH sheet 20).
4. **Which member answers a read without the direct bit?**
   *Recommended:* the one section 6.3's rule names, by the quarter tag
   for a POP. Settled by the Nexus drawing or the QTR PAL's equations.
   A record of TMC's cold boot on a ganged machine narrows it: its
   banner gives the processor count it sized, 16,384 on a gang of four
   under a lowest-member rule and 65,536 under the tag or any other rule
   that returns the holder's value.

### 16.4 Research

- The Nexus board's drawing or PAL equations: the FIFO composites, the
  error OR, how MEM QTR chooses the answering member, which member
  answers a register read, and what a disabled GBUS drives
  (`historical/notes/settle-nexus-febi-2026-10-21.md` §2 unknowns;
  research survey §52, finding 16).
- The clock state machine's program (SEQSCH sheet 20): whether the
  processor boards' clock and the constant clock run while the
  sequencer is halted.
- The CHIPSEL and QTR PAL equations: the section placement, the quarter
  tag and the use of UC ID and BOARD CONFIG (manual §22, question 15;
  research survey §52, findings 17 and 21).
- What keeps ganged sequencers in step when their paths differ in
  length (manual §22, question 18).

## 17. References

cm2's own documents:

- [design.md](design.md): §2.1, §2.3, §2.4, §4.1, §4.2, §5.5, §7, §9.2,
  §9.3, §9.4, §10.2, §11.1, §12.1, §14, §15 (D2, D7, D13, D15, D18,
  D19, D22).
- [design-sequencer.md](design-sequencer.md): "Terms", "Non-goals", "A
  core's registers", "Scratch RAM, registers 2 and 3, and the sequencer
  EEPROM", "Host-visible registers", "The FIFOs and their interface",
  "The loop summary", "The sequencer's marks", "Snapshot state", "One
  slot, step by step", "Reset, RUN, the reset word, breakpoints", "The
  FIFOs", "Traps and error conditions", "Idle skipping", "The Nexus
  signals", "Control-store identity", "The scheduler", "Inference marks
  and recording", "Sense samples, the error latch and run-ahead",
  "Modeled stops", "The FEBI interface", "Performance", "Risks",
  "Registry entries".
- [design-febi.md](design-febi.md): §1.4, §3.2, §5, §6.1-§6.3,
  §6.5, §7.1, §7.3, §8.2, §8.3, §9.1, §9.2, §10.1-§10.3, §14.1,
  §16.1, §16.2, §16.3 (U4, U8, U10).
- [design-timing.md](design-timing.md): §1.3, decisions, §6.2, §6.3,
  §6.6, §6.7, §12, §16.2.
- [design-array.md](design-array.md): §1.3, §5.1, §5.6, §5.8, §6.1,
  §6.8, §6.10, §6.13, §6.15, §7.1, §7.2, §7.3, §11.2, §12.1, §12.2,
  §12.4, §16.1, §16.2, §16.3.
- [design-microword.md](design-microword.md): §5.5.
- [design-frontend.md](design-frontend.md): N3, §5.1, §5.2, §6.1, §6.5,
  §6.9, §17.3, §18.
- [design-panel.md](design-panel.md): §1.3, reading D4.
- [design-framebuffer.md](design-framebuffer.md): §§6.3, 6.11, 6.13
  (the I/O system's register reads on a gang, and its ready line).
- [design-router.md](design-router.md): §5.1, §6.1, answering section
  7.6.
- `design-snapshot.md`, for the obligations of section 7.10.
- [plan.md](plan.md): "Target machines", gates G4 and G5.
- [cm2-manual.md](cm2-manual.md): §3.2, §3.3, §5.8, §7.6, §10.2,
  §10.3, §16.3, §16.4, §16.6, §22.
- [cm2-manual-microcode.md](cm2-manual-microcode.md), the companion:
  §2.3, §2.10, §3.8, §4.4, §4.7.
- [evidence-map.md](evidence-map.md): §2, §7.4.
- [research-survey.md](research-survey.md): §10, §16.2 (finding 19),
  §16.3 (finding 26), §19 (findings 11 and 12), §33 (finding 3), §35,
  §47 (finding 8), §52 (findings 1 to 24, with its re-check §52.1),
  §58 (finding 4), §67 (finding 8).
- [host-measurements.md](host-measurements.md): §4.

Historical sources, as the manual identifies them:

- [DEF5] Mahesh Ganmukhi and Jim Lalone, the micro-instruction
  definition of the Beta machine's microcontroller, `buc_uw.def5`,
  printed 27 March 1987: pp. 16, 21, 24 (through manual §22, question
  18), 30.
- [SEQSCH] Thinking Machines Corporation, CM-2 sequencer board
  schematics, rev 4, 1987, archive.org item thinkingmachines00unse_0,
  SHA-256
  `e6df0ee2f60df9a2fc46ef449ce6529449acf4072e4a3a24afc4b514cc4273e7`:
  sheets 1, 3, 6, 20, 33, 34, 38 and 42.
- [UG61] Thinking Machines Corporation, *CM User's Guide, Version 6.1*,
  October 1991, SHA-256
  `0d1b251444a5194e2b9edf7f08ef9d69a74175b1b250613da7f6ff7ae3af1cd4`:
  PDF pp. 37, 41-42 and 233.
- [OS88] Brewster Kahle, William Nesheim, Marshall Isman, *UNIX and the
  Connection Machine Operating System*, TMC OS88-1, 26 August 1988,
  pp. 6-7 (a framebuffer allocated with its section); SHA-256 in the
  manual's references.
- [P627] US Patent 5,485,627, W. Daniel Hillis, *Partitionable massively
  parallel processing system*, 1996: FIG. 5.
- [ARC611] the CMOST 6.1.1 patch tape,
  `bitsavers.trailing-edge.com/bits/ThinkingMachines/CM2/cmss611.zip`:
  `etc.sun4/coldboot-paris` and `bin.sun4/cmattach`, by static analysis
  (research survey §52); the decompilation is
  `historical/ghidra/coldboot-all.c` (functions
  `__CMI_autosize_uc_scratch_ram`, `_get_one_sram_counter`,
  `__CMI_get_scratch_ram_counter`, `_CMI_do_for_each_ucc`,
  `_CMI_do_for_each_ucc_writing`, `_CMI_set_nexus_ucc_ports`,
  `_CMI_find_unused_host`, `_CMI_attach_uccs_perhaps_forcefully`,
  `__CMI_initialize_ucc`, `_CMI_setup_ucc_reg_2`,
  `_CMI_analyze_cm_error`, `_CMI_get_ucc_state`); `sys/cm.c`,
  `UCCSet_Grab` and the CM_SUSPEND case of `cmioctl_helper` (research
  survey §52.1, findings 20 and 24).
- [ARC61] the CMSS 6.1 base tapes, `.../cmss61.zip`: tape 1, cm-required
  `configuration/sample-configuration.lisp`; tape 2, cm-optional
  `boot/beta/f6101/boot.lisp` (the chip-offset guess).
- `historical/notes/settle-nexus-febi-2026-10-21.md`, §2 and §3: R0's
  routing, the GBUS signals and the unknowns of the Nexus.

Other sources:

- [VMEC1] VMEbus International Trade Association, *VMEbus
  Specification*, revision C.1, October 1985: chapter 4, rule 4.4, as
  `design-frontend.md` §18 cites it.

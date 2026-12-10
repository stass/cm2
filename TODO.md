# TODO

Open work outside the staged roadmap. The roadmap, including its research
track (microcode archaeology, the router internals, the CM configuration
format and the 600MP's VME interface, the router patents), is
[docs/plan.md](docs/plan.md). Each
item has a severity and a component. Closed items are deleted; git
history records them.

## Major initiatives

- **[Medium] Snapshots: build `docs/design-snapshot.md`**
  (`src/snap/`, `src/core/machine.c`, `src/array/snapshot.c`,
  `src/frontend/`, `src/felink/`, `include/cm2/machine.h`,
  `include/cm2/budget.h`, `tools/frontend/lib/cm2fe/`; design D13, D28,
  D30).
  Machine snapshots are built: the container, the root table, both
  routes' save and restore, `cm2_machine_save()` and
  `cm2_machine_restore()`, replay from a snapshot in `fe_replay()` and
  `cm2-emu replay`'s snapshot operand, and their tests, the
  snapshot-continue cases of a booted machine and of a cold-boot replay
  among them. In this order: (2) a QMP spike that takes and restores a
  pair by hand with the patched QEMU, checking the QEMU behavior the
  design reads from source (§16); (3) paired
  snapshots: in `cm2-emu`, the `-O` file that a `pause` writes, `check`,
  and `-r` with its resuming HELLO, which must report the restored
  stream's quantum, bus timeout and instruction time or is refused
  with status 2 naming the field (`instruction_ns` is field 20), with
  their tests against the synthetic QEMU side and control program; in
  the launcher, the QMP client, the paired file, the attempt table and
  the joining, with the attempt, joining and restore-refusal tests
  against a fake `cm2-emu` and a fake QEMU and the property tests of the
  QMP reader and the paired header (§§11.4, 11.6), `cm2-launcher run -O`,
  `cm2-launcher restore` and `cm2-launcher replay`'s snapshot operand,
  each loading the per-user key through `Cm2fe::Key` (§§5.6, 6.6); (4) the
  scenarios with QEMU (§11.5) and the `snapshot-save`, `snapshot-restore` and
  `snapshot-restore-written` workloads in `cm2-bench` (§12), measured
  against the budgets there.

- **[Medium] SPRINT: the full part beyond the cold-boot subset**
  (`src/sprint/`, `src/array/generator.c`, `src/array/program_syntax.c`,
  `include/cm2/fastpath.h`; `docs/design-sprint-fpu.md` §§1.5, 6.5,
  6.10, 6.11, 7.5, 11). Built: the cold-boot subset (SOP, LBL, LBH,
  SPRINT-RUG, address formation and the RAS/CAS pipeline, the float bus
  without an FPU, check bits, errors and outputs, the section clock and
  settling, the state schema, the `sprint-lazy` and
  `sprint-narrow-marks` fast paths, and test programs and text traces
  (§7.5, §7.6) with `sprint_read()`), ISOP with the array's rows hook
  and TMC's indirect-address diagnostics (§§6.5, 11.3 item 3), the
  float bus and status lines of both FPU models (`docs/design-fpu.md`),
  and the `sprint-constant`, `sprint-transpose` and `sprint-fpu-*`
  workloads of `cm2-bench`. Not built, in order: (1) the rest of
  SPRINT's words and FPU fields in the differential generator (§§11.4,
  11.5): the array's engine pairs draw the regular SPRINT draw of
  design-array §11.4 on one seed in two, but `fuzz_bundles` does not
  enable it, the draw takes each field of SPRINT's layouts at random
  instead of aiming at bases, bounds, offsets and the FPU operand classes, and
  `tests/test_sprint_differential.c` draws its own streams;
  (2) the `sprint-uniform-pointer` and `sprint-column-cache` fast paths
  (§6.10) and sharding (§6.11), with the sharded-against-one-thread runs
  and their `cm2-bench` numbers (§12.3); (3) the pins of
  §11.3 items 4 and 5: the error finder's mask under cold boot's
  enables, and the router's `TA-to-R-latch` and `store-to-TA` words;
  (4) the marks stream that drives the lanes from the chips in parity
  mode while SPRINT latches them (§11.4); (5) §11.3 item 2 on version 2:
  the cold-boot replay runs only the version-1 machine of
  `tests/data/cm2-8k.conf`, so nothing pins the revision probe's zero
  global on a four-transposer SPRINT; (6) the part's-work report of
  §12.3 (host time less that of the same bundles with the SPRINT fields
  cleared), which `cm2-bench` does not print, and an ISOP workload,
  which §12.3 does not list, so the serial rows path is unmeasured: add
  one to §12.3 and to `cm2-bench`.

- **[Medium] Router: the testers' suite, the property suites and ROUTE
  in the generator** (`tests/`, `src/array/generator.c`;
  `docs/design-router.md` §§11.3, 11.4, 11.5, 11.6; plan Stage 6). The
  router's step is built, forward and backward, with the quiet-ROUTE
  property and each clause of its condition, the groups property (R6),
  the eager reference (R4), the determinism run, the cube transfers
  against a model, the four-section against one-section suite with
  cube transfers, NEWS and matched selections, and the router and cube
  parts in the differential generator's machines, and
  `tests/test_router_testers.c` pins the heart, ejector, grant,
  injector, snarfifier, match-box, function-box and message-parity
  testers. Not built:
  (1) the backward router tester of §11.3, which cannot be run as
  written: its tests and delivery-cycle code are in a block comment, its
  trace-restoring helpers are not on tape 2, and the component suite
  does not list it; the backward path rests on the backward switch
  test, the unit tests and (4). The heart tester leaves unpinned the
  release complement (its forward steps use only even cycles;
  `test_wire_output_forward` pins it), the backward switch's
  precedence of a valve over the row above merging and its merged row
  taking 0, and the backward entry's folds (its settings are not ones
  the decision rule produces; `tests/test_router.c` pins them by hand),
  and desperation's full condition, which only the 1991 decision table
  pins; no other tester pins them. The grant and injector testers
  inject only ones, so which free row each requester gets is pinned
  only by `tests/test_router.c`; (2) the rest of ROUTE in the
  differential generator and the bundle fuzzer (§11.6): the generator
  draws ROUTEs and router register reads and writes, but keeps each
  drawn ROUTE from stopping by following only what it can see, so once
  a write of register 23 may have turned a router backward every ROUTE
  takes the backward limits' fields; a stream that followed each
  chip's direction would reach forward decision cycles, checks and
  snarfs after such a write; (3) router streams at every shard count,
  and fused against unfused router streams once fusion exists (§11.4);
  (4) the rest of `tests/test_router_send.c` (§11.5). It runs the
  6.1.04 image's four regular sends (overwrite, add, logior, unsigned
  max) at VP ratio 1 on an 8,192-processor machine of each chip kind,
  against a message-level oracle, with the buffered 32-bit send whose
  bits after cycle 44 survive in waiting rows. Open: the get, a get with
  two requesters of one address among them, checking the delivered
  values, their parity and that the backward replies follow the forward
  pass's injection mapping. Even at VP ratio 1 a get runs
  SEND-WITH-SPRINT-TRACE-INTERNAL, then the IMP
  router-transpose-1d-blocks-internal of `shuffle.ilb`, then
  BACKWARD-DELIVERY-CODE (tape 2 `router-fe.lisp`, PHYSICAL-GET), so it
  needs an IMP loader in the test support (an `.ilb` parser feeding
  IMP-LOAD-SRAM-INTERNAL and EXECUTE-IMP; research survey §28, finding
  4) and a source for the trace and SPRINT arguments a get passes; and
  the 65,536-processor ganged variant, which needs gang attach and the
  per-sequencer cold-boot set-up (research survey §52).

- **[Medium] Router: a ROUTE misses its cost budget** (`src/net/`,
  `tools/cm2-bench.c`; `docs/design-router.md` §§2.2 N3, 12.3). N3
  allows 120 µs of the router's work per ROUTE at 4,096 chips on one
  thread. `router-route`, which draws every snarf code but 4 (drawn
  as 0) and so runs latch delivers, measures 101 to 113 µs per ROUTE at
  8,192 processors and 0.83 to 0.96 ms at 65,536 (4,096 chips), against
  126 to 142 µs and 1.10 to 1.20 ms for master 116a555 in the same
  rounds (Apple M4 Max, Apple clang 21.0.0, -O2 -g, `cm2-bench -r 5`,
  median of 5, two rounds alternating, host loads 60 to 150). The
  breakdown below was measured at master 5c094ce, whose step checked
  each driver's slot chip by chip and read every driver's lanes, at
  0.83 to 1.09 ms under host loads of 40 to 120: skipping the forward
  step drops it from about 870 to about 475 µs, so the router's own
  work is about 400 µs. At 4,096 chips:

  | part | cost |
  |---|---|
  | three generic `array_step_read` calls per chip (R, Cube-In, REQUEST) | about 130 µs |
  | the heart, mostly 12 `router_switches` decodes per chip | 91 µs |
  | `router_combine`, run twice (the value hook and the receive) | 47 µs per run |
  | the rows' inputs and the match boxes | 32 µs |
  | one deciding column | about 31 µs |
  | cycle 61, every column deciding (the worst case) | 376 µs |

  The cheap steps are refactors of the reference model, not fast paths:
  a bulk node-local plane accessor for R, Cube-In and REQUEST; a
  per-byte table decode of valves and merges; a branchless decision
  (candidates = (S AND H) OR (desperate AND the rows down to the first
  hole), valve = the lowest candidate, merges = the rows at or below the
  first hole or the valve); one combine per ROUTE. Do them once the
  testers' suite pins the model, then re-measure on a quiet host; a
  bit-sliced fast path across chips, with an off switch and defined as
  equal to the per-chip stages, follows only if they fall short.

  In recorded sessions ROUTEs cost 76 to 88 µs each at 8,192
  processors and take 33.0% of the slow path's host time over the ten
  replays of host measurements §27: X2 24.5% of its replay, B 28.6%,
  X5 19.6%, B5 16.1%. The one-pass step does not take them: a ROUTE's
  chips drive the lanes with the router's values and the router reads
  them resolved, so the step's frame stays, and most of the rest is
  each chip's own advance (invariant R2; `docs/design-router.md` §§12.1,
  15). The refactors above and the per-range lanes of the item on
  budget B4 are what cut them. The switch decode also cuts the wire
  outputs, which `forward_wires()` decodes from the dimension registers
  on every read, 3.55 µs of the 19.1 µs cube bus of each send under
  WDS 19 at 8,192 processors (host measurements §29). After the switch
  decode, profile `router-wires` again and decide the packed cube bus
  of design-router §15 from it.

- **[Medium] FPU models: the rest of the verification plan**
  (`tests/test_coldboot_replay.c`, `src/fpu/wtl3132.c`, `tests/`,
  `tools/cm2-bench.c`; `docs/design-fpu.md` §§11.3, 12.3;
  `docs/design-sprint-fpu.md` §§11, 12.3). The suites, the fuzz
  corpus's pinned refusals, the cold-boot replay's two STALL pins and
  the `sprint-fpu-*` workloads are built. Not built, in order:
  (1) §11.3 item 1's first pin, `TA*REGS->REGS` leaving element 0's
  product in register 0: the pass is not one the cold-boot replay or
  the front end dispatches, so a research step must first find a
  6.1.04 path that issues it (or a recorded session that does) before a
  test can run it; (2) the test-only build of `wtl3132.c` with the
  alternative STALL rule (§§6.1, 15), under which the pins must pass
  as they do under the shipped rule, since both fit every recovered
  word; it waits on (1), so that it runs all three; (3) the `fpu-*.cm2t` test programs, once
  test programs name SPRINT and the FPU fields (below); (4) a cold-boot
  replay on a CM-200 configuration, which runs cold boot's FPU probe
  and the WTL3164's initialization through the model, once cm2 has
  CM-200 configurations; (5) the reporting §12.3 asks of the
  `sprint-*` workloads beyond host time per bundle: `-a` turns off
  only the `array-*` fast paths, so `sprint-lazy`,
  `sprint-narrow-marks` and `fpu-host` are measured off only by hand
  with `-n`; modeled time per operation is not printed; and the
  `seq-paris-fadd` workload is not built. Recommended: let `-a` take
  each fast path a workload's machine uses (the `sprint-` and `fpu-`
  ones for the SPRINT workloads), print modeled ns per bundle beside
  host ns, and add `seq-paris-fadd` with the part's-work report of the
  SPRINT item above.

- **[Medium] Framebuffer: build `docs/design-framebuffer.md`**
  (`src/io/`, `src/array/`, `src/core/`,
  `src/panel/`, `tools/panel/`, `tools/frontend/lib/cm2fe/`; design
  D33 to D36; `docs/plan.md` Stage 9). Goal: TMC's demos and libraries
  find a framebuffer in the display menu and draw on it, with the
  picture on the host as RGB tiles on the front panel's channel and in
  `-G` files, the project owner's choice (the design's decision Q1).
  The I/O system is on every machine, with the array's bus-read rule,
  the ready line, the board's registers and snapshots, its block
  transfers (superwords through the chips' I/O lines, and the serial
  path through register commands), the renderer, the inspection
  functions and `-G`. Two steps remain, in order: the picture's tiles on
  the front panel's channel, at its version 3, which extends the page's
  version 2 (`docs/design-panel.md` §5.4); the guest scenarios, most of
  which have run by hand and wait to be pinned. Beside them, the 2%
  budget that `array-lils` and
  `array-lls` may miss at 65,536 processors, the
  picture path's host measurements and the send buffer on Linux; and the
  remedies of the design's §12.4, only if a benchmark calls for one.
  The steps, with sections and tests, are in
  [docs/todo-framebuffer.md](docs/todo-framebuffer.md).

- **[Low] FPU models: the text trace does not name a word's FPU
  fields** (`src/array/trace.c`, `src/fpu/fpu.c` `fpu_describe()`;
  `docs/design-fpu.md` §7.5). §7.5 gives each word's FPU fields a
  comment from `fpu_describe()`, which both models implement, but the
  trace writes a bundle's fields and its cycle only, so a reader decodes
  `fp-instr` by hand. Write the comment for a bundle whose FPU fields
  are nonzero on a machine with FPUs, with a test of each model's text.

- **[Low] FPU models: the WTL3132's C bus without a result stage**
  (`src/fpu/wtl3132.c` `execute_result()`; `docs/design-fpu.md` §§5.1, 6.1). The
  data sheet sends the ALU's output to the C bus always [WTL3132
  p. 14], but the model reads a C-bus operand from the result stage
  writing in cycle 2, and a result that writes nothing (Cwen- off, Adst
  the C bus alone) takes no stage, so a C-bus MBin or ABin under it
  reads 0. Keep the value of every result on the C bus, which needs a
  stage, or a slot, that `writes` 0 does not empty, and a relation for
  it in §5.4; pin it with a test.

- **[Low] SPRINT: does the 1991 software write transposer B from the
  float bus on version 1?** (`src/sprint/sprint_decode.c`;
  `docs/design-sprint-fpu.md` §§1.5, 6.1; host measurements §9.2). On
  version 1, whose transposer B has no companion, such a write stops
  naming `sprint-companion-d`. That stops 172 literal SOPs of the
  6.1.04 image's primary layout, in 38 routines (the CMIS FPU routines
  named for the write and two queue routines), none on the cold-boot
  path. Find, in a dated research record, whether the run-time library
  selects other routines on a three-transposer SPRINT or issues these;
  if it issues them, the write needs a sourced meaning before a
  version-1 machine with FPUs can run them.

- **[Low] SPRINT: the two ISOP inferences have no software check**
  (`src/sprint/sprint_xfer.c`, `receive_isop()`;
  `docs/design-sprint-fpu.md` §6.5). `sprint-isop-status` (an ISOP's MB
  write of the status transposer checks the word but writes no slice,
  and its pointer control there moves nothing) and the ISOP case of
  `sprint-fb-no-path` (an offset read of the status transposer or the
  condition register forms no address) read the 1987 manual's p. 13-14
  rules together. Find, in a dated research record, whether any ISOP of
  the 6.1.04 image or its run-time library issues either; if one does,
  its use is the evidence to settle the reading.

## Bugs by subsystem

- **[Medium] Timing: host-time bounds and host-time measurements at the
  front end's 64 ns rate** (`tests/frontend-tools/coldboot-support.rb`,
  `network-support.rb`, `e2e-support.rb`,
  `test-launcher-coldboot-lisp.rb`; `docs/host-measurements.md`;
  `docs/design-frontend.md` §§12.2 to 12.4). The launcher runs QEMU at
  the `ss-600mp` entry's 64 ns, where the guest's own work spans four
  times the modeled time it did at 16 ns, so where the machine's idle
  cost dominates a scenario takes up to four times the host time
  (`design-frontend.md` §17.1). The work, which needs an idle primary
  host:
  - *Full-system tests.* Set the guest scenarios' host-time bounds
    (`coldboot-support.rb`, `network-support.rb`, `e2e-support.rb`) from
    runs at 64 ns on an idle primary host, and run every guest scenario
    at that rate. `test-launcher-coldboot-lisp.rb`'s bound of the band's
    session comes from research survey §63's run N6 at a load average
    near 10, and is set again with the others.
  - *Host time.* Measure what `design-frontend.md` §12.2 estimates, on
    an idle primary host, into `docs/host-measurements.md`: q from a
    guest compute loop timed before and after a cold boot at 64 ns, the
    measurement of `fe-coldboot` (§12.4), which `cm2-bench` lacks, so
    the loop runs through `cm2-launcher run` with a recording until the
    workload exists; and C again with `cm2-bench -g 1`, `-g 2` and `-g 4
    fe-idle-blink`, since host measurements §18 measured it at load
    averages of 200 to 300. No `cm2-bench` workload reads the
    instruction time, so its numbers do not move with the rate. Gate FR
    is measured at 64 ns once its benchmarks exist
    (`design-frontend.md` §12.3).
- **[Low] Router: what Cube-Sel-Xor holds during SPRINT's overwrite
  delivery** (`docs/design-router.md` §6.13, *CUBE<3>*; research survey
  §51, alternative 3). If the router took its parity command from the
  Cube-Sel latch (CUBE XOR Cube-Sel-Xor [BETA p. 8]) rather than from
  the CUBE field, the two readings would differ only while Cube-Sel-Xor
  is nonzero during routing. The delivery's cube-control write in
  `sprint-router.lisp` names only which-dims-send and
  which-dims-receive, so Cube-Sel-Xor takes whatever
  `setup-rug-register-data` gives an unnamed field, which the compiled
  1991 definitions define and no record has read. Read that default in a
  dated research record; if it is nonzero, §6.13 must weigh the
  Cube-Sel reading.

- **[Medium] SPRINT and array: a SPRINT word that keeps the step bus
  by bus costs about 20 µs at 8,192 processors** (`src/array/array.c`,
  the step's bus-by-bus drain, `check_drivers()`, `resolve_memory()`
  and `resolve_global()`; `docs/design-sprint-fpu.md` §12.1). A word
  that moves no lanes, and an MB write beside chips that drive and
  write no lane, take the one-pass step; one that drives the memory
  lanes, an MB write beside a STORE or a RUG read, or an ISOP keeps
  the step bus by bus. With `array-chips-alone` off, `cm2-bench -r 5
  sprint-transpose` gives 20.1 to 20.7 µs per bundle at 8,192
  processors and 159 µs at 65,536 in four sections, of which SPRINT's
  hooks take about 4.8 µs at 8,192 (Apple M4 Max, Apple clang 21.0.0,
  `-O2 -g`, one shard, median of 5, load averages 4 to 6; host
  measurements §28). A Time Profiler recording of it under the default
  set, whose MB reads keep the step bus by bus, put 22.0% of the
  samples in the drive-rule check's loops (`drive_faults()`,
  `drive_keeps_rule()`), 14.9% in `resolve_memory()`, 4.2% in
  `resolve_global()` and 2.3% in the `memset()` that clears each bus's
  `drive_values`. The cost is the array frame's, in every bundle the
  step takes bus by bus. Profile it per bus and cut the checks and
  clears a bus no driver declares, with before-and-after numbers.

- **[Low] Snapshots: the timing row admits a next slot far before T**
  (`src/core/timing.c`, `cm2_timing_check_at()`;
  `docs/design-snapshot.md` §6.2). The check refuses a next slot start
  past the first tick at or after T plus the longest slot, but has no
  lower bound, so an edited snapshot whose next start lies far before T
  restores and runs those slots on its next access, within the budget.
  Find whether every rest point with a running core has its next start
  at or after T's tick, and refuse below it, or state in the design why
  no lower bound holds.
- **[Low] Snapshots: the FPU's written-class numbering is not in the
  layout digest** (`src/fpu/fpu.h`, `FPU_CLASS_*`;
  `src/sprint/state.schema`, field `written`; `docs/design-snapshot.md`
  §5.5). The layout text gives `written` as two 64-bit words, not what
  each bit means, so a build that renumbers the classes reads an older
  snapshot's bits with new meanings under the same digest, and the
  restore checks catch only some of those cases. Put the class
  numbering into the layout text (an enumeration of bit positions in the
  schema, for example) so a renumbering changes the digest.

- **[Low] State schema generator: the generated register check costs
  more than the hand-written one** (`tools/gen/state_emit.c`;
  `src/seq/seq_state_gen.c`, `seq_core_check()`; `src/seq/seq.c`, the
  check and relation hooks). `seq_host_registers_check()` takes 19 ns
  against 13 ns at 0f62150, before the sequencer's state moved to the
  schema (5 x 10^6 calls on a valid core, Apple M4 Max, Apple clang 21,
  -O2, five interleaved rounds on a host at load average 46; an earlier
  measurement on a quieter host gave 12 ns against 7 ns at c06a298). The
  generated check calls no nested check that refuses nothing; the cost
  is its calls into `seq.c`'s check hooks and relation hooks, which
  another file holds, and a host READ or WRITE runs the check twice per
  member
  (`design-state-schema.md` §12). Inline the hooks into the generated
  code's file, or let a hook be declared `static inline` in a header
  the private include sees.
- **[Low] State schema: the sequencer's generated functions take the
  public `cm2_` prefix** (`tools/gen/state_emit.c`,
  `src/seq/state.schema`; owners `cm2_microword` and `cm2_seq_word`).
  The generator names an owner's functions after the owner, so owners
  named for public types put `cm2_microword_encode()`,
  `cm2_seq_word_parse()` and the rest into the namespace of the public
  API, where they crowd the public functions. Give the owner line a
  function prefix apart from its type (for example
  `prefix=seq_microword`), used for every generated name but the type's.
- **[Low] State schema: the restore corpora copy the saved layouts by
  hand** (`tests/fuzz/make-timing-corpus.rb`, `make-febi-corpus.rb`,
  `make-router-corpus.rb`, `make-seq-corpus.rb`;
  `docs/design-state-schema.md` §11.6). Each script writes its owner's
  saved form field by field, so a schema change that the script misses
  leaves seeds that no longer reach the refusal they are named for
  (`fuzz_seq_restore`'s replay requires the seeds marked valid to be
  accepted, so its valid seeds cannot drift unnoticed; its refusals can).
  Seed the corpora from the generated encoders through
  `tests/tools/state-corpus.c`, as the design says.

- **[Low] Array and microword: three edges of inference recording**
  (`docs/design-array.md` §5.2, §6.8, §7.2, §11.2;
  `docs/design-microword.md` §6.5). (1) Recording counts a listed
  reader's fields only when the part acts; state in the decode contract
  that whether a part acts comes from the fields it owns, and test it, or
  count the fields whenever the decode runs and list the over-record.
  (2) A LOADI addressing a board register other than 2 stops as
  `part-unmodeled` without recording the selection's inferences; have
  `array_record_selection()` record when a select entry addresses a
  board, or qualify "never misses". (3) Say whether a bundle that stops
  records its own marks and how its strict stop orders against its other
  stops, and add bundle k itself to the run-ahead and lockstep test.
- **[Low] Array: no name lookup for stop values read from a recording**
  (`src/array/decode.c`; `docs/design-array.md` §9.2; design D26). A
  machine stop record carries the array's reason as a number under
  source 0x02, and a replay or diagnostic that names the stop of an
  untrusted recording needs a lookup that returns no name for an unknown
  value instead of indexing the reason table, as the sequencer's
  `cm2_seq_stop_name_lookup()` does.
- **[Medium] Array: the packed engine misses budgets B1 and B2 and
  requirement N3**
  (`src/array/packed_engine.c`, `src/array/decode.c`, `src/array/array.c`;
  `docs/design-array.md` §§6.13, 6.14, 6.18, 12.1-12.3, 16.1;
  `docs/host-measurements.md` §§21, 24). One thread takes about 255 to
  270 ns per `array-lls` or `array-context` bundle at 8,192 processors,
  against B1's 60 ns and N3's 190, and 1.30 to 1.47 µs at 65,536,
  against B2's 190 ns (§24). About 212 ns of every bundle is fixed
  (§21), and four sections repeat most of it. Five steps cut it,
  following `docs/design-array.md` §6.18: the cycle-decided inferences
  in the driver, class facts per bundle, the decode split with the
  frozen configuration, the per-part field masks of the item "Array: a
  part's decode still sees every cycle field", and last the decode memo,
  the only step behind a measured gate. With them
  `docs/design-array.md` §12.1 projects about 210 to 240 ns at 8,192
  processors, which misses N3 even if every step gains the top of its
  estimate. The steps, with their estimates, tests and
  the rule for landing each, are in
  [docs/todo-array-cost.md](docs/todo-array-cost.md).
- **[Medium] Array: `array_step_node_words()` checks each chip's
  reach** (`src/array/array.c` `array_step_node_words()`,
  `step_may_reach_chip()`; `docs/design-array.md` §12.1). In a Time
  Profiler recording of `cm2-bench sprint-transpose` at 8,192
  processors under the default set, `array_step_node_words()` holds
  47% of the one-pass step's samples and its per-chip reach check
  25.4%, about 1.5 µs of an MB write's 5.8 µs (host measurements §28);
  session D runs 2.7 million such writes. A range inside one section
  whose two ends the caller reaches lies wholly within its reach, since
  every reach is an interval of chips, so the check can test the range
  once. Make that change on its own, with before-and-after `cm2-bench`
  numbers and a replay of session D.
- **[Low] Array: the packed engine's derived facts follow
  per-element lists** (`src/array/packed_engine.c` `packed_commit()`,
  `packed_restore()`). The flipper masks and identity flags, the
  pending-code summaries and the Parity-p count are each rederived where
  commit or restore names the element they come from, in two separate
  lists. A new derived fact must be added to both. One function that
  takes the changed element and its chips, called from both, would make
  the pairing hold by construction.
- **[Low] Array: the STORE's pass assumes next state is scratch**
  (`src/array/packed_engine.c` `store_words()`; `docs/design-array.md`
  §§6.1, 6.12, 6.18). `store_words()` declares the flag's, the global
  latch's and cube select's next words `restrict`, which holds while the
  serial path writes next state into scratch. The parallel path writes
  chip state in place, where the flag's next word is its current word,
  so building that path must drop the qualifiers there, or keep the
  STORE's next words in scratch, and measure the pass again.
- **[Low] Array: the engine pairs' SPRINT seeds keep two fast paths on
  the reference** (`tests/test_array_differential.c` `create_pair()`;
  `docs/design-array.md` §11.4; `docs/design-sprint-fpu.md` §11.4). On a
  seed that models SPRINT the reference keeps `sprint-lazy` and
  `sprint-narrow-marks`, since the pairs compare marks, run states and
  audit verdicts exactly and those two fast paths change them. A
  nesting compare would let those seeds run the reference with no fast
  paths: exact compares of the state, of the run state after a drain,
  of the records and of the cycle counts; a main `may_raise_error`
  implying the reference's, a main `may_stop` implying the reference's,
  and an idle reference bundle implying an idle main one; and a
  reference audit refused as `owner` accepted against a quiet main
  window.
- **[Low] Array: the parallel and fused runs' deviation marks and lane
  fill** (`src/array/packed_memory.c`, `src/array/ref_engine.c`
  `mark_row_may_deviate()`; `src/array/array.c` `step_chips_alone()`;
  `docs/design-array.md` §§6.13, 6.14, 7.3, invariant I6). Each engine's
  `mark_row_may_deviate()` is the one writer of a row's may-deviate bit
  and the engine's flag, called by the serial write funnel and restore;
  it is a file-local function while nothing else calls it. Building the
  parallel or fused path makes it an engine operation that the step
  driver calls before the run for every row a write of the run may
  deviate, has each shard fill its own ranges' lanes and set the memory
  lanes' bit in its own step, and adds I6's two pinned runs that reload,
  in the same run, a row an earlier bundle wrote with a deviation.
- **[Low] Bench: `cm2-bench` prints only the median of its runs**
  (`tools/cm2-bench.c`; `docs/todo-array-cost.md`, *Success*;
  `docs/host-measurements.md` §22). The landing rule for the cost steps
  asks that no workload slow beyond the spread of its five runs, which
  the output does not show. Print each workload's minimum and maximum
  of its `-r` runs beside the median.
- **[Low] Array: what rows streamed from DRAM cost the packed engine is
  unmeasured** (`tools/cm2-bench.c`; `docs/host-measurements.md` §21).
  §21 compares `array-lls` over 1,024 address pairs with `array-context`
  over 4, whose STOREs are also conditional, so the at most 4.2% between
  them does not isolate DRAM. Run one unconditional stream with only the
  address-pair count changed, 4 pairs against 1,024 (a workload or flag
  that sets the count), at 8,192 and 65,536 processors, and record it as
  a new dated section.
- **[Low] Array: the queue entry holds whole part declarations**
  (`src/array/array_types.h` array_part_cycles_t). Each decoded cycle
  carries every part's action by value, 480 of its 752 bytes on the
  primary host, so the queue of 4,096 bundles takes about 3 MiB per
  section. Measure with `cm2-bench` whether it costs cache misses at
  issue (part of the B1 item above, `docs/todo-array-cost.md`) and, if
  it does, keep part
  declarations in a per-part table. Clearing the cycle at each decode
  took 2.6% of an `array-context` bundle at 8,192 processors, and the
  read back four thousand bundles later is not separable in the profile
  (`docs/host-measurements.md` §21, which gives both numbers' sources).
  The decode memo (`docs/design-array.md` §6.18) copies a whole decoded
  cycle into the queue entry on every hit, so a smaller cycle also makes
  each hit cheaper.
- **[Low] Array: the derived canonical walk slows the differential
  suite by a quarter** (`src/array/array.c` visit_field). The walk steps an odometer
  over all four indices of every element and reads each through the
  generic `array_read_item()`; the differential runs walk the state
  without memory after every bundle statement, so `test_array_differential`
  takes about 55 s against 44 s for a walk written out field by field
  (M4 Max, Apple clang, -O2 -g, host load about 33, three alternating
  runs each). Stepping only the indices a field uses, or reading a
  field's elements through one reader chosen per field, would win most
  of it back without a list of fields.
- **[Low] Array tests: the differential suite runs a fifth of design
  §11.2's bundles in many times its time** (`tests/test_array_differential.c`
  DEFAULT_BUNDLES, OTHER_BUNDLES; `docs/design-array.md` §11.2). The
  design runs at least 10^6 bundles under the default set and 10^5
  under each other set, in about 2 s and 0.25 s. The suite runs
  2 × 10^5 and 2 × 10^4, and its default set alone takes about 35 s
  (M4 Max, Apple clang, -O2 -g, `CM2_TEST_FASTPATH_SET="all fast
  paths"`, load average near 11). Measure where the time goes, then
  either reach the design's counts within a stated time or restate
  §11.2's counts and estimate from the measurement.
- **[Medium] Array: the reference engine and the step bus by bus miss
  budget B4** (`src/array/array.c` resolve_memory;
  `docs/design-array.md` §12.3, §11.4; `docs/host-measurements.md` §6).
  At 8,192 processors the reference engine takes 41 to 50 µs per
  `array-lls` bundle (`-F`) against B4's 20 µs, and the packed engine bus
  by bus (`-n array-chips-alone`) 21 to 24 µs, against 64 to 66 µs and
  40 to 45 µs for master 116a555 in the same rounds (Apple M4 Max,
  Apple clang 21.0.0, `-O2 -g`, `cm2-bench -r 5`, two rounds
  alternating, host loads 60 to 150). Each driver's slot is checked in
  one pass and the memory lanes read only the declared drivers; what
  remains is the per-chip resolution of each lane group, with an engine
  call per chip for the stored word. Because of it `make check` runs
  the differential suite at a fifth of §11.4's length (2×10^5 bundles
  under the default set, 2×10^4 under each other) and `make
  check-differential` runs the full length; restore the full length to
  `make check` once the step meets B4, for example by resolving each
  lane group per range from the engine's rows.
- **[Low] Array: no 128-bit step functions** (`docs/design-array.md`
  §6.12, §7.5). `array-simd128` is not built. clang already vectorizes
  the 64-bit loops of the common step functions two words at a time, so
  measure what explicit NEON kernels would add before building them.
  The profile of `docs/host-measurements.md` §21 finds every hot STORE,
  LOADA and LOADB loop vectorized at 128 bits but two: the global-lines
  test, and the flip itself, a scalar loop of about 30 instructions a
  word that a test of each word's masks keeps scalar, 20 to 26% of an
  `array-flip` bundle. A separate 128-bit engine path would gain little
  beyond the flipper.
- **[Low] Array: no injected heap-allocation failures at creation**
  (`docs/design-array.md` §11.6; `src/array/packed_engine.c`
  packed_create, `src/array/ref_engine.c`). Reservation and commit
  failures are injected through `cm2_vm_inject_failure()` and tested
  (`tests/test_array_api.c` test_creation_failures,
  test_commit_failure), but nothing makes the engines' `calloc()` calls
  fail, so their NULL paths run in no test. Add a test-only allocation
  hook or route creation's allocations through one counted function.
- **[Low] Array: the fast-path ablations were measured on a loaded host**
  (`docs/host-measurements.md` §6; `tools/cm2-bench.c`). The columns
  without `array-idle-skip` and without `array-flip-skip` differ from the
  default by less than the run-to-run noise at a load average of about
  65, so they show nothing about those fast paths. Re-run `cm2-bench -a`
  at 8,192 and 65,536 processors on an idle host and record the result
  as a new dated section.
- **[Low] Array: the agreeing-records reach has no user**
  (`src/array/part.h:63` `CM2_ARRAY_REACH_AGREEING_RECORDS`;
  `src/array/decode.c`, the agreeing-records rule in the decode of each
  section). No part declares it, and `docs/design-array.md` §7.2 has no
  such reach: the cube wires take `CM2_ARRAY_REACH_ANY_RECORDS` and the
  router `CM2_ARRAY_REACH_OWN_SECTION`. Delete the enumerator and the
  rule, and `records_differ` if nothing else reads it.
- **[Low] FPU models: the WTL3164 model against Weitek's data sheet,
  what is left** (`src/fpu/wtl3164.c`, `src/fpu/wtl3164_arith.c`,
  `src/core/inference.c`, `tests/test_fpu_wtl3164.c`;
  `docs/design-fpu.md` §6.2; research survey §57). The model decodes
  the data sheet's listing and gives the values Paris sees by its
  rules. Left: a source exception's flags a word early, an unordered
  compare's entry, the code-register map test, crafted-snapshot
  residuals and the rest. The items, with pages and functions, are in
  [docs/todo-fpu-wtl3164.md](docs/todo-fpu-wtl3164.md).
- **[Medium] FPU models: what the words `fpu_may_stop()` marks cost the
  sequencer's run-ahead** (`src/fpu/wtl3164.c`, `tools/cm2-bench.c`;
  `docs/design-fpu.md` §6.2, *Timing settings*, §16.3 item 4; research
  survey §62.1, finding 12). Every WTL3164 dynamic word with BADDR 1 or
  3 and EFADDR and XCNT zero runs on the serial path, since only such a
  word can decode to a code or status register load. The 6.1.04 image
  has 37 such literal words, 36 of them transfers; TMC's WTL3164 IMPs
  have 50 such arguments, 32 of them operations on R1 or R3 in the
  polynomial band and exponential IMPs, which every transcendental
  runs. Once the revised model is built, measure with `cm2-bench` on a
  transcendental workload how many receives the marking sends to the
  serial path and what they cost against the same run unmarked; if the
  cost matters, weigh the alternatives §16.3 item 4 names.
- **[Medium] FPU models: the kernels miss budgets F1 and F2**
  (`src/fpu/wtl3132.c`, `src/fpu/wtl3164.c`, `src/fpu/fpu.c`,
  `src/fpu/fpu_fast.c`, `src/platform/simd.h`; `docs/design-fpu.md`
  §§1.4, 12.2, 12.3, 13).
  `cm2-bench fpu-host-kernel` gives about 14 ns per node and
  instruction for a WTL3132 fadd, and for an fmac with ABin 0.0, with
  `fpu-host` on, and about 24 ns with it off, against F1's 0.6 ns and
  F2's 30 ns; `fpu-wrapper-kernel`, whose lanes all leave the domain,
  gives about 18 ns off and 20 ns on, the kernel's pass wasted (Apple
  M4 Max, Apple clang 21, `-O2 -g`, 256 and 2,048 nodes, the median of
  three interleaved rounds, each the median of 5 runs, on a host with a
  load average near 50; no idle-host figure yet). A review of the code puts about 15 ns per node in bookkeeping
  around the arithmetic: `fpu_at()` recomputed for every slot,
  `fpu_find_load()` called per node (the WTL3132's `form()` hoists it
  out of the node loop; the WTL3164's applies do not), per-lane copies of
  `w32_operands_t` and `w32_outcome_t`, `note_lane()`'s loop over the
  seven readings per lane, and `w32_apply()`'s scatter of each result.
  The kernel itself is scalar, about 1.9 ns per lane, where §12.3
  budgets the NEON kernel through `simd.h` at 0.29 ns, and it enters
  and leaves the host environment once per 32 lanes. The plan: work per
  block on whole rows instead of per node; the NEON kernel through
  `src/platform/simd.h`, which §§1.4 and 13 name and the tree does not
  have yet (a host without vector support reports `fpu-host`
  unavailable); skip gathering lane facts when the domain mask is full;
  hoist the decisions that do not vary by node out of the node loops;
  and one environment bracket per `fpu_word()`. The reviewer judges
  about 1 ns per node and instruction realistic after that, so F1 may
  need re-deriving as about 1 to 1.5 ns for `fpu_word()` with 0.6 ns
  for the kernel alone: a design question for the user (§12.2 makes a
  missed budget one), to settle once the plan is built and measured on
  an idle host.
- **[Low] FPU models: count the floadrc words the C-bus rule decides**
  (`docs/design-fpu.md` §§6.1, 16.1; `research/sprint-fpu/sprint-words.rb`).
  A floadrc's own C-bus operands take its word, and any other C-bus
  operand, or a C write a floadrc pre-empts, rests on `wtl3132-c-bus` or
  `wtl3132-same-cycle`. Count the 6.1.04 image's literal WTL3132
  dynamics with IOCt floadrc, pair each with the static it executes
  under by the STALL rule, and count those whose result one of the two
  readings decides, in a dated research record. In the same record,
  check whether the image was assembled for the WTL3132A configuration,
  whose "load bug" fix puts an I/O-nop dynamic before each run of loads
  (tape 2 `cmis/uc/f6101/ucmacros.lisp`, `defs.lisp`), and that the
  STALL rule (`wtl3132-stall`) fits those words too.
- **[Low] Build: Linux paths untested** (`Makefile`, `src/platform/`).
  The Linux branches (`-D_DEFAULT_SOURCE`, `-pthread`, `check-lsan`,
  `check-msan`, `getauxval` SHA-2 detection, `-march=armv8-a+crypto` for
  the FreeBSD arm64 SHA-256 file, the `madvise(MADV_DONTNEED)` decommit
  in `vm.c`) have never been built. Build and run `make check` and the
  sanitizer targets on Linux x86-64 and AArch64.
- **[Low] Tests: steps that change state chained in `&&` and `||`**
  (`tests/test_router_testers.c`, `tests/test_paris_smoke.c`). The
  heart and ejector testers' cases (`issue()`, `read_switch_lists()`,
  `run_forward_switch()`, `run_backward_switch()`, `run_hold()`,
  `run_column()`, the `run_ejector_*()` cases) and the Paris smoke
  cases' sequences still run several bundles or macroinstructions in
  one condition or an `ok = ... &&` chain, which the style guide's
  "make execution and failure handling explicit" rules out. Give each
  step its own statement and check, as the other testers' cases do.
- **[Low] Tests: timings that are not bounds can still lose to heavy
  load** (`tests/frontend-tools/test-launcher-panel.rb`,
  `test-launcher-run.rb`, `test-launcher-signals.rb`,
  `test-console.rb`; `tools/panel/test-panel.rb`). Every wall-clock
  bound of the Ruby tests scales through `tests/time-bounds.rb`, but a
  few checks still rest on host timing a bound cannot absorb: a fixed
  `sleep` that waits for something no file or log shows (the launcher
  reading `ready` within `sleep 0.5`, the fake QEMU answering yields
  within `sleep(0.2)`, children outliving a first SIGINT within
  `sleep 0.5`, a stale line reaching the console's socket within
  `sleep 0.1`), and checks of a limit the code under test keeps (the
  panel's late-pass case wants the SIGKILL more than 0.2 s away 0.1 s
  after SIGTERM; its late-report case gives a stand-in that exits
  0.2 s after its report an exit limit of 1 s; the viewer's write
  limit of 500 ms). The `ready` case of `test-launcher-run.rb` (a
  second SIGINT before QEMU's spawn) has failed in `make check` on the
  primary host at a load average above 100, and passed when re-run; no
  other has been seen to fail. `test-console.rb` runs alone
  (`CHECK_ALONE_TEST`) for its case. Give each sleep an
  observable to wait for, and widen each such limit together with the
  stimulus it is checked against.
- **[Low] Front end: a SIGINT once failed to end `run_short`'s child**
  (`tools/frontend/lib/cm2fe/child.rb` `run_short()`;
  `tests/frontend-tools/test-launcher-parts.rb`, "a SIGINT ends a
  short-lived child at once"). In one `make check` on a heavily loaded
  primary host the check failed with `Interrupted` raised after 301 s:
  the SIGINT was taken, but the child, `sleep 300`, ran to its end, so
  the SIGTERM that `run_short()` sends on the first ending signal did
  not end it or was not sent. The test passes alone. Find whether the
  SIGTERM can reach the child before its Ruby can act on it, or the
  signal pipe's wake-up can be lost, and pin the case.
- **[Low] Front end: no test pins the CM clock calibration**
  (the guest scenarios, `design-frontend.md` §11.4; research survey §54).
  Nothing checks that a program attaching on the full system prints
  "CM speed = 7.00 MHz" on a CM-2 configuration. Add a scenario that
  runs `cmverify` after the guest's first clock resynchronization, or
  on an image with `_dosynctodr` set to 0, and checks the line; a
  native-API test can check that the real-time count over a
  front-end-stamped interval is exactly 7,000,000 per second.
- **[Low] Front end: cm2-xchg opens its inputs outside the funnel**
  (`tools/frontend/lib/cm2fe/xchg.rb` `copy_host_file()`,
  `open_disk()`; `docs/design-frontend.md` §10.4). The launcher's
  library opens every path through `files.rb`'s funnels, which a
  source test in `tests/frontend-tools/test-launcher-parts.rb`
  enforces; xchg.rb's two readers predate the funnel and open their
  paths themselves (`O_NONBLOCK` and a regular-file check on the open
  descriptor, but no size limit and no `O_NOCTTY`), so the test
  exempts those two methods by name. Move both onto
  `Files.open_input`, the host file's size check kept, and drop the
  exemption.
- **[Low] Front end: the drain rule reads the control channel without
  bound** (`docs/design-snapshot.md` §6.3, *The drain rule*;
  `docs/design-frontend.md` §6.8, *The loop*, steps 4 and 7). Each pass
  of the launcher's loop reads the control channel once, so a machine
  that writes reports without pause cannot keep a signal waiting; the
  drain rule, which the QMP client will need, reads it until a read
  would block before each QMP message, which such a machine could keep
  from ending. Bound the drain when the QMP client is built, for
  example by the bytes the socket held when the QMP message arrived
  (`FIONREAD`), and test it with a flooding fake.
- **[Low] Front end: the result file can name a recording serve did
  not write** (`tools/frontend/lib/cm2fe/run.rb` `recording_path`;
  `tools/cm2-emu/serve.c` `name_recording()`; `docs/design-frontend.md`
  §§5.5, 7.1). The launcher checks that the user's `-o` path is free
  and passes it to `cm2-emu serve -o`, and the result file's
  `recording` names that path. If another program puts a file there
  after the launcher's check and before the session begins, serve
  leaves that file alone and the recording keeps serve's own name, which
  only `machine.err` gives, and the result file names another program's
  file; on a file system without hard links it names a path that holds
  nothing. Have the launcher learn the name serve kept, for example from
  `ended` or a line on standard error, and record that.
- **[Low] Front end: `cm2-mkimage`'s verify step parses the generator's
  text** (`tools/frontend/cm2-mkimage` `check_attach_lines()`,
  `KERNEL_CONFIG_LINE`; `tools/frontend/lib/cm2fe/guest_config.rb`;
  `docs/design-frontend.md` §6.9). The step takes the units, their
  addresses and vectors from the generated `kernel-config` text by a
  regular expression, so a change of the text's format breaks the check
  and not the generator's own tests. Have `GuestConfig` return the units
  as structured values (`febi_units` and the vector and address of each)
  and compare the attach lines with those.
- **[Low] Front end: `cm2-mkimage` names the revision of any enclosing
  git repository** (`tools/frontend/cm2-mkimage` `cm2_revision()`).
  `git -C tools/frontend describe` searches upward, so a cm2 tree
  without its own `.git` inside another repository records that
  repository's revision in build-info. Record it only when
  `git rev-parse --show-toplevel` is the cm2 tree itself, as cm2-qemu's
  `cm2/build.sh` does.
- **[Medium] Front end: a `cm2-mkimage` build hung once in its kernel
  build** (`tools/frontend/cm2-mkimage` `customize`,
  `tools/frontend/guest/setup.sh` step 3). Two builds started together
  on the primary host from an installed copy, `cm2-8k` and `cm2-64k`;
  the 64K one finished its customize step in 77 s, while the 8K one
  printed `setup.sh: step 3: configure and build kernel CMFE` and then
  nothing for over 10 minutes, until it was stopped. Through the QEMU
  monitor the guest sat in the kernel's idle loop (`spl0` called again
  and again), with no interrupt pending and both disks idle, so every
  guest process was asleep; cm2-emu was busy in `felink_serve()`. A
  second build of the same configuration, run alone, passed in 59 s.
  The step's bound is 45 minutes, so a user waits that long before the
  build fails. Find what the sleeping process waits for (a lost wake-up,
  a guest clock that stops advancing while the guest idles under load),
  and whether two front ends at once make it likelier.
- **[Low] Front end: `cm2-mkimage` finds out about cm2-qemu late**
  (`tools/frontend/cm2-mkimage`). With neither `-q` nor `CM2_QEMU`, the
  builder hashes all the media, about 840 MB, and writes the exchange
  disk before its install step's launcher says "no cm2-qemu
  installation: give -q or set CM2_QEMU" and the build fails, leaving
  `OUTPUT.failed.XXXXXX`. Resolve the installation, as the launcher
  does, before the first step.
- **[Low] Front end: every link against the Paris library warns that
  its table of contents is out of date** (`tools/frontend/guest/setup.sh`
  step 6). `cc ... -lparis` on an image prints "ld:
  /usr/local/lib/libparis.sa.6104.0: warning: table of contents for
  archive is out of date; rerun ranlib(1)", and the program links and
  runs. The step touches the tables of `lib.sun4/*.a` with `ranlib -t`,
  as TMC's installer does, but not those of the shared libraries' data
  archives, `*.sa.*`. Touch those too and check that the image
  builder's end-to-end test sees no warning.
- **[Low] Front end: no test reads the user's ARC61 apart from a full
  build** (`tools/frontend/lib/cm2fe/payload.rb`; `docs/design-frontend.md`
  §11, the tape reader's tests). The design's test that reads ARC61 from
  the media directory `CM2_MEDIA_DIR` names, checks each tape file's
  hash and every recipe member's, and takes seconds is not written; only
  `test-mkimage-build.rb` reads the real tapes, as part of a whole
  build.
- **[Low] Front end: Prism beyond running a program is untried**
  (`tools/frontend/cm2-mkimage` `lay_out_prism()`;
  `docs/design-frontend.md` §6.9). On an image built with Prism 1.2,
  `test-mkimage-build.rb` runs a program compiled with `cs -g` under
  `prism -C`. Its Motif window over X, breakpoints and stepping (which
  rest on `ptrace` in the guest), and the performance data of `cs
  -cmprofile` have not been tried; try them on an 8-bit Xvfb or Xephyr
  and record what works in the research survey.
- **[Low] Front end: the picture checks see colormap indices, not the
  programs' colours** (`tests/frontend-tools/test-mkimage-build.rb`
  `screen_pixels()`). The checks of julia's and test-draw-circles'
  pictures hash the pixel values of Xvfb's screen file, so a program
  that drew the right indices with a broken colormap would pass. The
  file's colormap is no help: measured with that test, both pictures
  resolve through Xvfb's default colormap, all 256 entries the same as
  an empty screen's, where the circles' slots 0 and 255 are both black
  (*inference:* no window manager runs to install a program's own
  colormap). Check the
  colours of the programs' windows instead: read each window's
  colormap from the host (an X client such as `xwd -id`, or a minimal
  window manager that installs it), or from the guest with
  OpenWindows' tools, and pin it.
- **[Low] Front end: the exact-stamp rule for DETACH lives in the
  session, not the funnel** (`src/felink/session.c` `handle_detach()`;
  `src/frontend/funnel.c` `fe_end_time_valid()`;
  `docs/design-snapshot.md` funnel schema). The session admits a DETACH
  only with the stamp of the request whose reply it rejects, but the
  funnel still checks a DETACHED end against the bounds as they stood
  before the latest reply, so a hand-made recording can replay a
  DETACHED end the session would never produce. Move the rule into the
  funnel: keep the rejectable request's stamp and a validity flag, set
  at a delivery and cleared at the top of `take_access()` and
  `fe_yield()`, and have `fe_end_time_valid(FE_END_DETACHED)` admit that
  stamp alone. No reply can be rejected at a rest point, so
  `before_completion_ns` and `before_reply_ns` then stop being snapshot
  state. Do it after the machine snapshots land, since it changes the
  funnel's schema.
- **[Low] Front end: another copy of `cmchmod` and `cmfind`**
  (`docs/design-frontend.md` §6.9, the recipe's base members). All three
  readings of CMSS 6.1 tape 1 lost the same records inside
  `bin.sun4/cmchmod` (2) and `bin.sun4/cmfind` (4), so the image leaves
  both out (research survey §42). Look for another copy of tape 1, or of
  the two 6.1 programs, and pin them in the recipe if one is found. The
  merge's two leads fill only members ARC611 replaces and are not needed.
- **[Low] Front end: telnet BREAK on the 600MP console**
  (`research/qemu/console.rb break`). A BREAK left SunOS looping in the
  serial driver's interrupt handling (research survey §10). Find whether
  QEMU's ESCC model or the firmware's abort entry is at fault before tests
  rely on Stop-A.
- **[Low] Front end: crash dumps on the 600MP model**
  (`research/qemu/`, cm2-qemu). After the driver panic in research survey
  §10 ("Without a FEBI"), SunOS 4.1.4 faults again while writing its crash
  dump, on an unmapped kernel address in `get_mmu_entry`, so the dump does
  not complete; one earlier run stalled after `syncing file systems...`
  instead (survey §10, "Crash dumps on the 600MP model"). Dumps help
  diagnose guest panics during Stage 4 bring-up; find whether QEMU's model
  or SunOS's sun4m dump path is at fault.
- **[Low] Front end: QEMU enables the virtual clock for a stopped CPU**
  (upstream QEMU `accel/tcg/tcg-accel-ops-rr.c:274-276`;
  `docs/design-frontend.md` §6.3). `pause_all_vcpus()` disables the
  virtual clock (`system/cpus.c:649`), but the round-robin CPU loop
  enables it again for each CPU before it checks whether that CPU can
  run. A plain stop is not affected, because the stop's exit request
  breaks the loop first (checked with lldb under -icount); the CPU
  thread's next wake while the VM is stopped, from queued CPU work,
  leaves the clock enabled, and a virtual-clock timer that is due then
  fires. A device timer can then change state while the
  VM is stopped; one that calls `cpu_resume()` (`system/cpus.c:624-629`)
  clears the CPU's stopped flag, although the CPU does not execute until
  the VM runs (`cpu_can_run()`, `system/cpus.c:333-342`). cm2-qemu's
  holds avoid that by resuming only while the VM runs. Worth reporting
  upstream with a reproducer; cm2-qemu `tests/notes-vclock-stopped-cpu.md`
  has the code path, a proposed fix and what a reproducer needs (no
  HMP-only trigger found yet).
- **[Low] Front end: QEMU's sun4m IOMMU lets DVMA reach any physical
  space** (upstream QEMU `hw/sparc/sun4m_iommu.c:287-328`;
  `docs/design-frontend.md` §6.2). The Sun-4M architecture ends a DVMA
  transfer whose IOMMU mapping points anywhere but main memory, the MBus's
  reserved spaces and SBus slaves with an error acknowledge (S4MARCH
  §10.4). QEMU's model translates every valid entry into the whole system
  address space (36-bit with cm2-qemu commit 8), so DVMA reaches VME space
  and other device registers.
  cm2-qemu's VME interface refuses every master but the CPU itself. Worth
  proposing the check upstream.
- **[Low] Front end: QEMU's `loadvm` during an outgoing migration
  changes the machine before it fails** (upstream QEMU
  `migration/savevm.c:3456-3540`; `docs/design-snapshot.md` §6.3, *The
  exception*). `load_snapshot()` reverts the disks (line 3507) and
  resets the machine (3519) before it registers the migration's yank
  instance (3522). An outgoing migration holds that instance from
  `migrate_prepare()` (`migration/migration.c:2068`) to its cleanup
  (1389), so the registration fails with "duplicate yank instance"
  (`util/yank.c:86-88`) and leaves a reset machine on reverted disks,
  which the migration then saves. `qemu_savevm_state()` refuses to run
  during a migration (`migration/savevm.c:1899`); `load_snapshot()` has
  no such check. For the user to report upstream if they wish, with the
  same check, made before anything changes, as the fix.
- **[Low] Front end: no test reaches vme-remote's close for a cycle
  that starts before its last completion** (cm2-qemu commit 7, test
  `remote-time-limit`; `docs/design-frontend.md` §6.4, *One send
  function*, and §11.5). Only `xen-load-devices-state` can turn the
  clock back under a live exchange, and QEMU 11.1.2 aborts in
  `yank_unregister_instance()` after it on the sun4m machine, so the
  harness skips the test. Find the cause of the abort, report it
  upstream, and un-skip the test once QEMU is fixed. Until then, give
  the close a focused test in cm2-qemu that turns the device's clock
  back without the Xen loader.
- **[Low] Front end: offer cm2-qemu commit 3 (bypass ASIs) upstream**
  (cm2-qemu commit 3; `docs/design-frontend.md` §6.2, §15). Upstream
  QEMU performs loads and stores through ASIs 0x21 to 0x2F in a helper
  outside the I/O path, with unspecified attributes, so a device that
  reads the virtual clock during one makes QEMU exit with "Bad icount
  read" (reproduced with the 600MP VME control register, which SunOS
  4.1.4 programs through ASI 0x2F). Patch 3 ends the translation block
  after such an instruction and gives the access the CPU's attributes.
- **[Medium] cm2-qemu: vme-remote's exchange survives a load** (cm2-qemu
  commit 7, `hw/vme/vme-remote.c`; `docs/design-frontend.md` §§5.8, 6.4,
  11.5; cm2-qemu `docs/interop/vme-remote.rst` *Resuming*). The device
  migrates its exchange and applies it after a load with no check, so a
  snapshot from a QEMU with a larger quantum, or a crafted one, trips the
  assertions in `vme_remote_send`, `vme_remote_bus_reset` and
  `vme_remote_set_levels`, a host abort; and after a `loadvm` the
  rolled-back guest talks to a live FEBI, where a cycle stamped before the
  live last completion breaks the bus's completion check (commit 5,
  `vme_bus_check_completion`), another abort. Rebuild it as the design gives
  it, so that no load but `xen-load-devices-state` reaches a live exchange:
  (1) the states awaiting, attached and ended, with an empty image, every
  read 0, until a HELLO_REPLY accepts; (2) in `inmigrate`, no HELLO until
  the VM first starts, and then HELLO with RESUME and `start_ns` the
  migrated last reply when a migrated PAUSE is pending, or a closed
  connection; (3) a reset hold phase that forgets the migrated facts and
  ends the exchange for `RESET_TYPE_SNAPSHOT_LOAD`; (4) migrate only
  `VMSTATE_VME_SLAVE` and a `VMSTATE_WITH_TMP` copy of the PAUSE flag and
  the last reply, which the post-load keeps only while the exchange awaits,
  and drop the migrated exchange, its timers and `pending_at`; (5) at every
  start of the VM, a device that is not attached drives no level; (6) the
  send function stamps a cycle with its start on the bus and closes the
  connection without a frame for a cycle that starts before the last
  completion. The section keeps version 1 and its layout is re-pinned in
  place, since no cm2-qemu release has shipped vme-remote (design-frontend
  §5.8). Tests `remote-resume` and `remote-loadvm`.
- **[Low] cm2-qemu: the VME bus and vme-remote keep their times in range**
  (cm2-qemu commits 5 and 7, `hw/vme/vme-bus.c`, `hw/vme/vme-remote.c`;
  `docs/design-frontend.md` §§5.8, 6.1, 6.4, 11.5; cm2-qemu
  `docs/interop/vme-remote.rst` *Frames*, *Time rules*). Nothing bounds the
  bus's times: a clock or busy-until time that a crafted snapshot sets near
  2^63 makes the bus's start plus its period overflow, signed overflow in
  our own code, and vme-remote admits any quantum. In commit 5, add
  `VME_TIME_LIMIT` (2^62) and `VME_PERIOD_MAX` (2^60): a cycle that would
  start at or past the limit ends with `VME_BERR` at `now`, reaching no
  slave and leaving `busy_until`, a bus reset there calls no slave, and
  `vme_bus_init()` asserts the period's range. In commit 7, realize refuses a
  `quantum-ns` above 2^60, and the send function closes the connection
  without a frame instead of sending a stamp of 2^62 or later. Tests
  `vme-time-limit`, vme-remote's qtest at the end of the time range, and
  `remote-time-limit`.
- **[Medium] Machine: a stepped slot costs more on a machine of more
  sequencers, so a guest beside an idle gang runs slower**
  (`src/seq/seq_slot.c` `seq_slot()`, `src/core/machine.c`
  `machine_advance()`; `tools/cm2-bench.c` `-g`). After cold boot and
  `cmattach`'s detach, idle skipping covers a gang as it covers one
  sequencer: replaying the recordings of the cold-boot tests
  (`tests/frontend-tools/test-launcher-coldboot*.rb`) with `cm2-emu
  replay`, the 13 modeled seconds of SunOS's `sync; sync; halt` stepped
  1.45 to 1.64 million slots a modeled second and skipped the rest,
  about 77% of them, on every machine from 8,192 processors on one
  sequencer to 65,536 on four. The stepped slots are the blinking
  routine's address scans (`docs/research-survey.md` §65), which a
  gang's members run in step and which active skipping covers
  (`seq-active-skip`; `docs/host-measurements.md` §20). What grows is
  the host cost of each stepped slot.
  - *With idle skipping* the window cost 0.73 us a stepped slot on one
    sequencer of 8,192 processors (`test-launcher-coldboot`), 1.23 us on
    the gang of two of 32,768 (`-32k`) and 2.33 us on the gang of four
    of 65,536 (`-64k`): cm2 spent 1.15, 1.79 and 3.46 host seconds a
    modeled second, and the guest, which yields every modeled
    millisecond, waits for it. *Without it* the same windows cost 0.68,
    1.09 and 1.72 us a slot.
  - The difference, 0.05, 0.14 and 0.61 us, grows faster than the gang.
    *Inference:* it is the mix, not idle skipping's overhead: with
    skipping only the scans are stepped, whose active bundles do array
    work that grows with the processors, while without it the cheaper
    idle words of the counted waits, about three quarters of the slots,
    are averaged in. The skipper's own cost per stepped slot was not
    measured apart, so its share is unknown.
  - Halted sequencers add cost too: one running sequencer of 16,384
    processors stepped at 0.77 us alone (`-16k`), 0.84 us beside one
    halted sequencer (`-32k-plain`) and 1.03 us beside three
    (`-64k-plain`).
  - Each replay ran once on the primary host at load averages 200 to
    300, Apple LLVM 21.0.0 (clang-2100.3.34.2), `-O2 -g`. The
    full-system halts took 23.6 s (8,192 processors), 28.8 s (`cmattach
    -p32k`) and 50.6 s (`cmattach -p64k`), one run each at load
    averages 60 to 190.
  - `cm2-bench -g 1`, `-g 2` and `-g 4 fe-idle-blink` (8,192 processors
    on one sequencer, 32,768 on two, 65,536 on four; CMOST 6.1.1's
    `paris-ucode.cs` and `.mis`) step the dispatch wait without
    `seq-idle-skip`, panel off, at 0.34, 0.56 and 0.96 us a slot,
    against 0.50, 0.79 and 1.29 us on the baseline, master at fd17b56:
    67.5 million slots a run, the median of
    five `-r 1` runs, each run paired with one of the baseline and the
    pair's order alternating. Apple M4 Max, Apple LLVM 21.0.0
    (clang-2100.3.34.2), `-O2 -g`, 2026-10-29, one-minute load
    averages 6 to 17.
  - Where a stepped slot's host time goes (`sample(1)` of the same
    workloads): on one sequencer the array's issue takes 57%, its decode 32%
    (`decode_cycle()` 16%, `array_bundle_marks()` 10%), the execution
    of the queued bundle in `drain()` 18% and the canonical check of the
    issued record (`cm2_section_record_canonical()`) 4%; the
    sequencer's `seq_compute()` takes 17% and its commit 8%. On the gang
    of four the issue takes 51% and `seq_compute()` 25%: what grows with
    the members is each core's computation, each section's marks and
    canonical check, and the packed engine's execution over more
    processors. No single function dominates. A cache of decoded
    cycles keyed by the record without its MADDR lines would hit in the
    scans too: their words issue 6 distinct records apart from the
    lines (`docs/research-survey.md` §65, finding 4). The array's
    decode is 30.4% of a scan slot, but its marks
    (`array_bundle_marks()`, 8.9%) read array state in part, and such a
    cache leaves them to issue, so it saves at most about 21% of a scan
    slot (finding 6). `docs/design-sequencer.md` §15 weighs it beside
    active skipping, and `docs/design-array.md` §6.18 specifies it as
    the decode memo; issue computes the marks' class facts once per
    bundle and their dynamic half per cycle
    (`docs/todo-array-cost.md`, steps 3 and 6).

  Re-measure on an idle host. Cut the per-sequencer cost of a stepped
  slot, running or halted, and measure it with those runs and
  recordings.
- **[Medium] Machine: after *Lisp lets go of the 64K gang, the guest
  runs about ten times slower** (`src/seq/seq_skip.c`,
  `src/seq/seq_skip_active.c`; `docs/user-guide.md` §4.8). On the
  `cm2-64k` image, after `starlisp-ts`, `(cm:attach :64kp)`,
  `(*cold-boot)` and `(lcl:quit)`, the four sequencers are groups of
  their own and run the blinking routine out of phase, each at its own
  count and with its own scan lengths. Idle skipping covers their
  counted waits (`docs/design-sequencer.md` §6.9, "Cores out of
  phase"), but not a display scan of one core beside another core's
  wait or scan at another phase: the joint period, the least common
  multiple of a scan pass and the wait's three slots, passes
  `CM2_ARRAY_PERIOD_MAX`, and a waiting core would count more than once
  in it. Replaying a recording of that sequence with `cm2-emu replay`,
  about 10% of the slots after the release were stepped, nearly all of
  them in such scans; the gang's scans, in step, are actively skipped.
  `cs -o maze` then took 17.9 s and `halt` 31 s, against about 2 s and
  a few seconds on one sequencer (one run each on the primary host,
  beside a test run). A design for skipping each group on its own,
  which covers those scans, is on the local branch
  `parked/per-group-skip` (that branch's `docs/design-sequencer.md`
  §6.18). The user
  guide puts the four-sequencer demo last, and ends its run with
  Ctrl-A x, for this reason.
- **[Medium] Machine: no machine trace** (`src/core/machine.c`,
  `src/seq/seq_febi.c`; `docs/design-sequencer.md` §9, §11.4). The
  design describes the trace's events and who writes them, but names no
  call that attaches a sink and no line format, so the machine writes
  none and the machine-level run-ahead pair compares replies, stop
  records, inference records and digests without traces. Decide the
  attach call (beside `cm2_array_trace_attach()`) and the text sink's
  lines in the design, then build it and compare traces in
  `tests/support/machine_pairs.c`.
- **[Medium] Machine: the FEBI's and the funnel's allocations are not
  charged** (`src/core/machine.c`, `create_febi()`, `create_funnel()`;
  `docs/design-sequencer.md` §7.3). Creation charges the array and the
  sequencer to the host-memory budget, but not the FEBI unit or the
  funnel. Charge them, or state in §7.3 which parts the budget covers.
- **[Low] Machine tests: the group-of-one differential runs no cold-boot
  traffic** (`tests/test_partitions.c`, `test_group_of_one_alone()`;
  `docs/design-partitions.md` §11.3). The design lists cold boot
  fixtures among its traffic, but `cm2_machine_boot()` writes R0 0 and
  register 2 from the whole machine's size, so on the machine of four
  every sequencer boots and sequencer 0 is never a group of one, and the
  cold-boot replay's host part (`tests/test_coldboot_replay.c`, about a
  minute per fast-path set) is written for the 8,192-processor machine.
  Add a boot that leaves sequencer 0 alone and the others halted, and
  move the replay's host part into `tests/support` so the differential
  can drive both machines through it.
- **[Low] Machine tests: comparing two machines' memory takes seconds
  at 32,768 processors and up** (`src/array/snapshot.c`,
  `array_snapshot_differs()`, `cm2_array_state_digest()`;
  `tests/test_seq_pairs.c`, `pair_machines[]`;
  `tests/fuzz/fuzz_machine.c`, `MEMORY_PROCESSORS_MAX`). The comparison
  hashes each machine's memory element by element through the state
  digest: the gang-of-four fuzz seed `gang4-skew.bin`, on 32,768
  processors, replays in 9.4 s with it and 0.4 s without. So the pairs
  compare no memory on the 65,536-processor machine, and fuzz inputs
  above 16,384 processors compare none. Compare the memory rows
  directly, or digest them a row at a time, and lift both limits.
- **[Low] Machine tests: the snapshot pair's limit trial accepts any
  stop** (`tests/test_snapshot_continue.c`, `stop_after_save()`). It
  requires `tally.stopped`, so a script that ends in push-in-reset or
  another modeled stop passes without the microcycle limit or the trace
  allowance having stopped it. Require the limit's own stop code, as
  `test_seq_pairs.c` does for its budget trials, and build the trial so
  that only the limit can stop it (`machine_script_end_at_budget()`).
- **[Low] Machine tests: no machine the posting pair builds reaches its
  posting-stop branch** (`tests/support/machine_pairs.c`,
  `post_against_stand_in()`, `replay_recording()`;
  `tests/test_seq_pairs.c`, `test_posting_pair()`). On the lenient
  machines the pair builds, a post within the credit is always
  accepted, on one sequencer and on gangs of two and four: the credit is
  the guaranteed room of host 0's write group, which only a host access
  takes away, a gang's members agree in their FIFO lines or stop with
  gang-skew, and every access but a post grants the credit again. A
  strict machine built fresh cannot reach it either: it refuses every
  UCCSD write (`seq-uccsd-word-order`) and stops a core whose store is
  not in the known-contents table (`unknown-control-store`), so it runs
  no program and nothing changes between its credit and a post. The
  funnel's own posting stop is tested with the stub machine
  (`test_frontend_funnel.c`); the pair's branch, and the replay of a
  recording that ends in the stop, are not. A strict machine restored
  from a snapshot of a known store does run microcode, and a slot that
  refills its holding register between the credit and a post should
  make the post rest on an inference and be refused (an inference, not
  run). Drive the branch that way, or through a test-only hook that
  makes the FEBI refuse one post.
- **[Low] Machine: the public status-flag order repeats the
  sequencer's** (`include/cm2/machine.h`, `src/seq/seq_types.h`,
  `SEQ_ALU_STATUS_FLAGS`). The header lists the flags by hand; a test
  or a static assertion should tie the two orders.
- **[Low] Machine: one FEBI unit** (`src/core/machine.c`,
  `MACHINE_UNITS`, `check_config()`; design §9.4,
  `docs/design-partitions.md` §6.13). The configuration accepts
  `febi-units` from 1 to 4, but the machine refuses more than one with
  `CM2_ERR_UNSUPPORTED`, so every machine has unit 0 alone, which drives
  every sequencer while R0 routes them to host 0. Build the further
  units, each cabled to its Nexus host port; independent partitions
  wait for them. The group of one beside running partitions
  (`tests/test_partitions.c`) then gives each other partition host
  traffic of its own through its unit, and lets those partitions push
  output words, which no host reads while unit 0 is the only one.
- **[Low] Machine: a Paris program stalled once at its first read on
  the WTL3132 machine** (`src/core/machine.c`, `src/seq/seq_febi.c`;
  `historical/qemu/runs/fpu-1/`, README, "Stops and discrepancies",
  item 4). The FPU run's first `fpt2.c` on the 8,192-processor WTL3132
  machine queued all its operations, printed its first line and then
  waited at its first `CM_u_read_from_processor_1L` until ^C at the
  1,800 s bound; detach was clean. The host slept during the run, and
  the same program ran in 56 s later in the session, so the cause is
  not established and the stall was never reproduced. Its recording is
  kept as `historical/qemu/runs/fpu-1/recordings/fs32rec.rec.zst`.
  Replay it to tell a machine or felink fault from the host's sleep,
  and watch for the stall in
  `tests/frontend-tools/test-launcher-coldboot-wtl3132.rb`, which runs
  the same operations.
- **[Low] FEBI: is the top 64 KB of A24 space reachable?**
  (`src/core/config.c`, `check_febi_vme_placement()`; design §9.4,
  `docs/design-febi.md` §14.1, `docs/design-partitions.md` §6.13). The
  placement rule admits any base up to 16,777,216 - 65,536 x units, so
  `febi-vme-base 16711680` (0xFF0000) with one unit is accepted. On the
  600MP the A24 window covers addresses 0 to 0xFEFFFF and A16 space takes
  the top 64 KB (`docs/design-frontend.md` §6.2, from [VMEIG p. 8]), so a
  block there would alias A16 and never see an A24 cycle. Check the
  sources (the 600MP and other Sun VME adapters, the VME specification)
  and, if the top block is unreachable, bound the placement below it in
  the design and the rule.
- **[Low] Front end: a stream may begin past the time bound**
  (`src/frontend/funnel.c`, `fe_begin()`; `src/felink/session.c`,
  `accept_hello()`; `docs/design-frontend.md` §6.5 step 3). The design says
  a stream whose start breaks the time bound does not begin, but
  `fe_begin()` checks the start against `FE_TIME_MAX` alone. Accesses and
  yields keep the bound, so such a stream can only end in a protocol error
  at its first request. The session cannot meet one: the codec refuses a
  HELLO whose start is 2^62 or later, or whose quantum or bus timeout passes
  2^60, as malformed (cm2-qemu `docs/interop/vme-remote.rst` *Frames*),
  which keeps every start it passes within the bound. The native API and
  replay can: check the start in `fe_begin()`, and refuse such a recording
  header in replay.
- **[Low] Sequencer: a checked word that loads a bound register compares
  against the bound it replaces** (`src/seq/seq_step.c` `load_maddr()`;
  `docs/design-sequencer.md` §6.7; research survey §38, finding 6). The
  model compares every word's output with the bounds as committed, so a
  word that loads a bound and asks for the check latches an error when
  its output lies outside the old windows. TMC's MADDR diagnostic loads
  bounds with such words and, after raising the scratch upper bound from
  B/2 to B, expects no above-window error, so it fails under the model
  from its second step (reading `seq-bounds-model`, which marks every
  such word). The 1991 product never meets this: its four bound-loading
  words all set NO-BOUNDS. Before running TMC's diagnostics as fixtures,
  choose a reading that fits the diagnostic: the word compares against
  the bound it loads (the error PAL and the checkers' limit registers run
  on different clocks, SEQSCH sheets 22, 30), or U292, the registered PAL
  that decodes LD-MADDR into the checkers' carry and signed-compare
  inputs, alters or suppresses the comparison for bound-loading codes
  (SEQSCH sheet 30).
- **[Low] Sequencer: the derived epoch can repeat across a restore**
  (`src/seq/seq_hostops.c`, `current_epoch()`; `src/seq/seq.c`, the
  restore). The epoch is the next start tick plus the host generation,
  and a restore installs both from the snapshot, so a preparation made
  on the fresh sequencer before the restore commits after it when the
  sums happen to match. Only a caller that keeps a preparation across a
  restore meets it; make a restore end every earlier preparation (for
  example by a restore count in the epoch, kept out of snapshots).
- **[Low] Sequencer tests: no integration test of the returned global
  through the host interface** (`tests/test_seq_host.c`,
  `test_ucsr0_global`). The test plants the samples a UCSR0 read's bit
  26 comes from; add one in which running members' shift registers and
  sense lines produce them through `cm2_seq_sample()`.
- **[Low] Sequencer tests: no test build of `seq.c`**
  (`docs/design-sequencer.md` §11.2; `tests/test_seq_units.c`). Three
  groups of stops can be reached only by calling `seq.c`'s primitives
  out of order, so they run only against `seq.c` compiled into a test
  with `SEQ_TEST_PRIMITIVES`, which does not exist: the batch misuses
  (a batch opened, entered or ended out of order); the stop through
  `cm2_fatal()` of an entry point reached while a batch is open
  (`seq_enter()`); and the stops through `cm2_fatal()` of the restore's
  `set` and `mut` hooks (`seq_set_core()`, `seq_mut_memories()`,
  `seq_set_host_generation()` and the memories' `set` hooks behind
  `require_writable()`) called outside a restore. Build the test
  compilation and add a forked-child check of each.
- **[Low] Sequencer: three host-register cases the design leaves open**
  (`src/seq/seq_hostops.c`, `write_ucsr0()` and `member_registers()`;
  `docs/design-sequencer.md` §5.4, §6.5, §6.8). The model takes each as
  an inference: a UCSR0 write whose trap request (bits 12:10) is 0 to 3
  leaves no request, cancelling a pending one; CONTINUE acts only on a
  core held at a breakpoint; UCSR0 bit 9 changes what UCCSA and UCCSD
  read, not where a UCCSA or UCCSD write goes. Decide each in the design
  (a registry entry or a modeled stop) and pin it with a test.
- **[Low] Sequencer: allocation failure is exercised only for the FIFO
  rings** (`tests/test_seq_alloc.c`). The control stores and scratch RAMs
  `seq_create()` allocates have no failure test; interpose
  `seq_store_create()` as the rings' creator is, and make the scratch
  allocation a funnel the test can fail.
- **[Low] Sequencer: idle skipping's random loops miss three shapes**
  (`tests/support/seq_loops.c` `seq_loops_random_program()`;
  `docs/design-sequencer.md` §11.3). The random loops never count in the
  2910's counter R, never count in R and a 2901 register together, and
  never reach the truncation of the skipped periods to 32 bits in
  `advanced_registers()` (`src/seq/seq_skip.c`), which needs 2^32
  periods. R counting is covered by one directed case
  (`test_environment_members`). Add R and combined counting to the
  generator, and a closed-form check of a refresh-free self-loop run past
  2^32 periods.
- **[Low] Sequencer: idle skipping's back-off is unmeasured**
  (`src/seq/seq_skip.c` `backoff_fail()`, `log_slot()`;
  `docs/design-sequencer.md` §6.9, "Back-off"). Eight heads are kept,
  replaced oldest first, so more than eight heads in rotation re-log on
  every loop-back; and a host operation during a log counts as a failure,
  so a dispatch wait under frequent host pushes drifts toward the longest
  wait. With `seq-active-skip` on, each such log also runs under the
  array's audit until its first refusal (`docs/design-sequencer.md`
  §6.17, "What a refused attempt costs"). Measure both on a quiet
  host, with `cm2-bench fe-idle-blink` and a variant that pushes host
  operations during the wait, and change the rule if the overhead
  shows.
- **[Medium] Sequencer: active skipping's unit tests leave clauses
  untested** (`tests/test_seq_active.c`; `docs/design-sequencer.md`
  §11.2, *Active skipping*). The base loop, its off switch, eight
  eligibility clauses, the trace sink, the row match over zero and
  non-zero rows and under a moving STORE, the end lines, a restore
  while logging, the skip's entry of the final bundle's error mark
  (from marks cleared before the application), the chunks, the budget,
  four lifetime checks, three gangs, the lights and random active loops
  are pinned; these are not: an error sample while a section's error
  line is pending, a pop and a hold, a pair of STOREs that write a
  value and write back the one it replaced, a cycle that uses a modeled
  part (flag 6 with the router modeled), the evaluation's comparisons
  of a next address, a timing record, an inference mark and a stop
  refusing alone at the slot they name, the cost model taking k < A at
  an EEPROM event and A = 0 failing the back-off, `seq_skip_apply()`
  with an active summary from a slot observer and on a failed
  sequencer, an audit whose begin or end fails through a failing
  allocation, and, with `array-quiet-repeat` off, a row match forced to
  accept a differing row failing at the copy, which needs a test hook
  in the row match. The samples comparison (`REFUSED_SAMPLES` in
  `src/seq/seq_skip_active.c`) cannot refuse today: the samples a word
  needs depend only on the word and `reset_word_next`, both the
  observed slot's.
- **[Low] Sequencer: active skipping applies nothing with `sprint-lazy`
  off** (`src/sprint/sprint_decode.c` `sprint_decode()`,
  `src/array/audit.c`; `docs/design-sequencer.md` §11.4). Without
  `sprint-lazy` SPRINT decodes an action in every bundle, which the
  audit's owner test refuses, so the blinking display's scan is stepped
  in that set; results stay equal to stepping. `tests/test_seq_scan.c`
  leaves the set out of its machine case. Either let the owner test pass
  SPRINT's eager no-op or say in §11.4 that the pairs' requirement of an
  applied period holds only with `sprint-lazy` on.
- **[Low] Tests: the machine-level active-skipping pair reads no
  lights** (`tests/support/machine_pairs.c` `compare_machines()`;
  `docs/design-sequencer.md` §11.4). The S10 pair should read every
  light's latch and lit-cycle total and each sequencer's run state at
  every FEBI access; the machine pairs compare the state digest, which
  leaves the observation-only lights out. The rig's pairs
  (`tests/test_seq_active.c`) and `tests/test_seq_scan.c`'s machine case
  read them; add the readings to the machine pairs' comparison.
- **[Low] Fuzzing: `fuzz_seq`'s rig half has no host-operation script**
  (`tests/fuzz/fuzz_seq.c`; `docs/design-sequencer.md` §11.6). Between
  its advances the rig takes only a seeded input-FIFO push; the design's
  script also pops, writes and reads registers, resets, RUNs, requests
  traps, downloads UCCSD words and, on two and four cores, writes R0
  from several hosts.
- **[Low] Docs: `docs/design-sequencer.md` §12 names baselines that no
  longer step every slot** (`tools/cm2-bench.c` `seq_stepping_set()`).
  It gives `fe-idle-blink`'s baseline as `seq-idle-skip` off and
  `seq-slot`'s set as every fast path but `seq-idle-skip`; with
  `seq-active-skip` in the default set, active skipping takes the idle
  waits in those sets, so the bench drops both skipping fast paths.
  `seq-slot` also reports the set without `seq-idle-skip`, which adds
  active skipping's attempts, for the budget's comparison. The design's
  author restates the baselines and §11.6's corpus scripts
  (`tests/fuzz/make-seq-slot-corpus.rb` writes the `seq` corpus).
- **[Low] Sequencer: an active summary lives one advance**
  (`src/seq/seq_skip_active.c` `seq_skip_active_apply()`). The
  application refuses a summary made in another advance by comparing
  `seq_env_t.advance`, a serial that machine_advance() and the rig's
  advance increment. What the check protects is the environment an
  advance presents, the Nexus route among it; comparing the route
  instead would drop the serial and let a summary made at the end of
  one advance apply at the start of the next.
- **[Low] Sequencer: `seq_effects_equal_but_lines()` lists the effects
  record's members by hand** (`src/seq/seq_skip_active.c`). A member
  added to `seq_effects_t` must be added to the comparison; generating
  the comparison from the record's definition, as the state schemas'
  comparisons are, would make the list unnecessary.
- **[Low] Sequencer: eight back-off entries thrash under more heads**
  (`src/seq/seq_skip.c` `backoff_find()`, `SEQ_SKIP_BACKOFF_HEADS`). A
  program that loops back to more than eight distinct heads in turn
  evicts each head's entry before it comes round again, so every head
  is retried at every loop-back, and with `seq-active-skip` on each
  retry at a head named where every running core branched back logs
  under the array's audit. With `seq-idle-skip` on, sequencers in
  groups of their own that run programs of their own name a head at
  nearly every branch back of any core, as a vector of all their next
  addresses that seldom repeats, so back-off seldom engages and each
  such head pays an environment capture and a log that dies within a
  few slots; `cm2-bench` has no workload of independent groups to
  measure it. Measure on the cold-boot replays and on such a workload,
  and size the table or key it differently (for a head one core named,
  by that core and its address) if either shows the cost.
- **[Low] Sequencer: a summary whose head stops matching stays**
  (`src/seq/seq_skip.c` `apply_summary()`, `keep_summary()`). When the
  head re-check (`still_repeats()`) fails, the skip is refused but the
  summary lives on while the slots follow its log, so a loop whose
  latched status changes for good, a counting word that ends the
  period crossing bit 31, is stepped until the counter returns,
  up to 2^31 periods. Retire the summary when the re-check fails, so
  the loop is observed again, with a test that skipping resumes after
  the crossing.
- **[Low] Fuzzing: `fuzz_seq` compares padded structures as bytes**
  (`tests/fuzz/fuzz_seq.c`, the comparisons of `seq_compute()` with
  `seq_compute_stop()` and of the rig's per-slot effects). `memcmp()`
  of `seq_delta_t` and `seq_effects_t` reads their padding, whose
  bytes C leaves unspecified after member stores; compare them member
  by member, through `seq_core_differs()` and an effects comparison
  that covers every member.
- **[Low] Sequencer: idle skipping has no benchmark numbers**
  (`tools/cm2-bench.c`; `docs/design-sequencer.md` §6.9, §12;
  `docs/design-panel.md` §12.4). `fe-idle-blink` and `seq-slot` run the
  slot scheduler with `seq-idle-skip` on and off, but have only been run
  under heavy host load. Measure them on a quiet host and record the
  numbers in `docs/host-measurements.md`, with the `seq-step` and
  `seq-runahead-depth` numbers of the same run.
- **[Low] Sequencer: the interpreter's step may miss N3's 25 ns**
  (`src/seq/seq_step.c` `seq_compute()`; `docs/design-sequencer.md` N3,
  §12, §16.1). A `sample(1)` profile of the blinking display's address
  scan puts `seq_compute()` at 18.7% of a 388 ns stepped slot on one
  sequencer, about 73 ns, and about 60 ns without formation's 3.0%
  (`docs/research-survey.md` §65, finding 6), more than twice the
  budget of 25 ns per core per slot. A profile's inclusive share is not
  the step's own cost: measure `cm2-bench seq-step` on a quiet host,
  then bring the step within the budget or restate N3's first clause
  with the measurement.
- **[Medium] Router: traces show neither the partition groups nor the
  router** (`src/array/trace.c`, `src/array/testprog.c`;
  `docs/design-array.md` §§5.8, 5.9; `docs/design-router.md` §7.7). The
  `cm2-nano` text trace writes a bundle's fields but not `group`, and
  renders no ROUTE field or router register read by name, so a trace of
  a bundle with split groups does not replay to the same bundle. This
  matters to replay: the trace's machine line carries the router and
  the cube wires modeled (`docs/design-array.md` §5.9), so a traced
  cube transfer under split groups replays under one group, latches
  across the cut and ends in another state. Build the bundle line's
  `group.s=` names as the design gives them, written by the trace and
  read back by the parser, with their trace test (`docs/design-array.md`
  §11.2), and add the router's renderings.
- **[Low] Manual: the lens's size rests on a machine of unknown model**
  (`docs/cm2-manual.md` §11.4; `tools/panel/lib/cm2panel/layout.rb`
  `led_diameter`; research survey §60, finding 13). The 3 mm lens, 0.24
  of the housing pitch, is measured on CHMPH -03, a close-up of the
  Computer History Museum's X1124.93, which no source examined names a
  CM-1 or a CM-2; the museum exhibits a CM-1. Measure the lens on a
  close-up of a known CM-2 (HUDSONPH's, of one surviving machine), or
  find the catalog's model, and restate the estimate's source.
- **[Medium] Microcode: decide whether the no-FPU add's lost bit is
  TMC's or cm2's** (`docs/cm2-manual.md` §19.5; research survey §66,
  finding 3; `historical/qemu/runs/apps-1/`, sessions A, D and D2, and
  `checks/`). Without an FPU, cm2 gives 78 of 8,192 single sums one unit
  low where a sum just above a tie should round up. Read literally,
  TMC's alignment (tape 2 `paris/hardware/fp/beta/f6101/
  beta-float-ops.lisp`, UNSIGNED-SHIFT-RIGHT-WITH-STICKY-BIT-COMPUTED)
  drops one bit per pass from the sticky bit, but the scan and move
  macros it calls are not in any recovered source, so manual §19.5 states
  the lost bit as an inference and a defect in cm2's reference
  execution is not ruled out. Decide it in a dated research record by
  one of:
  - reading the assembled alignment loop in the 6.1.04 image (the
    scan's count and the move's start address);
  - expanding the scan and move macros in the `lisp-paris` band;
  - tracing 39139164160 + 835660800 cycle by cycle under `-F` against
    BETA's ALU definition;
  - finding a tolerance for these routines in TMC's float verifiers
    (`x-optional/verifiers/float/f6103`).

  Then restate §19.5, the book and the evidence-map row as fact or as
  a cm2 bug, and fix cm2 in the second case.
- **[Medium] Tests: pin the no-FPU floating point at the microcode
  level** (a test beside `tests/test_paris_smoke.c`; research survey
  §66, finding 3). No test pins what TMC's bit-serial routines do where
  they differ from IEEE. Like the Paris smoke test, boot the
  8,192-processor machine without FPUs from the 6.1.04 image that
  `CM2_RUNTIME_DIR` names, skip with a message when it is unset, issue
  the no-FPU routines by name through `cm2_machine_issue()`, and pin,
  citing `beta-float-ops.lisp` and §66:
  - a product exactly halfway between two singles (130687 x 65280
    gives 8531247616: ties round up);
  - 1 / 0 and 0 / 0 giving a signed zero with overflow set, an
    overflowing product giving infinity and an underflowing one zero;
  - labelled in the test as pinning an inference, a single add whose
    only set bit below the guard is the one the alignment drops
    (39139164160 + 835660800 gives 39974821888, one unit low).
- **[Low] FPU models: the WTL3132 model's single-precision square root
  is one unit low** (`src/fpu/wtl3132_arith.c`; `docs/design-fpu.md`
  §6.3, readings `wtl3132-fused-rounding` and
  `wtl3132-special-operands`; research survey §66, finding 3;
  `historical/qemu/runs/apps-1/F-fpu8k/out/e/fdiv2-3132.out`, recording
  `F.rec.zst`). C*'s sqrt of -1 and -4 gives 0x3f7fffff and 0x3fffffff
  on `cm2-8k-wtl3132.conf`, one unit below 1 and 2. TMC's square root
  for the chip (tape 2 `paris/hardware/fp/wtl3132/f6101/float-sqrt.lisp`,
  WTL3132-SQRT-REDUCED) refines a polynomial guess with Newton steps on
  the multiply-accumulate, so its last bit rests on how the model rounds
  that operation (`wtl3132-fused-rounding`). The Paris 6.1 release notes
  already say that single-precision square root is not IEEE compliant on
  WTL3132 machines [PARIS60 p. 702], so a low unit is plausible; whether
  the chip gives this one is unknown. Try positive perfect squares, and
  decide in a dated research record whether the reading or TMC's
  sequence produces the low unit.

## Security residuals

- **[Low] research: criterion 2 labels under a hostile field table and
  image** (`research/ucdecode.rb` `reserved_findings`). Each finding
  keeps its count and at most eight addresses, but an undefined-code
  label (`FIELD=v`) and a requires label (`... with FIELD=v`) carry a
  value the word chooses, so an image whose words all differ, under a
  table of many wide enum fields or requires rules, makes up to addresses
  times those rules distinct findings, each kept and printed. Cap the
  findings listed per category, with a count of the rest.
- **[Low] Front panel: the page trusts model.json's shape**
  (`tools/panel/web/panel.js`, `tools/panel/web/scene.js`;
  `docs/design-panel.md` §§5.5, 6.11). Before building the scene and
  allocating for it, the page checks the format string, the material
  fields and patterns, the number of parts and labels, and each
  prism's, label's and repeat's fields against fixed bounds as it
  builds them, looking names up among its
  own tables' only; it does not check the document's overall shape, the
  boxes' and rings' numbers or the room's. A malformed `model.json` can
  throw outside the load
  handler (a `null` document fails at `model.format`), allocate by a
  forged `lights.length` (an `InstancedMesh` of 50,000,000 instances
  asks for about 3.2 GB of matrices), or throw in `writeRadiance()` on
  every frame for a `section` that is negative or not an integer; an
  array given as `led.seen_through` is coerced to a property name.
  `TRANSMITTANCE_MIN` bounds the radiance of one light behind the
  window, not that of discs that overlap, and the layout places none
  that do. `model.json` is generated by `layout.rb` and served by the
  page's own viewer, so this is a residual, not a reachable attack. The
  fix is one bounded validation of the whole document, its counts,
  indices and names, before any text, UI or GPU work.

## Planned features

- **[Medium] Front end: one guest image for every machine configuration**
  (`tools/frontend/cm2-mkimage`, `tools/frontend/guest/setup.sh`,
  `tools/frontend/lib/cm2fe/guest_config.rb`, the launcher's image
  check; `docs/design-frontend.md` §6.9 and invariant I7). An image is
  sealed for one launcher configuration: the builder installs the guest
  files the configuration generates (TMC's configuration database,
  `configuration.lisp`, the FEBI unit names) and the manifest records
  their hash, which the launcher compares at every launch. A user who
  wants another machine size or FPU builds another image (about five
  minutes and 600 MB each), although nothing else in the image depends
  on the configuration. Instead, the launcher puts the generated files in
  place at each boot (in the run's overlay, or on a small disk the
  guest's startup copies from), so that one image serves every
  configuration and the guest agrees with the model by construction:
  the files always come from the run's own configuration. The manifest
  then drops the guest-configuration hash and I7 is restated. Design
  first.

- **[Low] Applications: a CM Fortran subset translator** (no code yet;
  `historical/sources/harvard-dpf`, `historical/sources/npac-hpfa`).
  No copy of TMC's `cmf` compiler is known to survive, and the later
  CM-2 releases (2.x) compile only the slicewise model, which needs the
  64-bit FPU. Most surviving CM-2-era physics codes (the DPF and NPAC
  suites: QCD kernels, Euler flow, seismic, NAS BT/SP/LU, spin Monte
  Carlo, shallow-water climate) are CM Fortran. A translator of the
  subset those codes use, Fortran 77 with the Fortran 90 array features,
  to C* for TMC's own C* 6.0.3 compiler in the guest, would run them on
  the real Paris and microcode, labelled as our code generation.
  Deferred by the project owner; design first (`docs/design-*.md`).
- **[Medium] Front end: overlapped yields, design held** (branch
  `held-overlapped-yields-design`; cm2-qemu `docs/interop/vme-remote.rst`,
  `docs/design-frontend.md` §6.5). A drafted design lets QEMU and cm2-emu
  run at once: cm2 answers a yield at once with the interrupt levels at the
  last completion and catches up while the guest runs on, so what the
  machine raises reaches the guest one delivery point later (worst case 2.2
  ms instead of 1.2 ms); a yield carrying PAUSE stays exact, a recording
  header byte names the mode, and `-Y` restores exact yields. Overlap hides
  only the smaller of the two sides' costs, and beside the idle display
  cm2's cost per quantum is 3 to 9 times QEMU's (estimates: 10 to 38% of
  host time saved at 16 ns per guest instruction, 3 to 13% at 64 ns). Held
  by the project owner until the idle-scan work shows how much idle cost is
  left; once built, the default is overlapped, with `-Y` for exact. Then
  re-estimate, check TMC's software (diagnostics, *Lisp) against the extra
  delay, and land the design first.
- **[Low] Front end: NESL 3.1 on the image's CM-2** (`/home/examples/nesl`
  as `cm2-mkimage` installs it; `docs/design-frontend.md` §6.9). On the
  image, in a batch run, CVL's CM-2 version builds with
  `make TOPCC='cc -O -DCM2'` in `cvl/cm2`; `vcode/` builds `vinterp`
  against it and `-lparis` only with `const` and `__const` defined empty
  (the shipped `y.tab.c` and `main.c` use them, SunOS's `cc` does not
  know them). `vinterp -c -m N nesltest.vcode` attaches the machine and
  prints its primitive tests, but stops "out of vector memory" at
  `-m 100000` and 500,000 and "out of memory" after `float sort` at
  4,000,000 (13 host minutes); which `-m` fits an 8K machine is not
  known. The front end, loaded in `lisp-paris` from its shipped compiled
  files, stops on `ignore-errors`, which Lucid's bands do not define;
  with a macro standing in for it NESL starts, but every expression run
  with a configuration naming the CM-2 `vinterp` ends "Error while
  running VCODE" (not looked into: the configuration's
  `foreground-cm2` script, its `tail +2`, the memory size). Ship it as a
  built package once a trivial program runs on the machine.
- **[Medium] Front end: the guest network's remaining parts**
  (`tools/frontend/cm2-launcher`,
  `tests/frontend-tools/test-launcher-network.rb`, `test-launcher-x11.rb`,
  `README.md`; `docs/design-frontend.md` §6.14, §11.4, decision M23).
  `cm2-launcher run -N`, the generated network files and scenarios
  `network` and `x11` are built; the scenarios run on an imported copy of
  the research disk, to which they give the network files themselves.
  Left: (1) `-N` on `cm2-launcher restore`, with `-O` and `-N` refused
  there too, and scenario `network`'s leg that restores with `-N` a paired
  snapshot taken without it, which come with `cm2-launcher restore` (the
  snapshots item above); (2) the two scenarios on the image `cm2-mkimage`
  builds, whose setup step 9 configures the network.
- **[Medium] Front panel: the manual checks of the lit picture**
  (`tools/panel/web/scene.js`; `docs/design-panel.md` §§6.11, 11.7,
  16.2). The page of §6.11 is built and its automatic tests pass. The
  project owner viewed the 65,536-processor machine on `panel-feed -r`'s
  duty ramp in a browser on the primary host and approved the picture at
  the camera's start response constants, and the black lacquer panels,
  the windows' black tint and the glow of the lights alone at the
  constants in the tree, so they stay. The owner approved screenshots
  of the cabinet's details drawn from the CM-1's photographs and the
  CM-2's (research survey §60) and of the satin windows. The Status
  panel's lamps (reading L6), lit from the configuration and from the
  sequencers that run, wait for the owner's look close to the front
  channel in a run that boots a machine. The other manual
  checks of §11.7 remain: the import map in each of Chrome, Safari and
  Firefox, the camera walk, the check without WebGL 2, and the frame rate
  and memory, whose numbers go into host-measurements.md.
- **[Medium] Front panel: build `docs/design-panel-page.md`**
  (`src/array/`, `src/sprint/`, `src/fpu/`, `src/seq/`, `src/load/`,
  `src/core/`, `src/panel/`, `tools/cm2-emu/`, `tools/frontend/`,
  `tools/panel/`; `docs/design-panel.md` §§5.4, 5.5; design D37). Goal:
  a page whose 3D view fills the window under a top bar, a strip of
  cards and a drawer, with the effective clock as its large number, the
  run statistics as a catalogue and samples, and each sequencer's
  microcode glimpse and macroinstructions named from the user's symbol
  file (`-y`). Its messages are the channel's version 2, which the
  framebuffer's tiles extend as version 3. The channel's version 2, the
  page, the FIFO counters, the glimpse with `-y` and the
  macroinstruction feed are built; two steps remain, in order: MFLOPS,
  and the activity histogram last, dropped if it misses its budget. The
  steps, with sections and tests, are in
  [docs/todo-panel-page.md](docs/todo-panel-page.md).
- **[Low] Front panel: no behavioural tests of `scene.js`**
  (`tools/panel/web/scene.js`, `tools/panel/test-panel.rb`;
  `docs/design-panel.md` §11.5). Only `orbit.js` runs under test, in
  JavaScriptCore's shell. The material validation (clear coat,
  base specular, transmittance and its bound), the tinted sheet's blend
  and depth settings, the glow source pass's order of draws and its
  restoration of the renderer's, scene's and camera's settings when a
  draw throws, and the glow's targets resized after the glow is turned
  back on are run by no test, nor are the prism builder's winding and
  normals, the label's canvas and its condensing of a wide line, the
  instancing of a repeated part, the `dots` pattern's texels and the
  single material of a box of one material, and the parts' field
  checks other than `profileProblem()` and the bounds of `shapes.js`
  (`checkLabelFields()`, the patterns' fields, the scene's budget,
  `statusLamps()`), nor which Status lamps `writeRadiance()` lights
  for a frame's running mask;
  the static checks read
  only the source's text. A
  JavaScriptCore harness that loads `scene.js` against a stubbed
  three.js, which records the calls and settings, could cover them.
- **[Low] Bench: no `panel-frame` workload** (`tools/cm2-bench.c`;
  `docs/design-panel.md` §12.4). The design's benchmark of
  `cm2_inspect_lights()` and the frame's encoding at 512 and 4,096
  lights on a quiescent array is not written; `lights-strobe` and
  `fe-idle-blink` with the panel are.
- **[Low] Front panel: `-P` and `-y` on `cm2-launcher restore` and
  `cm2-launcher replay`** (`tools/frontend/cm2-launcher`,
  `tools/frontend/lib/cm2fe/panel.rb`; `docs/design-panel.md` §§6.9, 7.4).
  Only `cm2-launcher run` takes `-P` and `-y`, since the launcher has
  neither command yet. When they land, each starts the viewer through
  `Panel::Viewer` as `cm2-launcher run` does and passes `-y` through
  `Panel.symbols_path()`, `cm2-launcher restore` with the default of §7.4;
  `cm2-launcher replay` also gives the viewer its own standard error,
  watches the pipe without a control channel, sends `cm2-emu replay`
  SIGTERM at a failed report, and prints the viewer's messages without ";
  see panel.log", which `panel.rb` writes into every message. A viewer in
  its own process group whose standard error is the terminal is stopped by
  SIGTTOU when the terminal has `tostop` set, so `cm2-launcher replay` must not
  leave it stopped: put it in the launcher's group, or give its output a
  pipe the launcher copies.

- **[Low] Front end: `cm2-emu replay` has no `-v`**
  (`tools/cm2-emu/replay.c`, `src/frontend/replay.c`;
  `docs/design-frontend.md` §7.1). The design's `-v` prints each record
  as it is replayed and the digest of the starting snapshot the header
  names, and the launcher passes it on from `cm2-launcher replay -v`; the
  command refuses the flag as unknown. It needs an observer of each record in
  `fe_replay()`, which the front panel's observer hook
  (`docs/design-panel.md` §7.3) may share.
- **[Low] State schema generator: port the reader and emitter to Ruby**
  (`tools/gen/state-gen.c`, `state_schema.c`, `state_emit.c`,
  `declared.c`; `docs/design-state-schema.md` §6.1). The generator is
  about 7,100 lines of C, most of it building C text, which Ruby does in
  far less code, and CLAUDE.md makes a program that parses data Ruby.
  The Datalog rules and awklog stay as they are. The port is checked by
  construction: `make check` regenerates every generated file and
  compares it with the committed copy, so the Ruby generator is done
  when its output is byte-identical. Keep `core/schema.h`'s descriptor
  types and the declared-name check (`declared.c`) working, and record
  the change in design.md's generated-C paragraph and
  design-state-schema §6.1.
- **[Low] Front end: name the stream's route felink** (identifier
  `FE_ROUTE_FULL_SYSTEM` in `src/frontend/frontend.h`, `funnel.c`,
  `src/felink/session.c` and `tests/fuzz/fuzz_recording.c`; comments
  in `src/frontend/frontend.h`, `port.h`, `funnel.c`,
  `src/felink/session.c`, `src/core/machine_impl.h` and
  `tests/fuzz/make-frontend-corpus.rb`; tests `test_frontend_funnel.c`,
  `test_frontend_replay.c`, `test_felink_session.c` and
  `test_felink_machine.c`; docs `design.md` §10, `design-frontend.md`
  §§5.1, 5.3, `design-snapshot.md` §§5.2, 5.4 and the routes line of
  its layout text, `design-panel.md`, `plan.md`, `evidence-map.md` and
  `claims-review.md`). The route a stream comes through is felink,
  whichever program speaks it, QEMU or a native peer; "full-system
  front end" stays the name of QEMU and the launcher. Rename the route
  to `FE_ROUTE_FELINK` and `felink` in recordings' and snapshots'
  documentation, keeping its number 1; the layout text's routes line
  changes, so re-pin `test_snapshot_layout` with it. Research records
  keep their words.
- **[Low] Research tools: move the FEBI round trip to felink**
  (`research/qemu/febi-responder.rb`, `test-febi-responder.rb`,
  `febi-echo.c`, `febi-compare.rb`, `run-febi-test.sh`,
  `run-600mp.sh -f` and `-r`; `docs/research-methods.md` §6). The tools
  speak the socket channel of commit a69cf87 of the archived patch-set
  repository, cm2-qemu-patches, which the cm2-qemu fork has not had since
  commit dc0b458 of that repository: its vme-remote forwards the FEBI window
  over the vme-remote protocol. `cm2-launcher run` connects that vme-remote to
  `cm2-emu serve`, and `tests/frontend-tools/test-launcher-e2e.rb` boots
  the round-trip disk through it, but no dated record repeats research
  survey §10's measurements there: the access count and order, the
  stamps, and the host time per round trip. Repeat them through
  `cm2-launcher run`, then retire these tools, or move them to felink if a
  research use remains.
- **[Low] Historical material: offer the merged CMSS 6.1 tape 1 image
  to Bitsavers** (`historical/archive/cmss61-zip/recovered/`; research
  survey §42). Merging tape 1's three readings in ARC61 restores two
  records that `cmss61tape1.tap` lacks (the rest of
  `sys/sun4-4.1/conf.c`, one `bin.sun4/cmfind` record) and marks the 16
  that no reading holds. The user sends it. The cover letter is
  `email-draft.txt` there, beside the `README.txt` it attaches. The
  image and the provenance lists are rebuilt by
  `historical/scripts/tape-recovery-2026-10-25/run.sh ARC61 WORKDIR`
  and gzipped for sending.
- **[Medium] cm2-qemu: change 9, the clock's migration**
  (`docs/design-frontend.md` §15, test `rtc-migrate` in §11.5;
  `docs/design-snapshot.md` §6.5). QEMU's `vmstate_m48t59` omits the
  offset of a time the guest wrote and the time the guest stopped the
  clock (QEMU 11.1.2 `hw/rtc/m48t59.c:525-535`), so a guest that set its
  clock reads another time after a paired snapshot's restore. Add the
  subsection and its qtest to the cm2-qemu fork (branch `master`), committed
  in that repository only, before paired snapshots are built.
- **[Low] Array: bundles no part takes part in cost a little more
  with the one pass for bundles that latch** (`src/array/decode.c`
  `array_decode_bundle()`, `decode_cycle()`, `src/array/array.c`
  `step_chips_alone()`; `docs/host-measurements.md` §29). Under the
  default set host measurements §29 found `array-context` 0.3 to 3.5%
  slower with that one pass than without it in every one of five
  rounds (1 to 9 ns at 8,192 processors, 4 to 40 ns at 65,536) and
  `array-nop` 0.1 to 8.7% slower (up to 35 ns at 65,536); `array-lls`
  lies on both sides. The decode's test of chips that declare the cube
  pins is not the cause, the cube table's index in `decode_cycle()`
  was not measured, and `array-nop`'s profiles hold too few samples to
  resolve it. Find the cause (code placement, as in host measurements
  §28.1, or the decode at issue) on a quieter host, and fix it if it
  is not noise.
- **[Medium] Array: a part's decode still sees every cycle field**
  (`src/array/decode.c` `decode_parts()`, `src/array/bundle_fields.c`,
  `src/array/testprog.c`; `docs/design-array.md` §5.1, §5.2, §11.2). The
  design hands each part's decode a copy of the group's cycle fields in
  which every member `bundle_fields.c` does not list for the part is
  zero, so a part cannot depend on a field the list does not give it.
  The modeled parts read only fields the table lists for them (the
  matrix board ENC-FLD-B, the router CM-OP and INSTR, the cube wires
  none), but nothing enforces that. Not built: the
  rows' member offsets and sizes (compile-checked with `offsetof` and
  `sizeof`), the copy that zeroes the unlisted members,
  the unit test that holds every member to being copied or zeroed, and
  the §11.2 case of a test part in the direct path's slot that sees
  INSTR as zero.
  The existing test parts in the matrix-board slot read `cm_op`, which
  no row lists for it, so the change also adds that slot as a reader of
  `cm_op` or moves the test parts to the opcode's owner. This is step 5
  of `docs/todo-array-cost.md`; with the decode memo (step 6) the copy
  runs on misses only. The
  test-program parser still takes field widths from
  `bundle_fields.c`, which `test_bundle_members` holds equal to
  `cm2_bundle_members[]`, rather than from the members themselves.
- **[Medium] Array and microword: the recorder table is kept by hand**
  (`src/array/bundle_fields.c` `bundle_recorders[]`, `src/array/array_tables.h`,
  `src/array/array.c` `record_mask_inferences()` and canonical validation;
  `tools/gen/microword-gen.c`). The recorder members' metadata, their get
  and set switches, the canonical check of the three masks and the
  zero-mask shortcut each enumerate the recorders, so adding one means
  editing every list. Have microword-gen emit into `bundle_gen.h` an
  index enum of the recorder members with generated get, set, any-set
  and in-range functions and a table of names and bit counts, derive
  which recorders name inferences in the array (every recorder but the
  one `array_provenance_rows[]` describes), and remove the hand-written
  table and switches. About 300 lines over a dozen files; coordinate with
  the sequencer and timing slices, which also use the generated header.
- **[Medium] Microword: formation costs three times its stand-in**
  (`src/seq/microword_form.c`, `src/seq/microword_form_gen.c`;
  `docs/design-microword.md` §12). Measured on the primary host (Apple
  M4 Max, macOS 27.0.1, Apple clang 21.0.0 clang-2100.3.34.2,
  `-std=c17 -O2`, linked against `build/default/libcm2.a`) under a load
  average of 47-114, with a scratch program forming one section per word
  from 65,536 xorshift words (seed 20261022) and canonical views, 200
  passes: 15.3-20.4 ns a section, against 5.2-6.6 ns for the
  host-measurements §4 stand-in run at the same time, close to the 20 ns
  budget. The six hooks live in another file than `microword_form()`, so
  each is a call; with the two files in one translation unit formation
  takes 7.5-9.8 ns. Decide in the design how the hooks reach the
  formation inline. The options: the generator emits `static` hook
  prototypes in `microword_form_gen.c` and includes the hand-written
  hooks, renamed so that the `src/*/*.c` rule does not compile them alone
  (for example `src/seq/microword_form_hooks.h`), so that
  `-Wundefined-internal` and `-Wunused-function` enforce invariant I6 by
  construction (preferred); hooks as `static inline`
  functions in a hand-written header; or link-time optimization for
  `src/seq/`. Decide once the `cm2-bench` microword workloads exist, from
  numbers on an idle host.
- **[Medium] cm2-qemu: vme-remote for upstream** (cm2-qemu commit 7:
  `hw/vme/vme-remote.c`, its Kconfig and meson entries, `build.sh`, the test
  server and tests; `docs/design-frontend.md` §§6.4, 7.4, 11.5, 15; cm2-qemu
  `docs/interop/vme-remote.rst`). Committed in cm2-qemu only, never pushed,
  on top of commit 4553d69 of cm2-qemu-patches, which sends `instruction_ns` and caps BYE. (1) A
  `chardev` property in place of `fd`: realize refuses a character device
  that is not a socket or is not connected; the frontend registers an event
  handler and no read handler, and the handler ends the exchange at the
  first `CHR_EVENT_CLOSED`, so a reconnecting or listening character device
  carries no second exchange, and calls nothing of the character device,
  since QEMU sends the event with the character device's write lock held and
  `qemu_chr_fe_disconnect()` from the handler would deadlock; the send
  function uses `qemu_chr_fe_write_all()` and `qemu_chr_fe_read_all()`; and
  BYE is one `qemu_chr_fe_write()`, which drops the non-blocking toggle and
  the `MSG_DONTWAIT` note. (2) A reference to the character device, taken at
  realize, so BYE goes out after `qemu_cleanup()`. (3) Realize admits the
  qtest accelerator, with `instruction_ns` 0, and the yield timer sets
  PAUSABLE only on the CPU's own thread, never from qtest's `clock_step` on
  the main thread. (4) The framing of cm2-qemu's
  `docs/interop/vme-remote.rst`, which `cm2-emu` speaks (magic `VMER`, the
  296-byte HELLO_REPLY with `field` at offset 21, refusals of status 1 or 2,
  the time range below 2^62), with RESUME as bit 3 of HELLO's flags; a
  status-1 refusal of any major, read only up to `field`, whose realize
  error reports the server's major and minor; realize's refusal of a `base`
  that is not a multiple of 4; the realize error naming a refused field; no
  BYE when its clock would be 2^62 or later; and a PAUSE that withholds
  yields alone, so that a bus reset during it ends it and sends its RESET at
  once (`reset_withheld` goes; tests `remote-pause` and
  `remote-pause-reset`). (5) The version string `QEMU` and
  `QEMU_FULL_VERSION`, cut at 48 bytes with `?` for a byte outside printable
  ASCII; drop `CM2_QEMU_REVISION`, and have `build.sh` configure
  `--with-pkgversion="cm2-qemu REVISION"`. (6) Add
  `docs/interop/vme-remote.rst`, the protocol's specification, to
  `docs/interop/index.rst`; the device page
  `docs/system/devices/vme-remote.rst`; `tests/qtest/vme-remote-test.c`,
  whose server runs on a thread of the test; and a `MAINTAINERS` entry
  naming Stanislav Sedov; install the specification, so that a reader sees
  the protocol the installation speaks, as `share/cm2-qemu/vme-remote.rst`.
  (7) Update tests `remote-refusal`, `remote-hello-rules`,
  `remote-hello-version`, `remote-eof` and `remote-bye`, and run
  `scripts/checkpatch.pl`, `make check` and the documentation build. (8) The
  README names the vme-remote protocol and `docs/interop/vme-remote.rst`,
  not felink 1.1. The RFC itself waits for changes 5 and 6 to merge
  (`docs/design-frontend.md` §15).
- **[Low] cm2-qemu: two reply rules for the next round** (cm2-qemu commit 7,
  `vme_remote_take_hello_reply()` and the REPLY check, test
  `remote-hello-rules`; cm2-qemu `docs/interop/vme-remote.rst`
  *HELLO_REPLY*, *Flags*, *Pausing*). (1) `vme_remote_take_hello_reply()`
  returns before its version checks on a refusal, so it accepts a status-2
  refusal whose minor is above HELLO's, and a status-1 refusal that reports
  major 1; both break the HELLO_REPLY table and are invalid replies. Check
  them on every status, with a case of each in `remote-hello-rules`. (2) A
  REPLY to a PAUSABLE YIELD may carry PAUSE and DISCONNECT together, which
  ask for opposite things: QEMU ends the exchange and never pauses. Forbid
  the pair as a field rule of REPLY in `docs/interop/vme-remote.rst` in
  cm2-qemu, have `cm2-emu`'s codec refuse it (the funnel never builds it),
  and have QEMU reject it with DETACH reason 1.
- **[Low] QEMU: send the two standalone icount fixes upstream** (QEMU
  `accel/tcg/icount-common.c` `icount_configure`; `system/cpu-timers.c`
  `timer/icount`; `docs/design-frontend.md` §§6.4, 15, 17.1, decisions
  M18, M19). cm2-qemu's branches `upstream/icount-shift-auto-checks` and
  `upstream/icount-validate-migration` hold two independent fixes, each
  one commit on QEMU's `master` with a functional test, outside the nine
  numbered commits: `icount: refuse shift=auto with sleep=off or align=on`
  (`icount_configure` tested the globals before setting them from the
  option), and `icount: validate the icount state loaded from a
  migration stream` (a post-load hook on `timer/icount` refuses a shift
  outside 0 to `MAX_ICOUNT_SHIFT`, a negative count, a count whose
  shifted value overflows, and a bias whose sum with it overflows). They
  remain to be signed off and sent to qemu-devel by the user. The bus and
  vme-remote keep their own arithmetic in range whatever the clock reads
  (design-frontend §§6.1, 6.4).
- **[Low] Tests: the cold-boot replay stands in for the driver's resets
  with one CSR write** (`tests/test_coldboot_replay.c`
  `restart_writes()`; research survey §47, finding 9; manual §16.2).
  Each restart issues the driver's reset (`CM_RESET`) twice, before and
  after the sequencer's set-up. On an exclusive attach that runs
  `cmreset`, which disables and resets the board, sets up the CSR,
  clears the latched conditions and reads Nexus R0 (`sys/cm.c`). The
  replay writes the CSR set-up word once.
  Replaying the driver's register traffic, read from `sys/cm.c`, would
  put the FEBI's own reset on cold boot's path.
- **[Low] Tests: the cold-boot replay compares fast-path sets at its
  polling checks, not at the instant a wait begins**
  (`tests/test_coldboot_replay.c` `core_waiting()`, `outcomes_equal()`;
  research survey §47). Each accepted wait folds the microcycles and
  modeled time at the check into the comparison, so an extra microcycle
  in one set that lasts as long as an idle-loop cycle and falls within
  one polling window stays invisible. An inspection read giving the time
  and microcycle of a core's last time-sharing load would make the
  comparison exact; the slot observer (`machine_observe_slots`) is the
  other route, with care for run-ahead's batches.
- **[Low] Bench: the microword workloads are not built** (`tools/cm2-bench.c`;
  `docs/design-microword.md` §12). `microword-decode` and
  `microword-form` exist only as a scratch program; add them to
  `cm2-bench` with host, compiler, flags, workload and the
  host-measurements §4 baseline in their header.
- **[Low] Bench: the sequencer workloads lack three of their streams**
  (`tools/cm2-bench.c` `seq_stream_names[]`, `run_seq_runahead_depth()`,
  `run_fe_idle_blink()`; `docs/design-sequencer.md` §12). Cold boot's
  macroinstruction stream needs the front end's cold boot (Stage 5);
  until then `seq-step` and `seq-slot` run a CLEAR-CM-MEMORY stream in
  its place, and `fe-idle-blink` measures the dispatch wait after
  `cm2-emu boot` rather than the blinking display after cold boot.
  `seq-runahead-depth` runs the integer streams, since floating-point
  workloads need the FPU model, and `seq-slot` has no random stream,
  which needs a machine running random words rather than a booted
  image. The rows do not name these substitutions. Add the cold-boot stream and the
  blinking display with Stage 5, and floating-point streams under cold
  boot's masks with the FPU.
- **[Medium] Bench: seq-step replays against the memories as they end**
  (`tools/cm2-bench.c` `record_core_slot()`, `replay_inputs()`;
  `docs/design-sequencer.md` §12). A recorded input keeps the core's
  registers, the slot environment and the samples, but the replay
  reads the FIFOs and the scratch RAM as they stand after the
  recording, and `seq_compute()` reads both. A stream whose FIFO
  contents change while it is recorded, the copy loop above all, can
  replay a different path from the one recorded. Record the FIFO
  heads and counts each input reads (or replay each stream against a
  snapshot of its memories per input), keep the observer's delta, and
  check the replay against it outside the timed region.
- **[Low] Bench: seq-runahead-depth reports drains per hundred slots,
  not the share of slots that drain** (`tools/cm2-bench.c`
  `measure_slot_runs()`; `docs/design-sequencer.md` §12). A slot can
  drain twice, in its sampling and in its commit, so the drains
  counter over the slots overstates the share the design asks for.
  Count the slots whose drains counter changed, through the slot
  observer, and keep the drain events for bundles per drain.
- **[Low] Bench: seq-runahead-depth leaves out of its time the bundles
  a host turn executes** (`tools/cm2-bench.c` `seq_timed_run()`,
  `measure_slot_runs()`; `docs/design-sequencer.md` §12). The timed
  region is the machine's run alone; the host's turn between runs is
  not timed, but its accesses can drain the queue (the recorder drains
  before each entry, and a gang records at every answered pop), and the
  bundles they execute then cost nothing in ns/slot. With run-ahead,
  ns/slot therefore moves with where the drains fall rather than with
  the work done: a gang's copy loop that drains in the turn reported
  about 460 ns/slot, against about 570 for a build whose drains fell in
  the run, while a fixed amount of modeled work took the same host time
  end to end. Time the host turn too, or count the array's share apart,
  so that run-ahead and lockstep compare on the same work.
- **[Low] Boot: the one-at-a-time R0 values are not the loader's**
  (`src/core/boot.c` `route_alone()`). To write register 2 to core x
  alone, the native loader disables every other write port with host
  field 0 and leaves host 0's read port at 0 without the direct bit:
  write fields 0x920, 0x904, 0x824 and 0x124 for x = 0 to 3. The 1991
  loader (ARC611 `etc.sun4/coldboot-paris`,
  `_CMI_do_for_each_ucc_writing` and `_CMI_set_nexus_ucc_ports`, static
  analysis) parks the others at the unused host 1 with the disable bit
  (0xB68, 0xB45, 0xA2D and 0x16D on 65,536/4), points host 0's read port
  at x with the direct bit, and moves host 1's read port to the highest
  other member. No result differs while these hold: the disable bit
  makes a parked port's host field irrelevant to the route; host 1's
  read port matters only to a FEBI unit 1, which the machine does not
  build; the boot reads nothing while the values stand; and a strict
  boot stops before it writes register 2. The difference becomes
  visible once the machine builds further FEBI units (Stage 7a); match
  the loader's values then, after the research record and the design
  revision land.
- **[Low] Boot: the strict stop is tested only with the recovered images**
  (`src/core/boot.c` `finish_stopped()`; `tests/test_seq_recovered.c`
  `test_boot_strict`; `docs/design-sequencer.md` §7.4). A strict machine
  refuses an unknown image before its first write, so the stop at the
  reset pulse needs a known image, and the default suite, which has
  none, never reaches it. Give the suite a way to boot a strict machine
  past the identity check, for example a known-contents entry that only
  tests register, and check the stop record and the zeroed identity.
- **[Low] FEBI register offsets are defined in five places**
  (`src/febi/febi.h`, `src/core/boot.c`, `tools/cm2-bench.c`,
  `tests/support/machine_drive.h`, `tests/test_seq_recovered.c`). The
  front-end include rule keeps `febi/febi.h`, which pulls in the port's
  accessors, out of the loader and the tools, so each names the offsets
  and UCSR0 words it writes. Move the offsets and the loader's UCSR0
  words into a header of constants only, which the rule allows, and
  include it everywhere.
- **[Low] historical: provenance notes for derived files that lack them**
  (`historical/README.md`, "The rule"). Each derived file or directory
  names its inputs by path and SHA-256 and the tool that made it; much of
  `notes/`, `lucid-asm/` and `qemu/` has no such note. Add one beside
  each file or directory that lacks it.
- **[Low] Manual: language-level sources** (`docs/cm2-manual.md` Part IV).
  Read the Paris Reference Manual and the C* and CM Fortran guides listed
  under "Leads to read" and fold their sourced facts into chapters 19-20.
- **[Low] Book: the open-questions chapter leaves out the manual's
  questions 27 and 29** (`docs/book/chapters/open-questions.html`;
  `docs/cm2-manual.md` §22 questions 27 and 29). The front-panel lights
  question needs explanations of the lights that the book does not have
  yet, and the configuration-file question needs the file's keys and the
  Lisp software that reads them (manual §16.6), which the driver chapter
  touches only for the attach programs, so the chapter leaves both to
  the manual. Write each section once the book explains its subject.
- **[Low] Array: test programs cannot name every bundle field**
  (`src/array/program_syntax.c`; `docs/design-array.md` §5.8, §5.9). The
  format has no names for ENC codes the array does not act on, so a
  trace lists them in a comment and does not replay them. Add names or a
  raw form for them.
- **[Low] SPRINT: the saved form has a way around the part hooks**
  (`src/sprint/sprint.h` `sprint_save()`, `sprint_restore()`). The part
  interface's `encode` and `restore` hooks carry SPRINT's state in a
  machine snapshot, but `sprint_save()` and `sprint_restore()` stay
  public, and `tests/test_sprint_state.c` and `fuzz_sprint` call them
  directly. Make them internal to `sprint.c`, reachable only through the
  hooks and `sprint_create_initialized()`, with the tests and
  `fuzz_sprint` going through the hooks.
- **[Low] Front end: write the firmware-level tests** (`tests/frontend-fw/`;
  `docs/design-frontend.md` §11.3). `make check-frontend-fw` runs the
  tests that `tests/frontend-fw/test-*.rb` holds, and none is written yet:
  `fw-read`, `fw-stall`, `fw-timeout`, `fw-febi-timeout`, `fw-async`,
  `fw-iack`, `fw-disconnect`, `fw-detach`, `fw-interrupt` and `fw-replay`.

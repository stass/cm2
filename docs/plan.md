# cm2 plan

The staged roadmap for building cm2. The architecture it builds is
[design.md](design.md); the machine it models is described in
[cm2-manual.md](cm2-manual.md). Each stage lists what it delivers, the
design documents it needs first, its exit criteria, and any decision gate
that can change the plan. Sizes are relative (S, M, L, XL), not calendar
estimates.

## Target machines

Configurations are brought up in this order (design §1.3, §9.4):

1. **CM-2, 7 MHz, one sequencer, 8K processors, no FPU.** The smallest CM-2
   section, with the primary microcode layout and no Weitek part to model,
   though cold boot's FPU probe still reads the float bus, and an answer of
   "WTL3132" would make it issue the WTL3132 set-up (manual §16.4).
   Its memory is 65,536 bits per processor, the placeholder of design §9.4
   until the research settles it. Cold boot has a path for finding no FPU,
   though what a node without one returns to its probe, and so which answer
   the probe gives, is unknown (manual §6.3, §16.4). Its nodes have SPRINT
   chips all the same, which cold boot also uses for the router's indirect
   addressing: every node has one, with or without an FPU [CMIS pp. 7, 9],
   and `coldboot-paris` issues its SPRINT macroinstructions on every
   machine (manual §16.4). No source says which SPRINT version such a
   machine had; `version-1`, three transposers, is the placeholder of
   design §9.4. It does not decide G2b: cold boot's revision probe tells
   the two versions apart and records either (manual §6.2, §16.4).
2. The same machine with **WTL3132** FPUs (primary layout; data sheet
   available).
3. **Larger machines,** 16K to 64K processors with ganged sequencers
   and one FEBI unit (Stage 7a), brought up once the first machine runs
   (gate G2b), in parallel with the second. `cmverify` on the 64K
   machine waits for Stage 6's `cmverify` on the 8K machines. Several
   FEBI units, and with them independent partitions, come after the 64K
   machine of one unit.

The breadth items of Stage 9 follow these machines. WTL3164 FPUs are
among them. They are needed for fast double precision
and for slicewise CM Fortran, which targets machines with a 64-bit
accelerator (manual §20), and they are the only configuration that runs the
alternate microcode layout (manual §15.2). Their model rests on
substitutes for Weitek's data sheet, which contradicts several of its
readings (research survey §57), so it is the least certain until its
revision (`TODO.md`).

## Shape of the plan

```text
 Stage 0  foundation
    |
    +--> [FE] front-end route spike ------------------------+
    |                                                       |
    +--> Stage 1  array core ---------------------------+   |
    |                                                   |   |
    +--> Stage 2  microcode archaeology  [G1]           |   |
              |                                         |   |
              +--> Stage 3  sequencer and FEBI <--------+   |
                        |                                   |
                        +--> Stage 4  front end  [G2a] <----+
                        |         |
                        +--> Stage 5  cold-boot hardware  [G2b]
                                  |
                                  +--> Front panel  (S)
                                  |
                                  +--> Stage 6  router, NEWS, FPUs  [G3]
                                  |
                                  +--> Stage 7a  full-size machines
                                  |         |
                                  |         +--> Stage 7b  performance  [G4, G5]
                                  |
                                  +--> Stage 8  timing fidelity
                                  +--> Stage 9  breadth
```

Stages 1 and 2 run in parallel. Stages 4 and 5 can overlap once Stage 3 can
run microcode: until the front end runs `coldboot-paris`, Stage 5 tests
its hardware by issuing the individual macroinstructions cold boot uses as
test fixtures. There is no native cold-boot sequence (design §1.4). A
research track (section "Research track") runs throughout; two of its
items bear on G2b, what a node without an FPU returns to cold boot's
probe and the router internals that cold boot's router operations
exercise (Stage 5), which Stage 5 bounds to the router's boot subset.
Stage 7a's 64K machine of one FEBI unit comes before Stage 7b,
performance (the project owner's decision); the several FEBI units that
Stage 7a builds after it do not gate Stage 7b. One criterion of Stage
7a, `cmverify` on the 64K machine, waits for Stage 6's `cmverify` on the
8K machines.
Gate FR, whether QEMU stays responsive while it waits for cm2
(`design-frontend.md` §12.3), is not a point in this order. Stage 4
measures it first, on the part of cold boot that G2a runs, and Stages 5 to
8 measure it again, each on what it brings up or changes, as their exit
criteria say. A failure changes how the front end waits
(`design-frontend.md` §16.3), not the order of the stages.

Two choices shape this order:

- **Microcode before a native machine.** The surviving microcode, its
  symbol files and the assembler's field documentation make it realistic to
  run the real microcode as the only sequencer
  ([claims-review.md](claims-review.md) §4). No stage reimplements Paris,
  CMIS or microcode routines.
- **The front end as soon as the sequencer runs.** The original
  `coldboot-paris` is both the most authentic driver of the machine and the
  cross-check for cm2's native loader, so it comes right after Stage 3.
  It runs on real SunOS in QEMU, the route gate FE chose over cm2's own
  user-mode layer (design §10.2).

## Stage 0: foundation (S)

**Delivers:** the repository skeleton (`Makefile`, `LICENSE`,
`include/cm2/`, `src/`, `tools/`, `tests/`, `third_party/` with SoftFloat
and TestFloat); `make check` and the sanitizer targets; fuzz builds with
Homebrew LLVM; the ASCII check; the error interface; the platform layer (VM
reservation, threads, timers); the resource budget; SHA-256; the table of
known input files; the configuration parser; a fuzz target per parser; the
fast-path registry.

**Exit criteria:**

- `make check`, `make check-asan` and `make check-ubsan` pass on the primary
  host, and the fuzz targets build and run.
- The configuration parser rejects every malformed case in its tests, and
  its fuzz target runs clean on its corpus under ASan and UBSan.
- `cm2-assets` identifies the known microcode files by hash, reports unknown
  ones after a warning and refuses them under the strict switch, and
  records other inputs by hash.

## Stage 1: array core (M)

**Needs first:** `design-array.md`.

**Delivers:** the array side of the cycle bundle; the scalar reference
engine and the packed engine; truth-table kernels; the latches, flags and
context behavior; the flipper; memory with its check bits, and error
reporting; LOADA, LOADB, STORE, LOADI and NOP, with READ and RUG as far as
the sources define them; the sense outputs with their latencies; the
inference registry; the `chip` configuration key; cm2 test programs
(format, parser, runner); bundle tracing; array workloads in `cm2-bench`.

Test programs and engines use named nanoinstruction fields, and the single
INSTR decoder maps raw bits to them by the layout that the Beta chip
specification gives for every cycle [BETA p. 7; manual §4.3].

**Exit criteria:**

- Exhaustive tests of all 256 truth tables over all 8 input combinations,
  for both engines, with bit n of a table the output for index
  n = 4A + 2B + F [BETA pp. 4-5; manual §4.3].
- Random bundle sequences (at least 10^6 bundles over machine sizes from 32
  to 8,192 processors) give bit-identical state in both engines.
- The manual's worked examples (bit-serial add, context behavior) pass, each
  citing its source.
- The pinned tests of `design-array.md` §11.3 pass in both engines, among
  them the flipper settings of BETA's Table III and of the 1991 table,
  given as control values, ECC across modes, error recording, the
  read-data and global timings the 1991 routines rely on, and sections
  that execute different records in one bundle; the matrix boards' test
  waits for the board's bounded model in Stage 5.
- Every inference the array records is a registry entry with its
  evidence, recorded exactly when `design-array.md` §16.2 says, and strict
  mode stops at each; a configuration without the `chip` key is refused.
- `cm2-bench` reports array throughput for both engines on the primary host.

**Outcome:** met but for the part of the inference criterion that rests
on what Stage 1 has not built. The truth tables are
`tests/test_array_api.c` test_truth_tables, which the harness runs on
both engines; the random sequences, `make check-differential`, which
counts only executed bundles, over shapes whose range
test_shapes_span checks (`tests/test_array_differential.c`); the worked
examples and the pinned tests, the programs of `tests/array/`, which
`tests/tools/cm2-nano.sh` runs on each engine and differentially; the
chip key, `tests/test_config.c`; the numbers, host measurements §6.
Strict mode stops at every inference by construction: the step records
an inference only through `array_record()`, and a sample only through
`cm2_array_sample()`, and each of the two stops the array instead of
recording when the machine is strict. `tests/test_array_inferences.c`
checks it case by case: for each inference the array records, one test
program per disjunct of its condition records it, a near miss that
differs only in what the condition reads does not, and the strict run
stops naming it (`read-data-corrected` stops naming
`chip-select-decode`, which every READ records first on the same chip);
it fails for an inference it neither covers nor defers. `route-check-lanes`
needs a router part, so `tests/test_array_api.c`
test_route_check_lanes_recording covers it instead of a program. The
matrix boards' pinned test, `tests/array/board-coldboot.cm2t`, and the
scenario of `board-status` need the board's bounded model, a Stage 5
part, and run with it. Open:
`cube-chip-parity` and the WDR 29 reading of `io-pin-released`, until
the cube-wire part can be modeled; a part's access above the memory,
the other reader of `memory-address-alias`, until a part with per-node
addresses (SPRINT) exists; and the nine inferences the array records from a
record's provenance and inferred masks, which Stage 3 builds with the
sequencer that marks them.

## Stage 2: microcode archaeology (M)

Runs alongside Stage 1. The method is described in
[research-methods.md](research-methods.md).

**Delivers:**

- Static analysis of `coldboot-paris`, `cmattach`, `cmverify` and the Paris
  libraries with Ghidra, which reads and disassembles the a.out executables
  (research-methods §5); cm2 builds no a.out reader or SPARC disassembler
  for this. All of them keep their symbol tables; `cmattach` and `cmverify`
  also carry stabs debugging information for some of their functions
  (research survey §7). Findings are written up in our own words;
  decompiled code stays in `historical/` (design §2.3).
- The microword bit layout and the INSTR layout of each CM opcode, from the
  assembler's field definitions (`rev-4-uwdefs-ram`, `beta-instr`), the
  image itself, and host code that builds or inspects microwords.
- `design-microword.md`, the field table, the decoder and bundle generators,
  and a locally generated `cm2-dis` listing of `paris-ucode.cs` annotated
  with `.mis` names (kept in `historical/`).

**Gate G1: is the microword layout recovered?** The criteria below are
checked on both control-store layouts of `paris-ucode.cs`. Each is evaluated
over the words reachable from address 0, the trap vectors and the `.mis`
entry points, and over every mapped word, and passes only if it holds over
both. Control runs apply the same field table to wrong layouts: images
whose microwords are bit-permuted (rotations, bit reversal, reversed word
order, swapped halfwords). Together the criteria must fail every wrong
layout, and the report shows what each criterion and measure rules out on
its own (`research/ucdecode.rb check` and `controls`, research-methods §4):

- the literal-overlay selector (LIT-VERT) decodes to 0-6 in every word;
- no reserved field code, documented reserved bit or broken field
  constraint appears;
- every branch target, under the decoded sequencer instruction and
  next-address fields, and every fall-through lands on an address the
  layout maps. Three measures are reported against the control runs: the
  share of mapped words that are reachable, the share of branch words whose
  LIT-VERT does not select the next-address overlay, and the share of
  branch targets that leave their routine without landing on a routine
  entry;
- the cycle-length field agrees with the assembler's rule for each opcode
  (`compute-length-of-cycle`) more often than chance and more often than
  the same code map read at any other bit position, both over all words and
  over the words for which the rule gives other than its most common
  length. The agreement is reported against those two controls; strict
  agreement is not required, because microcode sources set some cycle
  lengths explicitly;
- the dispatch routine at address 0 decodes to a branch through the dispatch
  register on input-FIFO bits 31:20 (manual §8.5, §12.1); each entry of the
  dispatch table jumps to its routine's first address, or traps where the
  routine is absent from the layout; and the table's jumps are one
  microword template that differs only in the next-address field and the
  parity bit.

**Outcome:** met (research survey §13). Every criterion passes on both
layouts of the CMOST 6.1.04 image and of the CMSS 6.1 tape 2 build. The
cycle-length agreement is 96.9% in the primary layout and 97.4% in the
alternate, against 76.1% and 76.0% by chance and at most 87.3% at any other
bit position; on the words with a non-default length it is 90.4% and 92.3%,
against 76.6% and 79.0% by chance and at most 62.5% elsewhere. The true
layout has 99.3% and 99.1% of its mapped words reachable, 0.9% and 1.8% of
its branch words outside the next-address overlay and 3.8% of its targets
outside their routine. In the 6.1.04 image no wrong layout comes closer
than 51.4%, 79.5% and 50.7%; in the tape 2 build the alternate layout
rotated left by one bit has 50.4% of its targets outside their routine.
The cause of the remaining 3% of cycle-length differences is open research
(`TODO.md`) and does not block Stage 3.

Stage 3 cannot start without G1; Stage 1 can.

## Stage 3: sequencer and FEBI (L)

**Needs first:** `design-sequencer.md`, `design-febi.md`, and
`design-timing.md` for the basic cost model and its versioning (design
§11.3).

**Delivers:** the microword interpreter with every field; the 65,536-word
control store with its predecoded copy, content hash and known-contents
table; the input and output FIFOs; MADDR's twenty lines and bounds
checking; traps and error conditions; modeled stops; the basic cost model
(the slot function with the cycle-length field, NEW PAGE and refresh, the
period advance, the access cut); run-ahead and idle skipping; the FEBI
register block, with its EEPROM passed at construction and named in the
machine's identity; the Nexus for one front end and one sequencer, through
which cold boot finds the sequencers before it downloads (manual §16.4);
the native API, with the one machine stop record of design D26; the
machine trace, whose slot lines the run-ahead pair compares
(`design-sequencer.md` §9, §11.4); `cm2-emu boot`, the native loader.

**Scope.** The stage builds FEBI unit 0 on Nexus host port 0 and sequencer
0. Until Stage 7a delivers `design-partitions.md`, a configuration with more
than one sequencer or more than one FEBI unit is refused when the machine
is created (the project owner's decision); the design documents describe
the target, and the refusal is this schedule's. The engine pairs and the
fuzz target cover gangs of two and four cores on the sequencer's rig,
which builds the array, the cost model and the sequencer without the FEBI
and derives each route with the Nexus model's `nexus_route_derive()`
from an R0 value the test names (`design-sequencer.md` §11.4); Stage 7a
runs the same pairs on machines.
The Nexus diagnostics stay named stops, and a cold boot that succeeds
does not change them.

The stage also builds what the four designs ask of code that exists
(`design-sequencer.md` §8; `design-timing.md` §7.3):

- in the array: the twenty MADDR lines decoded through the board wiring
  table, SPRINT's per-node addresses on the same table, and the end of the
  refusal of 262,144 bits per processor (`CM2_UNMAPPED_MEMORY_BITS` in
  `include/cm2/config.h`, `src/core/config.c`, `cm2_array_create()` and
  the test-program machine line); `idle` in `cm2_array_issued_t`;
  `cm2_array_repeat()` over periods of up to 32 bundles;
  `cm2_array_record_inference()` and the replay of an entry written after
  a stop; the bundle's `clocked` mask with each section's count of clocked
  bundles; and the record's inference masks, the nine inferences of
  `provenance` and `inferred` and the bits of `seq_marks`
  (`design-array.md` §5.2, §5.8, §5.9, §6.15, §7.1);
- in the field table and the generator: `seq_marks`, `new_page` in place
  of the page mode, the read-set attributes with `microword_reads()`,
  which `research/ucdecode.rb` accepts too, each formation hook's
  generated input structure, its only argument, and the check that every
  gating field of a `view=` list is one of its member's `formed=` fields
  (`design-microword.md` §5.2, §6.1, §6.5, §7.2);
- `cm2-assets -K`, which computes the known-contents digests from the
  user's image (`design-sequencer.md` §6.11);
- the inference registry's entries of `design-sequencer.md` §16.2 and
  `design-febi.md` §16, and every entry a bit of `seq_marks` names,
  `design-partitions.md`'s three included, since the array refuses to
  create itself when a bit names an entry the registry lacks;
- the budget's microcycle resource, `CM2_RESOURCE_MICROCYCLES` (design
  §2.4), and the cost model's `cm2_time_ns_after()` and
  `cm2_timing_reset_pending()`;
- `cm2-bench seq-step`, `seq-slot`, `seq-runahead-depth`, `timing-slot`
  and `timing-period`, and `fe-idle-blink`, which runs once a machine
  completes cold boot (Stage 5).

**Exit criteria:**

1. `cm2-emu boot` loads `paris-ucode.cs` in the layout for the
   configured FPU, and the control-store content hash identifies the
   build.
2. Started as the loader starts it (manual §10.3), the sequencer runs from
   address 0 into the macroinstruction dispatch routine and waits for input.
   That execution begins at address 0 is an inference from the loader's
   routine names (manual §10.3); the test names it.
3. `IF-TO-OF-FOREVER`, entered by host trap 6 and by its own one-word
   macroinstruction, returns every input-FIFO word on the output FIFO,
   unchanged and in order. The microcode source defines the routine as
   that copy loop, and the decoded image matches it (manual §10.3;
   research survey §28, finding 3). The routine does not wait for room
   in the output FIFO, so the test keeps fewer than 512 words
   outstanding.
4. A CMIS instruction whose effect the CMIS manual specifies changes
   processor memory exactly as specified, in a test that cites the
   manual page. No CMIS routine has a dispatch code, so the test runs
   the instruction as a step of an IMP: it loads the IMP with
   IMP-LOAD-SRAM-INTERNAL, sets registers with IMP-RECEIVE-<register>
   and runs it with EXECUTE-IMP, taking the step words from the loaded
   image's symbol file for the layout loaded (manual §13.5, §14.1). The
   instruction is CMIS-WRITE-CHIP-SLICE-%P3-%A3 [CMIS p. 21] (manual
   §14.3). The test names the inference `loadi-bit-order`, and states
   that its expectation of the other sections unchanged rests on LOADI
   loading the C latch from memory, BETA's version (manual §4.3; §22,
   question 19).
5. Idle skipping and stepping, run-ahead and lockstep, and posted and
   unposted input-FIFO writes agree at every FEBI access: in reply data,
   status and time, CSR and HSTAT, the interrupt request, the posting
   credit, the inference record and the stop reason, modeled time
   included. The posted runs go through the front-end funnel's posting
   path, in a harness that begins a stream with posting on; the native
   API posts nothing (`design-sequencer.md` §11.4). The FEBI's tests
   cover every order of the master deadline and the FEBI's limit, ties
   included, the access cut's exact event cutoffs, parity consumption and
   the EEPROM's identity.
6. Random microcode and random FEBI traffic, fuzzed under ASan and UBSan,
   produce only modeled conditions. The fuzzing runs long paths through
   the supported registers apart from the short cases that end in a named
   stop, so the named stops do not hide the long paths.

## Gate FE: which front-end route?

Design §10.2 prefers running SunOS 4.1 itself, with the Thinking Machines
driver, in a patched QEMU, and keeps cm2's own user-mode SPARC and SunOS
layer as the fallback. A spike (S) decides between them. It needs nothing
from Stages 1-3 and can run at any time before Stage 4.

**Inputs:** SunOS 4.1.2 and 4.1.4 SPARC installation CDs (both carry the
sun4m kernel build kit and SunOS's own C compiler) and a SPARCstation 5
PROM image, identified by hash in research survey §9; one of the two 4.1.4
images found is damaged, and §10 identifies the good one. No SPARCserver
600MP PROM image has been found, so the 600MP model starts with QEMU's
OpenBIOS.

**The spike:**

1. Install SunOS 4.1.4 on QEMU's SPARCstation 5 model, the configuration
   others report working (research survey §9), to have a running SunOS
   to build with.
2. Build a sun4m kernel with the driver: its source and `kern_exit.o`
   unchanged, its `conf.c` additions merged into 4.1.4's `conf.c`. Record
   how.
3. Boot that system on QEMU's SPARCserver 600MP model, the machine that
   has a VME bus. If 4.1.4 will not boot there, try 4.1.2, the release the
   driver names.
4. Add a minimal VME interface to QEMU's 600MP model, following the Sun-4M
   System Architecture specification, and a FEBI stub that forwards
   register accesses to a cm2 test program answering the driver's probe.
   This code is throwaway: Stage 4 rebuilds it from `design-frontend.md`.
5. Measure what the route depends on: whether two runs of one guest
   workload with the pinned clock options (design §10.3) produce the same
   access stream, and the host cost of one forwarded access.

**Gate FE passes** when that kernel probes the FEBI over the modeled VME
bus and a guest program opens `/dev/cm`. Stage 4 then builds the
full-system front end. If the route fails at any step (missing media,
firmware or documentation, a driver that will not run, a VME model that
cannot be made to work) or the spike outgrows its size without passing,
Stage 4 builds the user-mode front end instead. Either way, the outcome and
its reasons are recorded in design §10.2.

**Outcome:** passed with SunOS 4.1.4 (research survey §10); Stage 4 builds
the full-system front end. The spike also measured the host cost of one
synchronous forwarded access: a median of 5 to 9 us without `-icount`,
with a C responder standing in for cm2 (research survey §10, step 5, on
the M3 Max). Stage 4 ships the vme-remote protocol, version 1.1, over
felink (`design-frontend.md` §5.2): every access is forwarded
synchronously except input-FIFO writes, which may be posted within the
credit cm2 grants (design §10.2), and a credit of zero, posting's off
switch, gives the synchronous case. Whether to post more than input-FIFO
writes is revisited once `cm2-bench fe-coldboot` has measured the
forwarding cost of a cold boot (`design-frontend.md` §17.2, decision Q2).

## Stage 4: front end (L)

**Needs first:** gate FE; `design-frontend.md`, with design D30's
division of the work between the emulator's program `cm2-emu` and
the `cm2-launcher`; from `design-snapshot.md`, where the per-user key
lives, how it is created and the label of each use (design §2.4),
because the key also tags image manifests.

**Delivers,** as `design-frontend.md` specifies them (the section numbers
below are that document's):

- in cm2-qemu, three QEMU layers, all written for upstream QEMU: a
  generic VME bus with a test slave, the 600MP's VME interface, and the
  forwarding slave `vme-remote` with the protocol's specification, which
  is offered upstream as an RFC once the first two have merged; and the
  fixes to the SPARC CPU and the clock (MXCC stream
  registers, synchronous fault reporting, deterministic guest writes to
  the RTC) (§6.1 to §6.4, §15);
- the vme-remote protocol 1.1 over felink, specified in cm2-qemu's
  `docs/interop/vme-remote.rst`, and cm2's contract funnel, the one entry
  point for every front-end access, with the protocol's codec and session
  and the control channel through which a launcher drives the session
  (§5.2, §5.9, §6.5);
- compute, then hold: cm2 gives each cycle's completion time and the 600MP
  interface holds the guest CPU until it, a write only until the one-deep
  write buffer accepts it, while vme-remote keeps QEMU's global lock
  through every frame (§6.2 to §6.4);
- the disconnected image, which keeps the FEBI on the bus after a modeled
  stop or a failure on either side (§6.4);
- recordings, which carry the configuration's canonical text, and
  `cm2-emu replay`, which builds the machine from that text with no
  settings given (§5.3);
- `cm2-emu`, the emulator's program: `boot`, `serve`, `replay` and
  `config`, knowing nothing of the program at the other end of felink,
  and taking the CM-2's settings from a cm2 configuration file or as
  `-s key=value` flags, which `cm2_config_parse_settings()` parses by
  the file's per-entry rules (§5.7, §7.1; design D30);
- the `cm2-launcher`, in Ruby, which starts `cm2-emu` and QEMU, connects
  them and supervises the run: `cm2-launcher run`, `cm2-launcher replay`,
  the launcher configuration with its shipped files in `tools/frontend/conf/`,
  session directories, the result file, QEMU's argument vector and the
  guest clock's lineage per disk (§5.5, §5.7, §6.7, §6.8, §7.4);
- the guest configuration generator, in the launcher's library, whose
  files the image builder installs (§6.9, §7.1);
- the image builder `cm2-mkimage` (it installs the base release's
  programs and headers that the 6.1.1 patch does not replace, then the
  patch's runtime tree, and from the same archives TMC's Lisp bands and
  `/cm` tree), the exchange disk tool `cm2-xchg` and the console harness
  `cm2-guest` (§6.9 to §6.12);
- image manifests tagged with an HMAC under the per-user key, which the
  launcher's key module creates and checks, and `cm2-launcher image-seal`
  (§5.4, §7.1; `design-snapshot.md` §6.6);
- the firmware's backup configuration, QEMU's bundled OpenBIOS with the
  launcher's NVRAM script (§6.13);
- the tests of §11, qtests and cm2-qemu tests included; fuzz targets for
  felink with the control channel and for recordings, and `fuzz_config`
  over the settings form and the carried text as well as the file; and
  the launcher's property tests of its parsers (§11.6).

The user-mode route stays the fallback of design §10.2 and is planned only
if it is ever needed.

**Gate G2a: does the original loader agree with cm2's?** It passes when the
original `coldboot-paris` downloads the microcode into the emulated control
store and the contents equal what `cm2-emu boot` loads for the same
FPU configuration: `cm2-emu boot -D 15` when cold boot completes,
since its last step rewrites control-store address 13 to enter the
dispatch cycle at 15 (manual §16.4), and plain `cm2-emu boot` when it
stops before that step; scenario `coldboot-download` checks it
(`design-frontend.md` §11.4). After the download, cold boot needs the
Stage 5 hardware; until that exists it ends in a modeled stop that names
the first missing piece, which the scenario allows. Exclusive-mode attach
and cold boot need no CM daemon (research survey §11), so the guest image
starts none (design §10.3).

**Gate FR: does QEMU stay responsive?** vme-remote keeps QEMU's global
lock while `cm2-emu` answers each frame, so QEMU's console and
monitor wait for the frame in progress (`design-frontend.md` §6.4,
decision Q6). The gate, which `design-frontend.md` §12.3 defines, passes
when the 99th percentile and the maximum of QEMU's wait per frame
(`cm2-bench fe-frame-time`) and of the monitor's answer time to a whole
command (`fe-monitor-latency`) are within 100 ms, on the cold boot and on
`fe-paris-heavy`. This stage
measures it on the part of cold boot that G2a runs. It is measured again
whenever the cost model, an engine or the quantum changes, and on each
workload when it first runs: Stages 5 to 8 list it in their exit
criteria. If it fails, option B is built (`design-frontend.md` §16.3):
vme-remote releases the lock only while the guest CPU itself waits. That
change stays inside cm2-qemu, so no stage waits for it.

**Posting.** Decision Q2 (`design-frontend.md` §17.2) is revisited once
`cm2-bench fe-coldboot` has measured the forwarding cost of a cold boot.
Posting more than input-FIFO writes would change the contract in design
§10.2 and `design-febi.md`, and Stage 7b would build it.

**Unscheduled: the patched OpenBIOS,** the front end's primary firmware
configuration (`design-frontend.md` §6.13, decision M8). Nothing waits for
it: the backup configuration this stage delivers boots the same guests.
It joins through a known-file entry, with the tests that cover both
configurations, once OpenBIOS's builder container has built it on the
primary host (`design-frontend.md` §6.13, decision M17).

**Exit criteria:** G2a passes; gate FR passes on the part of cold boot
that G2a runs; the tests of `design-frontend.md` §11 pass under the
backup firmware configuration, scenarios `coldboot-download`, `stop` and
`detach` among them, except scenario `coldboot`, which needs the Stage 5
hardware, and the patched firmware's own tests, which come with it; and
the front end's fuzz targets run clean under the sanitizers.

## Stage 5: cold-boot hardware (M)

**Needs first:** the parts of `design-array.md` (the matrix board's bounded
model among them, §7.2), `design-sprint-fpu.md` (its cold-boot subset,
§1.5) and `design-router.md` that cold boot exercises. Router
initialization uses the ROUTE fields and
message format, which the 1991 software gives (design §7), and processor
self-addresses use cube swaps (manual §7.4, §16.4); where cold boot's
router operations exercise a router internal that no source pins,
`design-router.md` gives it a labelled rule (design §7). The router comes
in two steps. This stage builds the first, the router's boot subset: the
cube-wire part, the chips' cube transfers, the router's state schema,
registers, view and getters, the pending field of LOADA and STORE, the
ROUTE memory exchange and memory check, the global term, and the quiet
ROUTE of `design-router.md` §6.17. Every ROUTE that is not quiet stops
as `part-unmodeled`, naming the router and the action "route outside the
model", so no bundle runs on an approximation; cold boot's one
ROUTE is quiet (`design-router.md` §6.19). Stage 6 builds the second
step, the rest of the router, in which the quiet-ROUTE rule is a property
test (`design-router.md` §11.4) rather than a stop.

SPRINT comes in two steps too. This stage builds the first, SPRINT's
cold-boot subset (`design-sprint-fpu.md` §1.5): SOP, LBL, LBH and
SPRINT-RUG with every device, address formation and the RAS/CAS
pipeline, the float bus and status lines of a node without an FPU, check
bits, errors and outputs, the section clock and the part's state schema,
which is already the full model's. A build of the subset stops an ISOP at
decode as `part-unmodeled`, naming `isop`, and refuses a configuration
with FPUs when the part is created, so no bundle runs on an
approximation. A static walk of the routines cold boot issues reaches no
ISOP, and the G2b run checks what the walk cannot, since every stop names
its action (`design-sprint-fpu.md` §1.5). Stage 6 builds the second
step: ISOP, the part's interface to the FPU models and the WTL3132
model.

**Delivers:** what `coldboot-paris` needs after the download (manual §16.4):
flipper setup, the matrix boards' bus-parity clear and status register
(`design-array.md` §7.2), processor-chip RUG initialization, memory clear,
SPRINT initialization and the SPRINT revision probe, the FPU-type probe
through the bypass registers (on a machine without FPUs, both of its
initialization paths run and must find nothing), router initialization and
processor self-addresses (the router's boot subset), scratch-RAM sizing,
and the hot-board and memory checks.

The matrix board's bounded model comes first and SPRINT second: cold
boot stops at the matrix boards in its fourth step, and SPRINT is the
first part ordinary Paris programs need (research survey §34). The other
parts follow in the order cold boot exercises them.

Each piece is tested first through test fixtures that issue the
macroinstructions cold boot uses, with the argument layouts recovered by
the research track, and then by running the original `coldboot-paris`.

**Gate G2b: does cold boot complete?** It passes when the original
`coldboot-paris` runs to completion on the first target machine and reports
its configured SPRINT revision and the FPU probe's answer for a machine
without FPUs (target machine 1), and `cmattach` then attaches and runs an
existing statically linked program from the recovered files.
Cold boot clears every matrix board's bus parity in its fourth step and
checks for hot boards in its last (manual §16.4), so without the matrix
board's bounded model it stops at the fourth step.
Every later stage runs original software on a cold-booted machine, so the
project blocks on this gate. Cold boot rests on inferences the array
records (`design-array.md` §16.2): its chip-offset probe on
`chip-select-decode`, its memory probe on `memory-address-alias`, and its
self-address cube swaps on `cube-chip-parity`, since no CUBE-CNTL code
lets both groups send (`design-array.md` §6.9). G2b therefore passes
with the strict switch off, and the run's record names every inference
its result rests on (design §1.2). Among them are the labelled rules of
`design-router.md` for any router internal that no source pins and that
cold boot's router operations exercise: a RESET-HEART and an
EXECUTE-ROUTE in its fourth step and ROUTER-INIT-CODE in its seventh
(manual §16.4), which use ROUTE fields the 1991 software gives (design
§7).

**Exit criteria:** G2b passes, shown by scenario `coldboot`
(`design-frontend.md` §11.4), and gate FR passes on the complete cold
boot (`design-frontend.md` §12.3). The matrix boards' pinned test of
`design-array.md` §11.3 passes in both engines. SPRINT's subset passes
the part's decode, transfer and status suites and the pins of
`design-sprint-fpu.md` §11.3 that it reaches (the Paris constant and
processor read, both cold-boot probes on a machine without FPUs on each
SPRINT version, TMC's ECC, pointer and status-transposer tests and its
indirect-address tests but the ISOP error test, the error finder's mask
and the router's SPRINT words), in both engines, with fast paths
toggled and lazy against eager settling, and `tests/test_paris_smoke.c`
passes unchanged. The sharded runs of these suites come with sharding,
in Stage 7b.

## Front panel (S)

Off the critical path: it runs alongside Stages 6 to 9, after Stage 5
because the blinking that is the point of the view begins with cold boot,
which selects the display (manual §11.4), and after Stage 4 because its
observers live in the felink session and in replay. The lights
themselves can land with any array work after Stage 1, since they only
turn LATCH-LED from no action into a latch.

**Needs first:** [design-panel.md](design-panel.md) and
[design-panel-page.md](design-panel-page.md); Stage 4's recordings and
`cm2-emu replay`.

**Delivers:** the built-in lights and their items; the inspection handle
and the observer hook in the felink session and `fe_replay()`; pacing
(`-R`); the panel library and `-P` on `cm2-emu serve` and
`cm2-emu replay`, the descriptor the lights are written to; the
launcher's start of the viewer for `-P` on `cm2-launcher run`,
`cm2-launcher restore` and `cm2-launcher replay`, its URL and its end; the
Ruby viewer, its page and the vendored three.js; the import check of host
time, the restricted reads and the panel's imports. Then the page of
`design-panel-page.md`: the view under a top bar, a strip of cards and a
drawer, the effective clock as its large number, the statistics catalogue
and its samples, the microcode glimpses and the macroinstruction feed
named from the user's symbol file (`-y`, with the image directory's
`paris-ucode.mis` as the launcher's default), and the counters they read:
the FIFO word counters, the macroinstructions, the identification cache,
the array's activity histogram and the FPU operation count behind MFLOPS
(decision D37). Its messages are the channel's version 2 and `model.json`
format 5, which the framebuffer's tiles extend as version 3 and format 6
(`docs/todo-framebuffer.md`, step 2). The framebuffer's card appears
only on a machine with a framebuffer, which Stage 9 brings
(`design-framebuffer.md`).

**Exit criteria:**

1. The engine pairs, the integral oracle and the observer pair of
   `design-panel.md` §11.4 pass with fast paths toggled.
2. On a machine that has completed cold boot (G2b), the pinned display
   test of `design-panel.md` §11.3 passes and the page shows the lights
   changing while the machine idles.
3. `cm2-bench lights-strobe` and `fe-idle-blink` report within
   `design-panel.md` §12.3's budgets on the primary host, and gate FR is
   measured with `-R`.
4. The viewer's tests and the manual checks pass
   (`design-panel.md` §11.5, §11.7).
5. The engine, shard, SPRINT and skipping pairs compare the counted
   statistics and the feeds and agree with fast paths toggled; the
   cold-boot replay finds one entry per macroinstruction; the page's
   tests and manual checks pass (`design-panel-page.md` §11).
6. `cm2-bench` runs before and after on `design-panel-page.md` §12.3's
   workloads are recorded in `host-measurements.md`; an activity
   histogram that costs more than 2% is left out, as that section says.

## Stage 6: router, NEWS and FPUs (L)

**Needs first:** `design-router.md`; `design-sprint-fpu.md` in full and
`design-fpu.md`, including FPU execution sharded per node within the
array's shards and the host floating-point fast path (design §6); and
`design-matrix-board.md` for the board functions `cmverify` may reach
beyond the bounded model: the configuration EEPROM, forced board parity
errors and the direct CM path (`design-array.md` §7.2).

**Delivers:** NEWS moves on the cube wires; the router beyond Stage 5's
boot subset, the second of its two steps (`design-router.md`); the rest
of SPRINT, the second of its two steps: ISOP and its rows hook, which the
router's gets and Paris's indirect addressing need
(`design-sprint-fpu.md` §§6.5, 7.9), and the part's interface to the FPU
models; the WTL3132 model (`design-fpu.md` §6.1, with the reference
arithmetic of §6.3).

**Gate G3: is the ROUTE interface known?** Without the ROUTE fields and the
message format (design §7) there is no router. The 1991 software
establishes both (manual §7.2); the gate stays to confirm them against
`cmverify`'s router tests once Stage 6 runs them. If those tests
contradict the manual, the router waits and the rest of Stage 6
proceeds. The router's internals (design §7), which decide buffering,
arbitration and referral, do not block the gate: cm2 fixes labelled
deterministic rules for them, and withholds router timing claims until a
source supports them. Two test suites check those rules before
`cmverify` runs: `tests/test_router_testers.c` replays the sequences of
TMC's router component testers against the model and compares their
recorded lists (`design-router.md` §11.3), and `tests/test_router_send.c`
runs Paris sends and gets through the 6.1.04 image against a
message-level oracle with the chips' error enables set. The oracle tests
the backward fan-out, the mapping of replies to processors and latch
deliver. Every 1991 send exercises the ejector's three stages, the
presentation of deliver-p after a latch deliver and the second-latch
parity check (`design-router.md` §§6.12, 6.13; research survey §§48,
49), so the oracle checks them too; it cannot tell apart the places
where deliver-p may gate the stages, which every TMC sequence meets
alike (`design-router.md` §16.3, question 1). The get
needs SPRINT's transposers, which Stage 5's subset delivers, and its
ISOPs, which this stage delivers (`design-router.md` §§11.5, 16.3, 16.4;
`design-sprint-fpu.md` §7.9).

**Exit criteria:**

- `tests/test_router_testers.c` and `tests/test_router_send.c` pass, the
  first with `CM2_CMSS61_OPTIONAL_DIR` set and the second with
  `CM2_RUNTIME_DIR` set.
- `cmverify` passes its processor, memory, NEWS and cube, and SPRINT and FPU
  checks on the first two target machines, and its router checks once G3
  has passed.
- Weitek deviations from IEEE behavior listed in the WTL3132 data sheet are
  each pinned by a test.
- The full SPRINT part and the WTL3132 model pass their suites
  (`design-sprint-fpu.md` §11, `design-fpu.md` §11): ISOP and TMC's ISOP
  error test, the FPU interface, the WTL3132 control and arithmetic
  tests, the pins of `design-fpu.md` §11.3 for the WTL3132, and a test of
  each inference entry of both designs' §16.2 that a WTL3132 machine can
  record, in both engines, with fast paths toggled and lazy against
  eager settling (their sharded runs come with sharding, in Stage 7b); a
  snapshot a subset build saved restores into the full build;
  `fuzz_sprint` runs clean under the sanitizers.
- Paris programs available as statically linked SunOS executables produce
  correct results.
- Gate FR passes on the cold boot with this stage's models, and on
  `fe-paris-heavy` (`design-frontend.md` §12.3, §12.4) once `cmverify`'s
  router checks run.

## Stage 7a: full-size machines (L)

**Needs first:** `design-partitions.md`; `design-snapshot.md`, with the
pairing rule of design §2.4 and `design-frontend.md` §6.4 and the state
that machines of several sequencers add, each section's count of clocked
bundles, each core's count of slots and each output word's quarter tag,
which the snapshot layout digest covers (`design-partitions.md` §7.10);
the mask and the partition groups in text traces, `clocked=` and
`group.s=` (`design-array.md` §§5.8, 5.9); and, in `design-router.md`,
the wires whose ends lie in two sections (`design-partitions.md` §7.6).

**Delivers:** the machines of several sequencers and several FEBI units
of `design-partitions.md` (design §9.2): the route R0 derives, host
operations on whole groups, the gang's FIFO invariant and `gang-skew`,
the combined error and global, the clocked mask with each section's
count, the section placement, several FEBI units in the one modeled
front end and independent partitions, which lift Stage 3's refusal, and
the engine pairs and fuzzing on such machines, which Stage 3 runs on the
sequencer's rig; with them the larger target machines, 16K to 64K
processors; snapshots, so tests and benchmarks start from a cold-booted
machine instead of repeating cold boot: machine snapshots, which carry
the configuration's canonical text, and paired snapshots with the
launcher's `cm2-launcher run -O` and `cm2-launcher restore`
(`design-snapshot.md`).

**Order.** The 64K machine of one front end comes first: four ganged
sequencers on 65,536 processors (manual §3.1, §3.2), driven through
FEBI unit 0. Several FEBI units come after it, at lower priority, and
with them independent partitions and the engine pairs on machines of
two partitions: a partition is a host's write group, and a host is a
Nexus host port with its FEBI unit (`design-partitions.md` §1.3), so a
second partition needs a second unit.

**Exit criteria:**

- A 64K-processor machine, with four ganged sequencers and one FEBI
  unit, completes cold boot (`design-partitions.md` §11.5), and gate FR
  passes again on that cold boot (`design-frontend.md` §12.3). This
  measurement runs on the single-thread engine, before Stage 7b's
  sharding, which measures it again.
- The same machine passes the `cmverify` checks of Stage 6
  (`design-partitions.md` §11.5). This criterion waits for Stage 6's
  `cmverify` criterion on the 8K machines; the others do not.
- A group of one matches the machine of one sequencer in the
  group-of-one differential (`design-partitions.md` §11.3), and the
  engine pairs that exist before Stage 7b, the packed array against the
  scalar one, run-ahead against lockstep, idle skipping against stepping
  and posted against synchronous FIFO writes (design §12.1), pass on
  machines of two and four sections with fast paths toggled
  (`design-partitions.md` §11.4). The pairs on machines of two
  partitions wait for several FEBI units; the sharded pair is Stage
  7b's.
- Restoring a snapshot and running on matches the uninterrupted run on every
  workload (front-end workloads compared by replaying their recorded access
  streams, design §11.1), and the snapshot fuzz target runs clean under the
  sanitizers.
- A paired snapshot whose halves do not match, that was altered, or that
  was taken by another user or under another key fails to restore before
  `cm2-emu` or QEMU starts, as does any restore whose key is missing,
  unreadable, or readable or writable by others; on a restore, QEMU's
  arguments name only files in the new run's private directories and the
  pinned inputs (design §2.4).

## Stage 7b: performance (L)

**Needs first:** Stage 7a's 64K machine of one FEBI unit, on which gate
G4 and the benchmarks of `design-partitions.md` §12 measure a slot of
four cores; several FEBI units do not gate this stage. And the designs
of what it builds: sharding and fused kernels (design
§5.5; `design-array.md` §§6.13, 6.14), run-ahead batching (design
§4.2) and the host floating-point fast path (design §6;
`design-fpu.md` §6.4).

**Delivers:** sharded execution of the packed engine and of the FPU
models, on machines of several sections as of one
(`design-partitions.md` §6.11); the host floating-point fast path
(design §6); run-ahead bundle batching; fused kernels for the hottest
bundle patterns; tuning of idle skipping and the interpreter;
`cm2-bench` workloads covering each fast path, a machine-wide
floating-point workload among them; and, if the posting revisit of
Stage 4 calls for it, posting beyond input-FIFO writes in the
full-system front end (design §10.2).

**Exit criteria:**

- Before and after `cm2-bench` numbers for every change, with host,
  compiler, flags, workload and baseline.
- Every fast path in the registry passes its differential tests with the
  fast path toggled on and off.
- The sharded-against-one-thread pair passes at every shard count
  (design §12.1) on the suites Stages 5 and 6 run in both engines,
  SPRINT's and the FPU models' among them, and on machines of two and
  four sections (`design-partitions.md` §11.4); sharded runs of
  machines of several sections run clean under `make check-tsan`
  (`design-partitions.md` §11.6), those of two partitions once several
  FEBI units exist.
- `cm2-bench seq-slot-gang`, `seq-slot-partitions` and `seq-host-group`
  report against the budgets of `design-partitions.md` §12.
  `seq-slot-partitions` runs its two partitions on the sequencer's rig,
  which builds the array and the cores without the FEBI and derives the
  route from an R0 value the workload names (`design-sequencer.md`
  §11.4), as Stage 3's engine pairs do, so it does not wait for several
  FEBI units.
- Gate FR passes again on the 64K machine with the engines this stage
  changes (`design-frontend.md` §12.3).

**Gate G4: is the interpreter the bottleneck?** Compare modeled machine time
with host time on the benchmark workloads, and profile where host time goes.
Generating host code for microcode is considered only if microword
interpretation dominates. Any such scheme must reproduce the micro-PC, FIFO
timing and modeled time at every point the front end can observe, have an
off switch, and be differentially tested against the interpreter; it would
need its own design document.

**Gate G5: does a GPU pay?** Before any GPU path is designed, a
measurement on the primary host records, in
[host-measurements.md](host-measurements.md), a GPU API's dispatch
latency (Metal's, or another's), and the time of a fused 32-bit add over
65,536 processors as runs of n bundles on the GPU, every copy the
sequencer waits for included, on the packed engine's single thread and
on its shards as this stage delivers them. A GPU path is designed only if
the GPU wins one of two cases: a run length that the benchmark workloads
issue without a data-dependent branch, against the sharded engine; or
bundles per second across many independent machines (fuzzing,
differential runs), against the same cores running the packed engine.
Otherwise no GPU path is designed. The case the gate tests is an
*estimate,* not a measurement:

- the packed engine takes about 2 µs per bundle on one thread at 65,536
  processors (measured, host measurements §21); over eight shards a run
  of n bundles costs about (600 + 170)n + 1,000 ns, of which only the
  170 ns of traffic divides among the shards, issue and the bookkeeping
  after the barrier assumed to stay serial (a projection,
  `design-array.md` §12.1), so the sharded engine is the baseline;
- a GPU dispatch costs on the order of tens of microseconds (estimated,
  unmeasured). A GPU could take over only the traffic, so with a
  dispatch of D a run beats the sharded engine only beyond about
  (D − 1 µs) / 170 ns bundles even if the GPU's own work were free, some
  110 bundles for D = 20 µs, and gains at most those 170 ns a bundle,
  about a fifth of the sharded engine's time (estimated from the cost
  model);
- a GPU could pay only for such long runs with no data-dependent branch
  (fused or run-ahead batches, or code generated under G4), or for
  throughput across many independent machines;
- Metal's shading language is a C++ dialect, against the no-C++ rule
  (design §2.1), and Vulkan compute through MoltenVK would add a
  dependency (design §2.2). Either way a GPU path needs the project
  owner's agreement and its own design document, has an off switch, and
  is differentially tested like every fast path (design §12.1).

## Stage 8: timing fidelity (M)

**Needs first:** a revision of `design-timing.md`, and of
`design-frontend.md` §5.7 for the front end's rate.

**Delivers:** a new version of the cost model (design §11.3) that refines
DRAM row behavior, refresh scheduling, the cycle length of memory writes
and the quantum, and router timing if a source for it appears. Apart
from the cost model, a calibration of the front end's instruction time,
if a source rates the front ends TMC's software ran on: it changes the
launcher's entry for the front-end machine, and with it the rate that
recordings hold in their header, never a cost-model version (design
D31).

**Exit criteria:** gate FR passes again with the refined cost model and
quantum (`design-frontend.md` §12.3), and the published costs are
reproduced, each test citing its source:

- about 0.5 us per bit for bit-serial addition and about 21 us for a 32-bit
  add (manual §4.5, §9.3);
- 0.75 and 1.05 us per bit for memory-to-memory cube swaps (manual §9.3);
- `cmverify`'s clock calibration reporting 7.00 MHz on a CM-2 configuration
  (manual §18), in a scenario that starts after the guest's first clock
  resynchronization or runs on an image with `_dosynctodr` set to 0
  (`design-frontend.md` §11.4; research survey §54).

## Stage 9: breadth (open)

Each item is scheduled when a program or a user needs it:

- timesharing: SUSPEND and RESUME, the timesharing daemon, the UCSR0
  handshake;
- several front-end processes, each QEMU guest a front end of its own on
  the one machine; the FEBI units of one modeled front end and
  independent partitions are Stage 7a's;
- WTL3164 FPUs and the alternate microcode layout, when slicewise CM
  Fortran or fast double precision is wanted: the WTL3164 model of
  `design-fpu.md` §6.2, which follows Weitek's data sheet, with its pins
  (§11.3, item 4) and a test of each inference entry it records;
- CM-200 and CM-2a configurations, with their own microcode;
- the framebuffer and the I/O bus it brings to every machine
  (`design-framebuffer.md`; decisions D33, D34); the CMIOC and the
  DataVault, which no design covers;
- dynamically linked SunOS programs, which the full-system route runs
  as SunOS does and the user-mode route needs `ld.so` support for;
- new SunOS executables: in the full-system route the C* and CM Fortran
  compilers and SunOS's own linker run in the guest; in the user-mode
  route, only if a route to a linker is found;
- a macro-level lifter, which turns control-store words back into
  microcode source: the routine definitions and macros that Thinking
  Machines' assembler expands into microwords (research survey §17.1,
  §18). It is checked by reassembling its output with that assembler, in
  the `lisp-paris` image, and comparing the words. Its output is derived
  from Thinking Machines' microcode, so it stays in `historical/` (design
  §2.3);
- a microassembler of our own, built from cm2's microword field table, for
  when a test or a new macroinstruction needs microcode that the shipped
  images lack. It is checked by assembling the lifter's output to the
  shipped words, bit for bit, in a test that reads that output through a
  path variable and is skipped without it.

## Research track

Runs alongside the stages; each item feeds a design document. Leads are in
manual §22.

| Question | Feeds | Leads |
|---|---|---|
| What the Lisp bands and Thinking Machines' diagnostics take from the CM configuration file, among them the keys the C programs never read; manual §16.6 gives the format as the C programs read it (`design-frontend.md` §17.3, item 1; manual §22 question 29) | Stage 4, only for guests that run them | tape 2's cm-optional sources and the Lisp bands (evidence map check 25); a paper copy of the CM System Administrator's Guide 6.1, of which no public copy is known (research survey §37); static analysis of `cm-config-lookup` and a string search of the base tape's other runtime programs (research survey §37, finding 11) |
| The first target machine's variant: its memory per processor, processor-chip kind and SPRINT version, which no source fixes for an 8K CM-2 without FPUs (design §9.4's placeholders) | target machine 1 | the base tape's sample configuration, which gives a memory size (`:cm-memory-size-k`) but neither the chip kind nor the SPRINT version [ARC61 tape 1, cm-required `configuration/sample-configuration.lisp`]; `cmverify`'s manual page, which shows a machine with "Eunuch and Boxer chips" (manual §18); cold boot probes the memory size and the SPRINT revision and accepts every answer (manual §16.4), so neither of those placeholders decides G2b; the configured memory size (`:cm-memory-size-k`) only selects machines at attach, sets programs' memory limit until a cold boot completes, and draws a warning at the end of a completed cold boot when it differs from the probe (manual §16.3, §16.4; research survey §29), so the guest configuration states the emulated size; at the placeholder's 64K bits per processor, `cmverify`'s basic routing skips part of its combining test at VP ratios 128 and 256, and its 64-bit simple send at 256, for want of memory (research survey §56, finding 1) |
| Sequencer trap PAL equations: priority among simultaneous sources, whether vectors 1 and 2 occur, how the CM and I/O masks gate traps, whether taking a trap disables traps | Stage 3 | the PAL equations (from a fuse map or a later schematic revision), diagnostics that force two errors at once (manual §22 item 13) |
| Beta behavior that neither the specification nor the 1991 software defines (`design-array.md` §16.3, item 5): what a read of flag 4 or 5 returns, RUG operation 4, what cube-out holds, when the ECC5 latch behind WDR 28 loads, pin-test mode, the error latency, which read-data timing the hardware has and whether it changed between board revisions or for the CM-200, the I/O pin where no board drives it, the matrix board's other registers and the CM-RW path, the processor boards' chip-select decode (manual §22 item 15), and whether the chips that ran the 1991 microcode follow BETA revision 139 in every detail (manual §22 item 3) | Stages 1 and 5 | the 1991 chip, trap and memory diagnostics and EEPROM routines on CMSS61 tape 2, the Beta chip checkout notebook (research survey §14), a processor-board drawing, microcode behavior; for a read of flag 4 or 5, BETA's pin table, which lists the I/O pin in LOADB as an input for the flag read [BETA p. 29] |
| Router internals no source settles: what XOR does, the address checker's actions but three, whether latch deliver also loads empty-p, where deliver-p acts on the ejector's stages, whether a backward ROUTE moves them and whether the route bus needs time after a ROUTE, the parity units' latches, what a check compares and which backward parity codes the chips decode, the backward entry and fan-out and the mapping of replies to processors, the selection table, and the order in which three or more messages combine; the heart's decision rule and its forward and backward data paths are inferred, and the polarity of empty-p comes from TMC's testers' comments (research survey §§40, 40.1) | Stage 6 and G3, Stage 8 | the backward-router, ejector, grant and function-box testers' sequences, the 1991 send and get through the native API, the compiled router test generators and trace checkers on tape 2 (`simulate-trace`, and `extended-tests`' recorded router-register traces), which hold no gate-level model (research survey §49), router patents (P235), `cmverify` router tests (manual §7.2, §22 item 4; `design-router.md` §16.3) |
| Nexus, HBUS and GBUS: bus timing and acknowledge, read arbitration, what R2 bits 15:9 do, Nexus R3 bits 30:17 and its idle and busy bits, the register latch equations, what an aborted cycle leaves, the no-op directions, narrow HBUS accesses, a shadow selection of zero, the AT28C17's read while busy, what a UCSR2 read returns on a CM-2, what sets HDIRTY, the EEPROM contents (`design-febi.md` §16.3, U7, U12 to U14) | Stage 3 | `nexus-code.h`, `cm.c`, the Nexus diagnostics (manual §22 item 6); the AT28C17 data sheet |
| The Nexus with several sequencers: the FIFO composites, the error OR, how MEM QTR chooses the member that answers a POP without the direct bit and which member answers a register read, what a disabled GBUS drives; whether halted sequencers clock their sections; the CHIPSEL and QTR decode behind the section placement and the quarter tag; what keeps ganged sequencers in step when their paths differ in length (`design-partitions.md` §16.3, §16.4) | Stage 7a | the Nexus drawing or its PAL equations (manual §22, question 6); the clock state machine's program (SEQSCH sheet 20); the CHIPSEL and QTR PAL equations (manual §22, questions 15 and 18); a record of TMC's cold boot on a ganged machine, whose banner gives the processor count it found |
| Sequencer PALs other than the traps: the up-shift fill and Q linking, the input FIFO's refill timing (TMC's 1991 test shows the prefetch; research survey §31), what the opcode PAL does on a bounds error, and which address bit drives MADDR line 18 under memory-size code 1; the rest of the lines' rearrangement is recovered (manual §5.3; `design-sequencer.md` §6.7, `seq-maddr-line-18`) | Stages 2-3 | the PAL equations (manual §22 item 14); cold boot's memory probe (manual §16.4) |
| What a node without an FPU returns to cold boot's FPU probe, and so which answer the probe gives on the first target machine (manual §6.3); `design-sprint-fpu.md` reads it as all ones, `float-bus-undriven-ones`, under which the probe answers "mixed" (§§6.12, 16.3) | Stage 5 and G2b | the float-bus and bypass descriptions in the SPRINT documentation and FPALG; the 1987 SPRINT and Weitek user manual on archive.org, read only for its outline (manual, References, Leads to read; research survey §37); the SPRINT diagnostics and the floating-point microcode diagnostics on CMSS61 tape 2 (`diagnostics/sprint/`, `diagnostics/ucode/beta/`) |
| The 600MP's VME interface: its implementation number and the pulse of the control register's R bit; whether SunOS 4.1.4 treats an unclaimed acknowledge as spurious; whether it boots with the real PROM's `reg` sizes in the `vme` node (`design-frontend.md` §17.3, items 3, 5 and 6) | Stage 4 | the SPARCsystem 600MP VMEbus Implementation Guide (800-6738-11); Sun-4M System Architecture (950-1373-01); NetBSD's sun4m VME support |
| What a read of an empty output FIFO does at the Nexus or the FEBI, and the unit of the FEBI's HBUS time limit; research survey §31 answers the rest: the full input FIFO (an inference past the board), the push to a full output FIFO (TMC's tests expect it kept), the UCSR0 FIFO bits and the FIFO reset (`design-febi.md` §16.3, U1) | Stage 3 | a VME FEBI or Nexus drawing; a timed capture on hardware |
| WTL3164 behavior the data sheet leaves open: the result of an overflow with OVF enabled, on which the sheet and PARIS60 disagree; the flags of a FAST-mode underflow; the boards' divide clock and STALL wiring; what the chip does with a reserved encoding, which TMC's router, time-sharing and mod-pi words need to make only its transfer; the other readings of `design-fpu.md` §16.3 | Stage 9 | a WTL3164 board's DIVCLK and STALL- wiring; a status and result dump of known operations on a WTL3164 machine; TMC documents on the double-precision boards (research survey §§57, 62) |
| What the front-panel research leaves open (manual §11.4 and §22, question 27; research survey §25; `design-panel.md` §1.6): whether a strobe captures its own STORE's value (an inference); which level of the message-present OR lights a light in a ROUTE, and what the latch takes when the chip does not drive LED-CS or at power-up (no shipped microcode strobes outside a STORE); the order of the 32 chips along a board's strip; which backplane fills which subcube; whether the rear faces are mirrored; how ganged sections number their chips, which the model places as `design-partitions.md` §6.9 infers; what the 11 upper LEDs of each strip show; the horizontal pitch, about 20 mm against HUDSON's 1 inch; the CM-2a's light arrangement | Front panel | a processor-board drawing; a backplane or cabinet drawing; a field-service manual; a photograph or video of a machine idling just after cold boot, whose first planes are a known pattern (manual §11.4) |

## Next steps

1. Build the macroinstruction fixtures that research survey §28 records
   into the Stage 5 tests. Each test forms its words from the argument
   layouts of manual §12.1 and Appendix E and takes every routine's code
   and entries from the user's symbol file at run time, so none of them
   is written into cm2's tree. `tests/test_coldboot_replay.c` replays
   cold boot's whole table on the booted image the same way and is the
   end-to-end Stage 5 fixture (research survey §36). With the matrix
   boards' bounded model, the router's boot subset, SPRINT's cold-boot
   subset (`design-sprint-fpu.md` §1.5) and the host's dispatch-cycle
   rewrite, hot-board reads and reload (research survey §47) it runs the
   whole table under every fast-path set, and its check requires the
   table's end. It checks each answer for which a healthy machine of
   its configuration has a known value: the memory clears' end
   addresses, the chip and memory probes, the transposer count, the
   CM-200 test, the scratch-RAM size, address 13's read-back, the
   hot-board registers and board status words, and the ERROR registers.
   It checks no value for three kinds: the answers the host reads after
   a drain and ignores (lines 65, 71, 77, 217 and 295); SPRINT's
   configuration register (lines 93, 96, 148, 151, 210, 215 and 287),
   which the host only writes back with fields changed; and the FPU
   probes (lines 128 to 143), whose healthy answer on a node without an
   FPU is the open question above. SPRINT
   also carries the Paris smoke test's 32-bit constant and processor
   read to their documented results (research survey §34;
   `tests/test_paris_smoke.c`).
2. Continue SPRINT past its cold-boot subset and ISOP in the order of
   TODO.md's initiative: the FPU models (`design-fpu.md`), which
   floating-point Paris needs.
3. Measure the sequencer's `cm2-bench` workloads on a quiet host
   (TODO.md).
4. Finish snapshots as `design-snapshot.md` specifies them, in the order
   of TODO.md's initiative, against Stage 7a's snapshot exit criteria:
   first the rest of machine snapshots that the initiative lists, so
   that tests can start from a booted machine; then a QMP spike that
   takes and restores a pair by hand with the patched QEMU, to check the
   QEMU behavior the design reads from source: the start-up resets
   before an incoming migration, the `finish-migrate` window after
   `completed`, and the order in which the QMP channel carries events
   and replies, on which the pairing check rests (`design-snapshot.md`
   §16); then paired snapshots: in `cm2-emu`, the `-O` file a `pause`
   writes, `check`, and `-r` with its resuming
   HELLO, with their tests against the synthetic QEMU side; cm2-qemu
   change 9, which migrates the clock's offset; and, in Stage 4's
   launcher, which already holds the per-user key for its manifests, the
   QMP client, the paired file, the attempt and the joining, with their
   tests against a fake `cm2-emu` and a fake QEMU, `cm2-launcher run -O`,
   `cm2-launcher restore`, binary traces, and the scenarios with QEMU
   (`design-snapshot.md` §§11.4, 11.5).

# Front-end design

The front end is the half of cm2 that runs Thinking Machines' SunOS software
against the emulated CM-2. This document specifies how cm2 implements the
front-end contract of design §10.2 (one entry point, recording and replay)
and the full-system route that plan gate FE chose: SunOS 4.1.4 with the
real Thinking Machines driver, running on QEMU's SPARCserver 600MP model,
whose modeled VME bus carries every FEBI access to cm2. The key idea is a
division of knowledge. QEMU models a timed VME bus and knows nothing about
the CM-2; cm2's emulator program, `cm2-emu`, owns the FEBI, the machine
and time, and knows nothing about QEMU. A generic forwarding VME
slave in QEMU sends each bus cycle to `cm2-emu` stamped with QEMU's
instruction-counted clock; the machine answers with the cycle's completion
time and the interrupt-request state; QEMU holds the guest CPU until that
time, as the 600MP holds its processor (a write only until the one-deep
write buffer accepts it). The `cm2-launcher`, a Ruby program that starts
QEMU and `cm2-emu` and connects them, the guest image builder, the
exchange disk and the console-driven tests exist to make that loop
identifiable and repeatable.

Decisions every reader must know:

- **The machine knows nothing about its front end.** `cm2-emu`, the
  emulator's C program, serves the FEBI to one client of the vme-remote
  protocol on a descriptor it inherits, and talks to whoever runs it over
  a control channel of one-line requests and reports; it knows no QEMU,
  SunOS, image, session, guest clock, QMP or key (design D30). The
  `cm2-launcher`, in Ruby, starts QEMU, `cm2-emu` and the front-panel
  viewer, connects them and owns the rest: the argument vector and the
  front end's identity, images and their manifests, sessions and the guest
  clock, the per-user key, QMP and paired snapshots, the guest's
  configuration files and the result file (sections 3.4, 3.5, 5.9, 6.8;
  decisions M12 to M14, section 17.2).
- **One launcher configuration.** What the machine and the front end are
  lives in one file that the launcher reads: `machine.` keys, the CM-2's
  settings, and `frontend.` keys, QEMU's; a run's choices and the host's
  tool paths stay flags and environment variables. The launcher passes
  each machine setting to `cm2-emu` as a `-s key=value` flag and builds
  QEMU's argument vector from the front end's; it writes no
  configuration file for either. The configuration hash, which names the
  machine in recordings and snapshots, covers the CM-2's settings alone,
  and a recording or a machine snapshot carries their canonical text, so
  a replay or a restore needs no settings given (sections 5.3, 5.7;
  invariant I15; decision M13).
- **The front end's speed is its machine's.** The launcher's table of
  machines gives each front-end machine its QEMU model, its CPU, its
  memory sizes, its bus timer and its instruction time. The SS-600MP's
  entry names QEMU's `TI-SuperSparc-II`, the CPU SunOS 4.1.4 was
  measured on, and 64 ns an instruction, a Sun-4/330-class rate. The
  vector passes both (`-cpu`, `-icount shift=6`), so the front end's
  identity names them. HELLO brings the rate to the machine, which
  computes nothing from it: the stream and the recording's header hold
  it, so every recording says how fast its front end ran, and a resumed
  stream keeps the rate it was saved with (sections 5.3, 5.7, 6.6, 7.4;
  decision M24, section 17.2).
- **One entry point.** Every front-end access, whether it comes from QEMU,
  from the user-mode route, from a replayed recording or from the native
  API, enters the machine through `fe_access()` or `fe_yield()` in
  `src/frontend/`. That funnel is the one home of every contract rule (time
  order, the quantum and bus-timer bounds, posting, the stopped state) and
  writes the recording (sections 3.1, 6.5; design §15).
- **Three QEMU layers, all written for upstream.** A generic VME bus
  (`hw/vme/`), the 600MP's VME interface on that bus (`sun4m-vme`), and
  a generic forwarding slave (`vme-remote`) that knows nothing about the
  FEBI. The first two are offered to QEMU first; vme-remote follows as
  an RFC once they are merged, and cm2-qemu carries it as a commit
  meanwhile (sections 6.1 to 6.4, 15; decision Q3, section 17.2).
- **A protocol for any VME slave: vme-remote.** Fixed-size little-endian
  frames on a QEMU socket character device, which the launcher opens on an
  inherited socket pair, felink. QEMU speaks first and cm2 only answers,
  so interrupt state changes only at delivery points, in reply order. Each
  reply carries the completion time and the interrupt-request levels.
  Every stamp and completion lies within the bounds of invariant I1, which
  both sides check, so no frame can drive the machine far ahead. The
  protocol's specification, cm2-qemu's `docs/interop/vme-remote.rst`, is
  normative, cited below as `vme-remote.rst`, and names nothing of cm2; it
  lives only in cm2-qemu (sections 5.2, 6.4). A client that counts no
  instructions, such as a native host program, reports an instruction time
  of 0 in HELLO and is accepted (section 6.6; decision M15, section 17.2).
  An exchange does not outlive the QEMU state it belongs to: a snapshot
  load inside QEMU ends it, and only `cm2-launcher restore`'s paired
  restore goes on from a saved one, with a HELLO that says so (section 6.4;
  `design-snapshot.md` §6.5). The one exception is QMP's
  `xen-load-devices-state`, which loads device state with no reset and
  which no launcher run sends, a residual (section 10.6).
- **No prior protocol fits.** Remote Port, vfio-user, multi-process QEMU and
  the other forwarding layers examined lack time stamps with completion
  times, VME address modifiers or interrupt acknowledge cycles, or are tied
  to PCI or to a C++ simulator. vme-remote takes the closest idea,
  SimBricks' suspend-until-completion, in a simpler form (section 16).
- **Compute, then hold.** The VME interface obtains each cycle's completion
  time first, then pauses the guest CPU until QEMU's virtual clock reaches
  it; a write holds it only until the write buffer accepts it (below). An
  idle CPU's clock jumps, so a hold costs no host time beyond pausing and
  resuming the CPU (measured, research survey §12).
- **QEMU waits for cm2 one bounded frame at a time.** vme-remote keeps
  QEMU's global lock (the BQL) from sending a frame until it has applied
  the reply, so nothing else in QEMU runs during the exchange and nothing
  can interleave with it. A frame spans at most one quantum plus one bus
  timeout of modeled time (invariant I1), so the console and the monitor
  wait at most that span times cm2's slowdown. Plan gate FR holds this
  within the monitor's 100 ms budget; if the gate fails, a documented
  fallback releases the lock only while the guest CPU itself waits
  (sections 6.4, 12.3, 16.3; decision Q6, section 17.2).
- **Only the CPU drives the bus.** The 600MP's VME interface makes a bus
  cycle only for the CPU's own accesses (its loads, stores and instruction
  fetches through its MMU, and its loads and stores through the
  MMU-bypass ASIs 0x21 to 0x2F), which it recognizes by the transaction
  attributes QEMU's CPU passes. DMA, the MMU's table
  walks, the monitor and a debugger get a bus error and no cycle, so
  neither inspecting memory nor a device's DMA can drive the FEBI
  (section 6.2, invariant I13). A fetch from the FEBI window is held like
  a load and made again after the hold, so a guest that executes there
  stalls at that instruction, a documented limitation (section 6.3;
  decision M10, section 17.2).
- **The 600MP's write buffer is modeled.** The guest continues after a VME
  write; the next bus cycle, and the write's asynchronous error, wait for
  its completion (section 6.2; decision Q1, section 17.2).
- **Two firmware configurations, one rule.** The primary firmware is a
  patched OpenBIOS that has the 600MP's `vme` node and a fixed SCSI probe;
  the backup is QEMU's bundled OpenBIOS with the measured NVRAM script,
  which supplies the node and the `disk` alias. The firmware's entry in
  the launcher's table of known firmware says whether it lacks the node,
  and the launcher passes the script exactly then, so either runs with no
  other change (invariant I11).
  SunOS installs on the 600MP model itself with no Sun PROM (section 6.13;
  decision M8, section 17.2).
- **A failure leaves the board present.** After a modeled stop, a protocol
  error or a lost channel, the FEBI's register block keeps answering with
  its CM side disconnected, from an image cm2 supplies when the session
  starts. Stop and detach look the same to the guest by construction, the
  driver's powered-off path applies, and QEMU keeps running so the guest
  can sync and halt. That the guest gets through is an inference that
  scenarios `stop` and `detach` confirm (invariant I10; sections 6.4,
  11.4).
- **A clock lineage per disk.** Batch runs start the guest clock at the
  image's recorded high-water mark, so they are repeatable; persistent
  sessions start at their own mark, which the launcher keeps ahead of the
  guest from `cm2-emu`'s periodic time reports and sets, at a clean
  end, from the final clock QEMU sends when it exits, so the clock never
  goes backwards (section 6.7).
- **C for the machine, Ruby for the front end.** What parses input for
  the machine or touches it is C17 in `cm2-emu` (`src/frontend/`,
  `src/felink/`). The rest of the front end, the launcher, the image
  builder, the console harness and the exchange disk with its strict
  reader, is Ruby with only its standard library (`tools/frontend/`;
  decision M9, section 17.2). Scripts that run inside SunOS are Bourne
  shell (section 3.4).
- **The image boots like an original front end.** It has no autotest hook;
  tests type at the console (sections 6.9 to 6.11).
- **An optional guest network, for X.** `cm2-launcher run -N` gives the
  600MP's on-board LANCE QEMU's user-mode network, so X clients in the guest
  reach an X server on the host at 10.0.2.2. It is off by default; it
  changes no identity field, no configuration setting and no input
  channel of `cm2-emu`, though the accesses a run records may differ;
  and a run that has it takes no paired snapshot (section 6.14;
  invariant I16; decision M23, section 17.2).

## 1. Context

### 1.1 The problem

cm2 runs Thinking Machines' microcode and front-end software unmodified
(design §1.1). The front-end software exists only as SunOS 4.1 executables
for SPARC front ends, and it reaches the CM-2 through the FEBI, a VME board
whose registers the driver maps into user processes (manual §10, §16).
Plan gate FE chose to run that software on SunOS itself, with the real
driver, in a patched QEMU (design §10.2). Research survey §10 and §11
record what that route rests on: SunOS 4.1.4 boots on QEMU's 600MP model
with a minimal VME interface, the driver probes and attaches the FEBI over
it, a guest program maps the registers, and `coldboot-paris` downloads and
verifies the whole control store through it.

This document specifies the contract's implementation in cm2, the VME bus
and interface models, the forwarding slave and its protocol, whose
normative text is cm2-qemu's `docs/interop/vme-remote.rst`,
`cm2-emu`'s felink server and its control channel, the `cm2-launcher`, the
firmware, the guest image builder and the guest's configuration files,
file exchange, the guest clock, console-driven tests, interactive sessions
and the optional guest network, through which guest programs draw on an X
server on the host.

### 1.2 Where it sits

The front end sits above the FEBI model (design §3). It refines these parts
of the architecture:

| Design section | Refined here |
|---|---|
| §1.3 machine identity | the launcher's identity vector (section 7.4); the image manifest and the guest-configuration hash (sections 5.4, 6.9) |
| §2.4 untrusted input and resources | the felink codec and session, which read the vme-remote protocol's frames, and the control channel's request reader (sections 5.2, 5.9, 6.5); the recording parser and the configuration text it reads back (section 5.3); in the launcher, the exchange-disk reader (section 10.2), the launcher configuration's reader, the manifest, session and paired-snapshot parsers, the image header check, the reader of `cm2-emu`'s reports and the check of the viewer's URL line (sections 5.4, 5.5, 5.7, 5.9; `design-panel.md` §6.9); the manifest's use of the per-user key (section 5.4); the budget of a front-end session (section 6.5) |
| §9.1 FEBI clients | every client enters through the contract funnel (section 6.5) |
| §9.4 configuration | the keys the front end reads; the launcher configuration, which holds the CM-2's settings and the front end's; the `-s key=value` flags by which `cm2-emu` takes the CM-2's; and the canonical text that recordings and snapshots carry (sections 5.3, 5.7, 7.1) |
| §15, D30 | the boundary between `cm2-emu` and the launcher (sections 3.4, 5.9, 6.8, 7.1) |
| §10.2 the contract | its implementation: entry point, time order and bounds, the bus timer, delivery, posting, the stopped state, recording and replay (sections 5.1, 5.3, 6.5) |
| §10.3 the full-system route | everything in sections 6.1 to 6.14 |
| §11.2 one timeline | completion times, holds, yields and the quantum on the QEMU side (sections 6.3, 6.4, 6.6) |
| §12 verification | the front end's test plan (section 11) |

It depends on three documents that own adjacent decisions:
`design-febi.md` (the FEBI's registers, interrupt conditions, credit, the
VME window, the configuration format, the disconnected image and what an
aborted cycle does), `design-timing.md` (the cost-model version and the
quantum) and `design-snapshot.md` (when paired snapshots are taken, and
how a restore resumes the exchange).

### 1.3 Terms

- **cm2,** in plain text, is the emulator, whose program is
  **`cm2-emu`**: the machine, its configuration and saved state, and
  the FEBI served over felink (`cm2-emu serve`, section 7.1). Where
  this document says that cm2 answers a frame, `cm2-emu` does.
- **The launcher** is the user's command `cm2-launcher`, always written as
  code: the Ruby program that starts QEMU, `cm2-emu` and the front-panel
  viewer, connects them and keeps everything the front end needs
  (section 6.8).
- **cm2 configuration:** the CM-2's settings alone, the keys of design
  §9.4, which `cm2-emu` takes from a file (`-c`) or from `-s key=value`
  flags (section 7.1). **Launcher configuration:** the launcher's file,
  which holds the CM-2's settings as `machine.` keys and the front
  end's as `frontend.` keys (section 5.7).
- **Control channel:** the socket pair between the launcher and
  `cm2-emu`, which carries the launcher's requests and the machine's
  reports, one line each (section 5.9).
- **vme-remote protocol** and **felink:** the protocol that QEMU's
  `vme-remote` device speaks to the program that models its slave,
  specified in cm2-qemu's `docs/interop/vme-remote.rst`, in whose terms the
  device is the *client* and that program, here `cm2-emu serve`, the
  *server*; and cm2's link that carries it: the socket pair between
  QEMU and `cm2-emu`, and `cm2-emu`'s side of it, the codec and the
  session in `src/felink/` (section 5.2).
- **Frame:** one message of the vme-remote protocol (section 5.2):
  HELLO, ACCESS, YIELD, DETACH and BYE from QEMU, HELLO_REPLY and REPLY
  from cm2. An ACCESS carries a bus cycle and a YIELD a delivery point
  without one; cm2 answers each of the two with a REPLY.
- **Stamp** and **completion:** the virtual time at which a bus cycle
  starts, and the time at which it ends. cm2 computes the completion.
- **Delivery point:** a moment at which machine events can reach the
  guest: the completion of a synchronous access, or a yield (design
  §10.2).
- **Quantum:** the interval of modeled time after which a running guest
  yields if it has met no other delivery point; a cost-model parameter
  (design §11.3).
- **Last completion** and **last reply:** the latest completion of any
  cycle QEMU has forwarded, and the completion of the latest REPLY. Every
  time rule counts from one of them (`vme-remote.rst` *Time rules*).
- **Credit:** how many input-FIFO writes QEMU may *post*, that is send
  without waiting for a reply, before its next synchronous frame. cm2
  grants it in every reply (design §10.2).
- **Hold:** the 600MP interface's pause of the guest CPU until the virtual
  clock reaches a cycle's completion (section 6.3).
- **BQL:** QEMU's global lock, which vme-remote keeps through every frame
  (section 6.4).
- **Link:** vme-remote's flag that a frame is in flight (section 6.4).
- **PAUSE** and **PAUSABLE:** a reply flag by which cm2 asks QEMU to stop
  the virtual machine at a yield, and the yield flag by which QEMU says
  that it can stop there without running another instruction
  (section 6.4).
- **RESUME:** the HELLO flag by which QEMU says that it goes on from the
  delivery point of a paired snapshot (section 6.4; `vme-remote.rst`
  *Resuming*).
- **Disconnected image:** the register values of a FEBI whose CM side is
  disconnected. cm2 hands them to QEMU when the session starts, and
  vme-remote answers from them once the exchange has ended (section 5.2;
  `vme-remote.rst` *The disconnected image*).
- **Detach:** vme-remote's end of forwarding, on its own initiative, after
  an invalid reply or a lost channel (section 6.4).
- **Plan gates:** the decision points of `plan.md` that this document
  names: FE chose this route, G2a and G2b check cold boot (section 11.4),
  and FR checks QEMU's responsiveness (section 12.3).

### 1.4 What it builds on

This design reuses:

- from QEMU: the sun4m machine and its interrupt controller
  (`hw/intc/slavio_intctl.c`), instruction counting (`-icount`), virtual
  clock timers, CPU work items, bottom halves, `qemu-img`, the socket
  character device on an inherited descriptor, which vme-remote reads
  and writes synchronously as the TPM emulator backend does with its
  control channel (`chardev/char-socket.c`,
  `backends/tpm/tpm_emulator.c`; section 6.4), the qtest accelerator for
  vme-remote's upstream test (section 11.5), and the MXCC fix of
  cm2-qemu's commit 1 (section 15);
- from OpenBIOS: the source in the pinned QEMU release, for the patched
  firmware, and QEMU's bundled build, unmodified, with the NVRAM script
  of `research/qemu/nvramrc-600mp.sh` (section 6.13);
- from cm2: the FEBI model (design §9.1), the event queue and its delivery
  rule (design §11.2), the resource budget (design §2.4), the fast-path
  registry (design §12.1), the SHA-256 implementation, the
  configuration parser with its canonical text and hash (design §§1.3,
  9.4), the machine snapshot (`design-snapshot.md`), and the platform
  layer (design §2.1);
- from Ruby's standard library, for the launcher: `Process.spawn` with an
  argument vector and an exact descriptor map, `UNIXSocket.pair`,
  `File#flock`, `IO.select`, `Signal.trap`, `Process.waitpid`,
  `Digest::SHA256`, `OpenSSL::HMAC` and `JSON`, whose behaviors the
  launcher relies on were checked on the primary host (host measurements
  §10; section 6.8);
- from the research record: the measured installation answers, the console
  quirks, the kernel build procedure, the driver's major number and the
  driver's background accesses (research-methods §6; research survey §10
  to §12).

The research tools in `research/qemu/` (research-methods §6) are the
evidence behind those findings and keep their own protocol; nothing in the
product uses them.

### 1.5 Scope

The user-mode route's open decisions (design §10.4, §10.5: the evidence for
a V7 CPU, the `ld.so` replacement, the test-program format) are decided
only if that fallback is ever built, and this document does not decide
them. The contract's implementation (section 6.5) is shared by both routes.

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| F1 | Unmodified SunOS 4.1.4 with the Thinking Machines driver built into its kernel runs on QEMU's SS-600MP model and reaches cm2's FEBI model over a modeled VME bus: probe, attach, reset, interrupts, and `mmap` of the registers into user processes. |
| F2 | The contract of design §10.2: time-stamped accesses whose replies carry completion times bounded by the bus timer, yields one quantum after the last reply, delivery points, posting within cm2's credit, identity, pausing at a delivery point for paired snapshots, and recording. |
| F3 | The FEBI's VME interrupts reach the guest whenever an enabled latched condition sets, also while the guest makes no FEBI access, and the interrupt acknowledge cycle returns the requesting unit's vector. Polling and interrupts are both real paths: after starting the sequencer `coldboot-paris` reads HSTAT about 8,050 times in 0.14 s, and only if the input FIFO has not shown ready does it clear the latched condition, enable the input-FIFO-ready interrupt and wait without touching the FEBI; the driver's interrupt handler reads HSTAT before it reports the FIFO ready (research survey §11). The FEBI model therefore keeps HSTAT's FIFO bits and the latched conditions faithful (`design-febi.md`), and the front end carries both. |
| F4 | The 600MP VME interface behaves as documented where the guest can observe it: address spaces and address modifiers, data widths, bus timeout, synchronous read errors, asynchronous write errors through its fault registers and level 15, interrupt levels and acknowledge cycles, bus reset. |
| F5 | The `cm2-launcher` starts QEMU and `cm2-emu` and connects them, from one launcher configuration that holds the CM-2's settings and the front end's. QEMU runs from an argument vector the launcher builds, and the front end's identity is that vector with every input file named by its hash (design §1.3). `cm2-emu` takes the CM-2's settings as flags, serves any client of the vme-remote protocol over felink and its control channel, and knows nothing about QEMU (design D30). |
| F6 | A tool builds a guest disk image, unattended, from the user's SunOS CD and Thinking Machines files: SunOS, the kernel with the driver, the runtime, and the CM configuration files generated from the cm2 configuration. The image boots like an original front end. |
| F7 | Files move into and out of the guest without a network. |
| F8 | Tests drive guest programs over the console and check results end to end, with nothing in the image that runs a test by itself. |
| F9 | A user runs an interactive session on a persistent disk, with the console on the terminal. |
| F10 | A recording replays into cm2 without QEMU (`cm2-emu replay`), and replay names the first divergence. |
| F11 | The guest's time-of-day clock starts at a fixed time for repeatable runs and never goes backwards for a persistent disk. |
| F12 | A failure on either side does not lose guest data. After a modeled stop, a protocol error or a lost channel the FEBI stays on the bus with its CM side disconnected, QEMU keeps running, and the guest can sync and halt. That the guest gets through is an inference from the driver (research survey §11) that scenarios `stop` and `detach` confirm (section 11.4). |
| F13 | On request (`-N`), programs in the guest open TCP connections to the host, so that X clients draw on an X server there; without the request the guest has no network path. |
| F14 | The front end runs at its machine's speed: the launcher's entry for the machine that the configuration names gives the CPU and the instruction time, 64 ns for the SS-600MP. Every recording holds the instruction time its front end reported, and a restored run resumes only at the rate it was saved with. |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| N1 | Determinism: cm2's results are a function of its configuration, inputs, cost model and the access stream (design §11.1), time stamps included. |
| N2 | Security: the vme-remote protocol's frames, the control channel's requests, its configuration, whether a file or flags, recordings and machine snapshots are untrusted input to `cm2-emu`; launcher configurations, manifests, session files, paired snapshots, guest disk images, QMP messages, `cm2-emu`'s reports, the front-panel viewer's URL line, the exchange disk read back from a guest, and console output are untrusted input to the launcher and its tools (design §2.4). QEMU gets hygiene, not isolation (design §10.3). |
| N3 | Performance: one synchronous access costs one round trip, a median of 5 to 9 us on the primary host (research survey §10); cm2's codec and session add at most 1 us (budget); the driver's background polling and the yields cost at most 2% of host time while the guest runs at real-time speed (estimate, section 12). QEMU waits for each frame, so the console and the monitor answer within 100 ms (budget, and plan gate FR, section 12.3), except while `cm2-emu` writes its half of a paired snapshot the user asked for (section 12.3). |
| N4 | Portability: Apple Silicon macOS is primary; the Linux port is mechanical. Platform specifics stay in `src/platform/` (design §2.1) and, in the launcher, in one Ruby module (section 13). |
| N5 | Upstream fit: QEMU and OpenBIOS changes that make sense without cm2, `vme-remote` and its protocol's specification among them, follow those projects' conventions, carry their own tests, and mention no cm2 concept. |
| N6 | Licensing: no QEMU or OpenBIOS code enters cm2 and cm2 is never linked into QEMU (design §10.3); no proprietary material enters cm2's own tree or cm2-qemu (design §2.3). |
| N7 | Readability: the code meets the readability standard of [style.md](style.md#readability-standard). |

### 2.3 Non-goals

- Confining the QEMU process (design §10.3).
- The 600MP's VME slave port, through which VME masters reach memory, and
  its I/O cache. The FEBI is modeled as a slave; if `design-febi.md` finds
  that it masters the bus, the protocol gains master cycles (section 8.1).
- VME block transfers, 64-bit transfers, A64 addressing and bus-locked
  read-modify-write cycles. The 600MP's master port moves at most 4 bytes
  per cycle and never generates block transfers [VMEIG p. 15], and the
  FEBI's registers are 32-bit words reached by single loads and stores
  (manual §10.1, §10.2).
- More than one guest CPU: instruction counting counts all CPUs on one
  clock (design §10.3), and vme-remote refuses to start with more than one
  (section 6.4).
- A network beyond the optional one of section 6.14: connections into
  the guest, a route from the guest beyond the host, network file
  systems and name service for the guest, and moving files over the
  network, which the exchange disk does (F7).
- Starting the CM timesharing daemons in the image. Exclusive-mode attach
  and cold boot need none (research survey §11).
- Bit-identical images from two builds. An image is identified by its own
  hash (section 6.9).
- Compatibility across major versions of the vme-remote protocol: a
  server refuses a client of a major it does not speak, at HELLO
  (section 8.1).
- A compatibility promise for the control channel, or for the output of
  `cm2-emu config`, across builds. Each starts with a version line
  whose form never changes, and a launcher refuses a `cm2-emu` whose
  version line names another version (section 8.1); a program that
  drives `cm2-emu` speaks the version that build speaks.
- Setting the guest's time of day from inside the guest (`date`). It breaks
  the clock lineage (section 6.7), and the user-facing documentation says
  so.

## 3. Design overview

### 3.1 The core idea

Four ideas carry the design.

**The machine is a device, and another program runs the front end.** A
real CM-2 served whatever front end spoke to its FEBI. `cm2-emu` is such
a device: it holds the machine, serves the FEBI over felink on a
descriptor it inherits, and keeps a control channel of one-line requests
and reports with the program that started it. Through that channel the
program ends the run, asks for a snapshot at a delivery point and asks
whether any felink byte has arrived since; it learns the run's progress,
its end and the facts a result reports (section 5.9). `cm2-emu` knows
nothing about QEMU, SunOS, images, sessions, the guest clock, QMP, the
per-user key or the front-panel viewer's process; it takes the CM-2's
settings from its command line, and with `-P` writes the lights to one
more descriptor it inherits. The `cm2-launcher`, in Ruby, is the program
that runs the full-system front end: it reads one launcher
configuration, starts QEMU, `cm2-emu` and, with `-P`, the viewer, with
the settings each needs, connects them and keeps everything QEMU and the
guest need (sections 5.7, 6.8). A native front end or a test harness
plugs into the same two channels (design D30).

**The contract has one implementation.** Design §10.2 defines what every
front end gives cm2. cm2 implements it once, as a funnel in
`src/frontend/`: `fe_access()` takes a time-stamped FEBI access and returns
its reply, `fe_yield()` takes a yield. The funnel checks time order and
the quantum bound, advances the machine to the stamp, performs the access
through the FEBI model's register accessors with the bus timer's deadline,
collects the interrupt-request state at the completion time, and writes
the recording.
The full-system route's session, the user-mode route and replay are
adapters that call it; the native API's register calls (design §9.3) are a
thin wrapper over it with the stamp set to the machine's current time. So
there is one definition of what a front-end access does, in the same sense
that the nanoinstruction interface is the one definition of what the array
does (design §4.1).

**QEMU models a timed VME bus and nothing more.** Every VME cycle has a
start time and a completion time. The bus serializes cycles: one starts no
earlier than the previous one completed. The 600MP's VME interface turns
CPU loads and stores in the VME physical spaces into cycles, and holds the
CPU until a read completes or until its one-deep write buffer accepts a
write (decision Q1, section 17.2). A slave computes each cycle's
completion. The forwarding slave, `vme-remote`, computes it by asking cm2:
it sends the cycle as a frame of the vme-remote protocol and takes the
completion from the reply. QEMU's virtual clock runs on instruction
counting, so the stamps and the holds are exact.

**Interrupt state rides on replies.** Every reply carries the levels on
which the FEBI requests an interrupt at the reply's completion time.
vme-remote applies them at that time. A guest that makes no FEBI access
still meets delivery points, because vme-remote yields one quantum of
virtual time after the last reply. Interrupts therefore reach the
guest at the first delivery point at or after the time the machine raised
them (design §11.2), and in a total order with the replies, without any
message cm2 sends on its own.

### 3.2 Diagram

```text
                    cm2-launcher (Ruby, tools/frontend/cm2-launcher)
     the launcher configuration, argument vector and identity, images
     and manifests, sessions and the guest clock, the per-user key, QMP
     and paired snapshots, the guest's configuration files, the panel's
     viewer, the result file
          |        ^                                 |        ^
    spawn |        | QMP, fd 5    spawn, -s settings |        | control,
          v        v (-O, restore)                   v        v fd 4
  QEMU process (cm2-qemu, GPL-2.0)            |  cm2-emu (BSD-2-Clause)
                                              |
  SunOS 4.1.4, the TMC driver, TMC programs   |
       |  loads and stores to PA 0xA-0xD      |
  [SPARC CPU] instruction-counted clock       |
       |                 ^ hold until time    |
  [sun4m-vme] the 600MP's VME interface:      |
    space decode, address modifier, write     |
    buffer, VFSR/VFAR, IACK register,         |
    IRQ1-7 -> interrupt controller            |
       |  VMEAccess {stamp, am, addr, ...}    |
  [vme-bus] cycles serialized, bus timer,     |
    IACK daisy chain, IRQ1-7 wired-OR         |
       |                                      |
  [vme-remote] window, quantum yields,  <=====|=====> [felink] codec, session:
    interrupt levels at completion,  frames,  |     (am, address) <->
    disconnected image after a stop  socket   |     (unit, offset); the
    or a detach; a socket chardev    pair,    |     control channel
                                     fd 3     |            |
                                              |   [frontend] fe_access(),
                                              |     fe_yield(): time order
                                              |     and bounds, bus timer,
                                              |     delivery, stop,
                                              |     recording <-> replay
                                              |            |
                                              |   [febi] register block, Nexus
                                              |            |
                                              |   [seq] sequencer -> array,
                                              |     router ...
```

### 3.3 Data flow

**A run.** The launcher reads its launcher configuration, checks its
inputs (the image's manifest, tag and hash, the firmware's entry in its
table of known firmware, the session and its lock), creates the run
directory and the disk QEMU writes, and spawns `cm2-emu serve` with the
configuration's CM-2 settings as `-s` flags, one end of the felink
socket pair as descriptor 3 and one end of the control channel as
descriptor 4. The machine builds itself from those settings and reports
`ready`; only then does the launcher spawn QEMU, with the felink pair's
other end as its descriptor 3, on which QEMU opens a socket character
device for vme-remote. vme-remote sends HELLO when QEMU creates it, and
the session answers. With `-P` the launcher has also spawned the
front-panel viewer, to which `cm2-emu` writes the lights
(`design-panel.md` §6.9).
While the guest runs, the machine reports the front end's clock once per
interval of virtual time that the launcher configuration sets, and the
launcher keeps the session's clock ahead of it. When QEMU exits it sends
BYE; the machine reports the run's end, with BYE's clock, the stop if
there was one and the control store's hash, and exits; the launcher
reaps every child, writes the result file and updates the session
(sections 5.5, 5.9, 6.7, 6.8).

**A read.** A guest load reaches physical address 0xD_FF80_0000, the FEBI
CSR of unit 0.

1. `sun4m-vme` decodes the address: space 0xD is supervisor data with
   32-bit data, and 0xFF800000 lies in the A24 window, so the cycle has
   address modifier 0x3D and VME address 0x800000 (section 6.2).
2. It calls `vme_bus_access()`. The bus sets the cycle's start to the
   later of QEMU's virtual clock and the previous cycle's completion,
   advances every slave to that start (vme-remote sends any yield due by
   then and applies the interrupt levels due by then), and finds the slave
   whose window holds (0x3D, 0x800000): vme-remote.
3. vme-remote sends an ACCESS frame (sequence number, start time, read,
   width 4, 0x3D, 0x800000) and waits for the reply holding QEMU's global
   lock, so nothing else in QEMU runs until the reply is applied
   (section 6.4).
4. cm2's codec validates the frame; the session translates it to unit 0,
   offset 0x0000 and calls `fe_access()`, which checks that the stamp lies
   within one quantum after the last reply, advances the machine to
   the stamp, reads the CSR with the bus timer's deadline, and returns the
   data, the completion time and the interrupt levels at that time. The
   funnel records the access and the reply; the session sends a REPLY
   frame.
5. vme-remote validates the reply, schedules the levels for the completion
   time and re-arms its yield timer. The bus records the completion. The
   interface pauses the CPU until the completion time and returns the
   data; the load finishes, and the guest's next instruction runs at the
   completion time.

**An interrupt.** The machine sets an enabled latched condition on unit 0
at time E; the FEBI model requests VME level 3.

1. At the next delivery point D at or after E (the driver's next CSR read,
   or a yield at most one quantum later) the reply carries level 3.
2. vme-remote asserts IRQ3 on the bus at D; the interface passes it to the
   interrupt controller, which interrupts the CPU at SPARC level 5
   [S4MARCH §6.3].
3. SunOS's handler reads the interrupt-vector register for level 3, which
   runs an acknowledge cycle [S4MARCH §5.6.2]. The bus offers it down the
   daisy chain; vme-remote is requesting level 3, so it forwards the IACK,
   and cm2 returns unit 0's vector (0x83 as the driver programs it,
   research survey §10).
4. The driver's handler clears the condition with a CSR write; the reply
   to that write carries the level released, and vme-remote deasserts IRQ3
   at its completion.

**A yield.** The guest runs without touching the FEBI. One quantum after
the last reply, vme-remote's virtual-clock timer fires between two guest
instructions, and its callback sends YIELD with that time; cm2 advances
the machine to it and replies with the interrupt levels, which vme-remote
applies at once; the timer is re-armed one quantum later.

**A stop.** The machine reaches a modeled stop while serving an access.
cm2 replies DISCONNECT; vme-remote answers that cycle and every later one
from the disconnected image it received at startup, releases its interrupt
levels and sends nothing more but BYE when QEMU exits. The guest sees a
FEBI whose CM side is disconnected and runs on (section 6.4).

### 3.4 Where the pieces live

| Piece | Location | Language |
|---|---|---|
| contract funnel, recording, replay | cm2, `src/frontend/` | C17 |
| felink codec and session, the control channel | cm2, `src/felink/` | C17 |
| the emulator's program `cm2-emu`: `boot`, `serve`, `replay`, `config` (section 7.1) | cm2, `tools/cm2-emu/` | C17 |
| SIGPIPE suppression, the check that an inherited descriptor is a stream socket | cm2, `src/platform/` | C17 |
| the `cm2-launcher`: the launcher configuration, QEMU's argument vector and the front end's identity, images and manifests (`cm2-launcher image-seal`), session directories and their lock, the guest clock, the per-user key, QMP and paired snapshots, the guest configuration generator, the front-panel viewer's spawn, the result file | cm2, `tools/frontend/cm2-launcher` and `tools/frontend/lib/cm2fe/` | Ruby 3.2 or later, standard library only |
| the shipped launcher configurations, one per machine the front end supports (section 5.7) | cm2, `tools/frontend/conf/` | the launcher configuration's syntax |
| image builder `cm2-mkimage`, console harness `cm2-guest`, exchange-disk tool `cm2-xchg`, and their library | cm2, `tools/frontend/` | Ruby 3.2 or later, standard library only |
| scripts that run inside SunOS | cm2, `tools/frontend/guest/` | Bourne shell, the SunOS 4.1.4 `/bin/sh` subset |
| test programs that run inside SunOS, built there | cm2, `tests/data/guest-programs/` | any language the guest builds and runs: K&R C for SunOS's `cc`, CM Fortran, *Lisp, the shell |
| VME bus, test slave, 600MP VME interface, SPARC fault reporting, MMU-bypass ASI accesses, guest clock writes, MXCC fix | cm2-qemu commits 1 to 6, 8 and 9, written for upstream QEMU | C, QEMU's style |
| `vme-remote`, with its qtest, its device page and the protocol's specification, `docs/interop/vme-remote.rst` | cm2-qemu commit 7, written for upstream QEMU and offered as an RFC once changes 5 and 6 are merged (section 15) | C, QEMU's style; reStructuredText |
| the patched OpenBIOS and its build (section 6.13) | cm2-qemu | C, Forth, POSIX `sh` |
| research tools | `research/qemu/` | as they are |

The split follows two rules (design D30; decisions M12 to M14, section
17.2).

- **What the machine needs is in `cm2-emu`, and nothing else is.**
  The test is whether another front end, a native host program or a test
  harness, would need the piece inside the machine. The funnel,
  recordings and replay, the felink server, which any client of the
  vme-remote protocol reaches, the machine snapshot and the
  facts a result reports pass it, and so does the front panel's writer,
  which reads the lights. QEMU's argument vector, the firmware, images,
  manifests, sessions, the guest clock, the per-user key, QMP, paired
  snapshots, the guest's configuration files and the front-panel
  viewer's process do not: each belongs to running QEMU, SunOS or a
  browser view, so each is the launcher's.
- **What parses input for the machine, or touches it, is C17.** That is
  all of `cm2-emu`, which fuzzing and the sanitizers cover with the
  rest of cm2 (design §12.4). What runs the front end is Ruby with only
  its standard library: process control, file layout, line-oriented text
  and pattern matching, which Ruby states briefly and in which it rules
  out memory errors. The launcher holds no machine state. What it makes
  reaches the machine only through `cm2-emu`'s own parsers: its
  command line, the control channel's requests and the machine snapshot
  it extracts from a paired file.

The launcher's parsers read files the user or a guest can change: the
launcher configuration, the manifest, the session file, the paired
snapshot's header, the qcow2 header, QMP messages, `cm2-emu`'s reports
and the front-panel viewer's URL line. Each is a strict
funnel with explicit limits, no recursion and property tests
(sections 5.4, 5.5, 5.7, 5.9; `design-snapshot.md` §6.8;
`design-panel.md` §6.9), and each refuses
with a diagnostic, never an exception. The tools' one parser of
guest-produced data, the exchange-disk reader, is such a funnel too
(section 10.2; decision M9, section 17.2). The builder reads a user's
input file only after its hash matches the recipe's table.

Tests may run programs of their own inside the guest, beside the
Thinking Machines programs and SunOS tools. Their sources are in
`tests/data/guest-programs/`, in any language the guest builds and runs.
A test copies a source into the guest and builds it there with the
guest's own tools, so nothing of it is compiled or run on the host; the
C17 and script rules (design §2.1) cover what runs on the host. Such a
program reaches the machine as any user program does, through SunOS and
Thinking Machines' driver and libraries, and its output is guest text,
which the test compares with exact expected lines. `research/qemu/` keeps the research tools, among them the guest
program `cmopen.c`.

### 3.5 The launcher's structure

The launcher is one command, `tools/frontend/cm2-launcher`, over a library in
`tools/frontend/lib/cm2fe/` that the tools of section 7.3 share. Each
file holds one concern:

| File | What it holds |
|---|---|
| `tools/frontend/cm2-launcher` | the command: its arguments (section 7.1) and the call into `run.rb`, `replay.rb`, `import.rb` or `image_seal.rb`, and nothing else |
| `run.rb` | `cm2-launcher run` and `cm2-launcher restore`: the steps of section 6.8 and of `design-snapshot.md` §6.4, the loop, `end_run` and the one rescue of an unexpected exception |
| `control.rb` | the launcher's end of the control channel: the one writer of requests, the report reader and its table of places (sections 5.9, 6.8) |
| `qmp.rb` | the QMP client (`design-snapshot.md` §§6.8, 7.2) |
| `pair.rb` | the paired file's header, the attempt and the joining (`design-snapshot.md` §§5.8, 6.3 to 6.5, 7.2) |
| `replay.rb` | `cm2-launcher replay`: the paired operand, its temporary copy and the run of `cm2-emu replay` (section 7.1; `design-snapshot.md` §6.7) |
| `config.rb` | the launcher configuration: its reader, its `frontend.` keys and their rules, the machine and the memory checked against `vector.rb`'s table of machines, and the `-s` flags made from its `machine.` keys (section 5.7) |
| `emu.rb` | locating `cm2-emu`, and running `cm2-emu config` and parsing its output (sections 6.8, 7.1) |
| `panel.rb` | the front-panel viewer: its spawn, its URL and its end (`design-panel.md` §6.9) |
| `vector.rb` | the cm2-qemu installation, the table of machines, the table of known firmware, QEMU's argument vector with the guest network's part, its escaping renderer and the identity (sections 5.7, 6.8, 6.13, 6.14, 7.4) |
| `image.rb` | the image directory: the manifest, its tag, the qcow2 header checks, of a disk QEMU is given and of one layer of a backing chain, and the check every launch makes of an image (sections 5.4, 6.8) |
| `image_seal.rb` | `cm2-launcher image-seal`: sealing an image a session made and adopting one made elsewhere (section 7.1) |
| `session.rb` | session directories: their creation, the lock and the session file (sections 5.5, 6.8) |
| `import.rb` | `cm2-launcher session-import`: the copy and the session it makes (section 7.1) |
| `chain.rb` | the backing chain `cm2-launcher session-import` copies: its walk, each level's checks, and the JSON name that hands it to `qemu-img` (section 7.1) |
| `clock.rb` | the guest clock's rules (section 6.7) |
| `result.rb` | the result file (section 5.5) |
| `key.rb` | the per-user key, its checks and its tags (`design-snapshot.md` §§5.6, 6.6, 7.2) |
| `guest_config.rb` | the guest configuration generator (section 6.9) |
| `child.rb` | the signal handlers, their queue and pipe; every spawn the library makes; the wait for a short-lived child (sections 6.8, 10.5) |
| `host.rb` | what differs between hosts: the durable flush and the socket path limit (section 13) |
| `shown.rb` | `Cm2fe.escaped`, the one escape of untrusted bytes for a diagnostic, the result file and the control channel's free text (the backslash and every byte outside printable ASCII as `\xNN`), and the forms built on it: `Cm2fe.shown`, the escape between quotes, the quote escaped too; `shown_path`; and `error_text`, an error's message escaped |
| `files.rb` | the library's file funnels (section 10.4): `Cm2fe::Files.open_input`, the one function that opens a file the launcher reads, without blocking and without taking a controlling terminal, refusing on the open descriptor anything but a regular file within the caller's size limit; `Files.create_exclusive`, the one function that creates a file other than an appended log; `Files.open_append`, which opens, and creates when it is missing, a log that host tools' diagnostics are appended to; and `Files.publish`, which writes a whole file under a temporary name and then gives it its name |
| `console.rb` | `cm2-guest`'s console driver (section 6.10) |
| `xchg.rb` | the exchange disk's writer and strict reader (sections 5.6, 10.2) |
| `payload.rb` | the image builder's payload: which members of the three archives go to the guest, the reader of tape 1's SIMH image, the check of what was taken against the recipe's sizes and hashes, and the layout of the payload directory that `guest/setup.sh` installs from inside the guest (section 6.9) |
| `media.rb` | the image's media: each file's name, size, SHA-256, whether the build needs it, and its download address, the one table `cm2-mkimage` and `cm2-fetch` read (section 6.9) |
| `fetch.rb` | `cm2-fetch`'s check of a file under a medium's name and its download of a medium through `curl` into a temporary file that takes the name only when its bytes match (section 6.9) |

**The control module.** The report reader keeps its facts from the
reports and the requests alone (section 6.8, *Reports*):

```ruby
# control.rb: the launcher's end of the control channel.
module Cm2fe
  module Control
    LINE_MAX = 2048
    WARNINGS_MAX = 64
    # The protocol's words, as section 5.9 lists them.
    REPORTS = %w[cm2-control ready time paused checked ended warning
                 end].freeze
    REQUESTS = %w[pause check end].freeze

    # A report that is malformed or out of its place: a cm2-emu bug.
    # The message holds the line, escaped by Cm2fe.shown.
    class Malformed < StandardError
    end

    # A report the reader passes on: word is a member of REPORTS, and
    # fields are its words, each read by that word's own rule.
    Report = Struct.new(:word, :fields, keyword_init: true)

    class Channel
      # Keep io, the launcher's end; nothing is read before each_report.
      def initialize(io); end

      # Send word, a member of REQUESTS that section 5.9's table allows
      # at this point of the run; pause and check are outstanding until
      # their answer, ended or the channel's end. A write that
      # fails ends the channel as end of file does: io is closed, and
      # nothing is raised.
      def request(word); end

      # Read what io holds without blocking and yield, in order, each
      # whole report that is in its place and still has a consumer: once
      # end has been sent, paused and checked are checked and dropped.
      # Yield :channel_end once, at the first call after the
      # channel has ended by end of file, a failed read or a failed
      # write. Raises Malformed.
      def each_report; end

      def open?; end        # io has not been closed
      def end_sent?; end    # end has gone out: the run is ending
      def ready; end        # ready's CONFIG and T, or nil
      def ended; end        # ended's words, or nil
      def final; end        # end's words, or nil
      def warnings; end     # the warnings held, at most WARNINGS_MAX
    end
  end
end
```

**How the loop routes.** `run.rb` holds at most one `Pair::Attempt` and
one `Pair::Joining` (`design-snapshot.md` §7.2). Each pass of the loop
(section 6.8, *The loop*), after it has reaped children and acted on
signals:

1. calls `Channel#each_report`. `cm2-control`, `ready`, `time`,
   `warning` and `end` change the run's own facts. `paused` creates the
   attempt, and step 3 sends what its `start` returns, the `stop`
   command. `checked` goes to the attempt. `ended` and `:channel_end`
   change the run's facts first and then go to whichever of the two
   exists. Each goes in through `deliver`.
2. has the QMP client yield its whole messages, and before acting on
   each calls `each_report` again, so that every report the machine
   wrote before QEMU made that message comes first (the drain rule,
   `design-snapshot.md` §6.3). A message goes to the joining while one
   runs, else to the attempt while one runs, and is dropped otherwise;
   the client has already matched every reply to the command the
   attempt or the joining sent.
3. sends what `deliver` returned, QMP commands through
   `Qmp::Client#command` and requests through `Channel#request`, prints
   the outcome, if any, forgets an attempt or a joining that has ended,
   and calls `end_run` when the run must end (section 6.8).
4. sends `pause` when a snapshot request is pending, no attempt runs,
   QMP is idle and the run is not ending (`design-snapshot.md` §6.3).

Once `end_run` has been called, the loop routes nothing to an attempt or
a joining (section 6.8, *Ending the run*).

## 4. Invariants

**I1. Time order and bounds.** Every ACCESS and YIELD cm2 receives is
stamped no earlier than the last completion and no later than one quantum
after the last reply, and a YIELD exactly one quantum after the last reply
(`vme-remote.rst` *Time rules* defines both times). Every completion is
at most one bus timeout after its stamp. DETACH and BYE, which end the
exchange, carry QEMU's clock under bounds of their own (`vme-remote.rst`
*DETACH*, *BYE*).

- *Why it holds.* The bus starts every cycle at the later of the clock and
  the previous cycle's completion, which no run puts before vme-remote's
  last completion, and vme-remote stamps a cycle with that start and a
  yield or a reset no earlier than its last completion, through one send
  function (section 6.4). Before every cycle and every bus reset the bus
  calls vme-remote's `advance`, which first sends every yield that falls
  due at or before the cycle's start, and the yield timer's callback sends
  the others at their time, between two guest instructions; so no frame is
  stamped later than one quantum after the last reply, even when the bus
  was busy past the clock, and a yield comes exactly then. The funnel
  computes every completion with the bus timer's deadline (section 6.5).
  Both sides check every bound, so a bug on either side ends the exchange
  instead of making a machine that ran backwards or far ahead.
- *What would break it.* A cycle that bypasses `vme_bus_access()`, a
  frame sent other than through vme-remote's send function, a bus that
  skips `advance`, or a FEBI accessor that ignores its deadline. An
  exchange that outlived a load inside QEMU would, since the load turns
  the clock back; the reset with which every snapshot load begins ends
  the exchange instead, and a cycle that would start before the last
  completion ends it too, as after `xen-load-devices-state`, which loads
  with no reset (section 6.4, *Snapshots and loads*).
- *Check.* Funnel unit tests: a stamp before the last completion, a stamp
  more than one quantum after the last reply and a yield off its time each
  end the run in a protocol error, and a FEBI stall longer than the bus
  timeout completes in TIMEOUT exactly at the deadline. cm2-qemu tests
  `vme-order`, `vme-time-limit`, `remote-advance` and `remote-deadline`
  (a reply beyond the deadline detaches), `remote-bye-bound` (BYE within
  its bounds), `remote-loadvm`, `remote-resume` and `remote-time-limit`,
  and vme-remote's qtest at the end of the time range. The fuzz target
  `fuzz_felink`.

**I2. The guest never runs ahead of a read.** After a read or acknowledge
cycle the CPU executes no guest instruction before the cycle's completion
time.

- *Why it holds.* The interface pauses the CPU in the MMIO handler and
  resumes it from a virtual-clock timer at the completion. A hold never
  changes whether the VM runs: the timer resumes the CPU only while the VM
  runs, and a VM state-change handler re-pauses a held CPU when `cont`
  resumes all CPUs early (section 6.3). An instruction fetch from the
  window is a read too, and no exception: QEMU makes it while it
  translates the instruction, and the block it then runs exits at its
  start, before that instruction, because the CPU is paused (section
  6.3; decision M10, section 17.2). The pause and the re-pause were
  measured (research survey §12); the run-state rule and the fetch case
  were not.
- *What would break it.* A QEMU change to `cpu_pause()`, to the places
  that resume a CPU (section 6.3), to the order of state-change
  notification and CPU resumption, or to when the run state changes
  during a stop; a QEMU change that drops the exit check at the start of a
  block translated from I/O memory (QEMU `accel/tcg/translator.c:72-77`),
  or one that gives such a block `CF_NOIRQ`, for which the check is
  skipped (`translator.c:72`) and which QEMU sets only for an I/O
  recompile, a watchpoint, replay's exception path and an atomic step
  (`accel/tcg/translate-all.c:607`; `accel/tcg/watchpoint.c:105, 135`;
  `accel/tcg/cpu-exec.c:570, 699-700`); a system reset, which discards the
  held instruction (section 6.3).
- *Check.* cm2-qemu tests `hold-gap` (each gap equals the completion delay
  plus the instruction time), `hold-cont` (stop and continue during
  holds, repeated, with no gap shorter than the loop's instruction time)
  and `vme-master-fetch` (section 11.5); they run against every QEMU
  release cm2-qemu is rebased onto.

**I3. Interrupt state changes only at delivery points.** The interrupt
levels vme-remote drives change only at the completion time of a reply, to
the levels that reply carries, or at a detach, to none.

- *Why it holds.* The vme-remote protocol has no frame type that cm2 sends
  unasked, and vme-remote changes its lines in one function, called with a
  reply's levels and completion time or, when it detaches, with no levels.
- *What would break it.* An asynchronous cm2-to-QEMU message.
- *Check.* The codec rejects unknown types (unit test); a recording
  property test: every change of the levels coincides with a reply.

**I4. One definition of an access.** Every FEBI register access, whatever
its source, goes through `fe_access()`, and the recording is written
there.

- *Why it holds.* The FEBI model's register accessors are declared in a
  header private to the funnel (`src/frontend/funnel.c`) and the machine
  code that builds its port (`src/febi/`); routes, the session, replay
  and the native API include only the funnel's header. A check in `make
  check` resolves every include as the compiler does and fails if any
  other file includes the private header.
- *What would break it.* A route calling the FEBI directly.
- *Check.* The include rule in `make check`. Design §15 records the rule
  as a decision, because every route, replay, the native API and tracing
  depend on it.

**I5. Replay equality.** Replaying a recording into a machine built from
the configuration it carries and the cost model it names gives replies
equal in every field to the recorded ones.

- *Why it holds.* The machine is a deterministic function of the access
  stream (design §11.1), and the recording holds every funnel input and
  output: each access, each yield with its pause request and whether it was
  pausable, and in its header the configuration's canonical text, the
  stream's start time, quantum, bus timeout and posting switch (section
  5.3).
- *What would break it.* A funnel input outside the recording, such as
  host time, thread scheduling, or a pause decision taken from something
  the recording does not hold.
- *Check.* Every end-to-end scenario replays its recording (section 11);
  the posted-versus-synchronous differential test (section 11.6).

**I6. The identity is what runs.** QEMU runs with exactly the argument
vector whose identity form the launcher records.

- *Why it holds.* One function builds the vector from two lists of parts.
  The identity form is derived from the machine list by substituting each
  input file's hash; run-local paths and run options are in the run list,
  which the identity omits by construction (section 7.4). The launcher
  hands the launch form to `Process.spawn` as an array, so no shell
  reparses it.
- *What would break it.* An argument appended outside the builder; an
  input file replaced between hashing and QEMU's open, which only the same
  user can do (residual, section 10.6).
- *Check.* Launcher tests on the builder: the identity form equals the
  launch form with substitutions only; every file part is hashed.

**I7. The guest agrees with the model.** The launcher boots an image only
if the manifest's guest-configuration hash equals the hash of the files
that the launcher configuration's machine settings and host name
generate.

- *Why it holds.* At every launch the launcher reads the machine
  settings as `cm2-emu config` prints them, regenerates the files in
  memory and hashes them; the builder installed the files the same
  generator wrote;
  and the manifest carries a tag that only this user's key can make
  (section 5.4; decision M7, section 17.2). The generator reads every
  configuration key through one table, which gives each key either its
  translation into guest files or the reason the guest cannot see it,
  and it refuses a key the table lacks and a value a translation cannot
  map (section 6.9). So a key the machine's configuration gains is
  refused until the generator is taught it, and no key escapes the hash
  by being forgotten.
- *What would break it.* A user editing the CM files inside a persistent
  session. That is allowed: a session's overlay belongs to the user, and
  creating a session says so (section 6.12). A table entry that calls a
  key invisible to the guest when it is not, which the entry's stated
  reason exposes to review.
- *Check.* Launcher tests: change a configuration key the guest files
  depend on, and the launch is refused; change one they do not depend on,
  and it is accepted; every key `cm2-emu config` prints for each test
  configuration has a table entry; a key name the table lacks is refused
  (section 11.2).

**I8. A disk's clock never goes backwards.** Each run starts the guest
clock at or after every time the guest could have written to that disk in
earlier runs.

- *Why it holds.* The high-water mark of section 6.7: before QEMU starts,
  the launcher writes a mark one allowance ahead; `cm2-emu` sends a time
  report once per report interval of the front end's virtual time, at
  most half the allowance, and in each pass of its loop that reads time
  reports the launcher writes the mark one allowance ahead of the last
  of them, and a write that fails ends the run. No step of the loop
  holds a report back for more than
  one bounded piece of work: its one step whose work grows with a file's
  size, a paired snapshot's copy, stops at the first byte on the control
  channel and flushes once, at its end (section 6.8, *The loop*). So
  while the guest runs, the mark on disk leads every time the guest has
  reached; and at a clean end the launcher sets the mark one second past
  QEMU's final virtual clock, which QEMU sends in BYE, less than one
  instruction short of the clock's true value (section 6.4, *BYE*),
  and the machine reports.
- *What would break it.* A guest that sets its own clock (a non-goal,
  section 2.3); a guest that runs on unobserved, after the exchange has
  ended, for longer than the allowance less the report interval, and
  whose QEMU then ends without BYE; a launcher that dies, or stalls in
  one host call for minutes, while its QEMU runs on past the allowance
  (residuals, section 10.6).
- *Check.* End-to-end test `clock` (section 11.4); lineage tests
  (section 11.2).

**I9. `cm2-emu` stays memory-safe whatever its peers send.** Frames
are fixed-size and read into fixed buffers by one codec; control
requests are lines of at most 2,048 bytes read into one fixed buffer by
one parser (section 5.9); every field is validated before use; the
translation to unit and offset is a range check, and the FEBI accessors
reduce offsets by the index rule (design §2.4). Its configuration,
whether a file, `-s` flags or the canonical text a recording or a
snapshot carries, goes through the one configuration parser and its
limits (section 5.7).

- *Check.* Fuzz target `fuzz_felink`, whose inputs drive the control
  channel too, and `fuzz_config`, whose inputs are files and lists of
  settings, under AddressSanitizer and UndefinedBehaviorSanitizer.

**I10. A failure leaves the board present.** No failure on either side
stops QEMU. When `cm2-emu` ends the exchange (a modeled stop, a
protocol error, the launcher's `end`) it replies DISCONNECT or closes its
side of the channel, and when QEMU loses the channel or rejects a reply
it detaches on its own. Either way vme-remote then answers every cycle in
its window from the disconnected image the machine sent at startup, with
no interrupt requested, so a stop and a detach look the same to the
guest. QEMU ends only when the guest powers off, when the user or the
launcher ends it, or when QEMU itself fails.

- *Why it holds.* vme-remote's send function has two outcomes, a valid
  reply or a detach, and a detached device serves only the image
  (section 6.4). The image is the machine's, computed by the FEBI model
  before the guest runs, so a `cm2-emu` that has died has already
  supplied it.
- *Inference:* the guest gets through. The driver treats a FEBI whose
  latched conditions show its HBUS side failing as powered off or
  disconnected and leaves the unit without a host port (research survey
  §11). A bus timeout would be worse: the driver's idle timer reads each
  unit's CSR with a plain load, not a probing one [ARC611 `sys/cm.c`,
  `IdleTimer`, `cm_regs_dirty`], so a timeout there is a kernel data
  fault; and Thinking Machines disabled the VME FEBI illegal-operations
  test on the 4/600 because the VMEbus timeouts it provokes cannot be
  handled safely there (manual §3.4; RN611 p. 13).
- *Check.* Scenarios `stop` and `detach`, both run while `cmattach` holds
  the machine (section 11.4). Nothing else relies on the inference until
  they pass.

**I11. The `vme` node exists exactly when the interface does,** under
either firmware configuration (section 6.13).

- *Why it holds.* The launcher adds the NVRAM script, which creates the
  node, only to the SS-600MP machine list, only when the firmware's entry
  in its table of known firmware says the firmware lacks the node, and
  that machine always creates the interface. The patched firmware creates
  the node only when fw_cfg announces the interface, which the machine
  does when it creates it. So the two configurations are interchangeable:
  the firmware's entry, not a branch of the launcher's code, says which
  one runs.
- *What would break it.* A firmware whose entry misstates whether it has
  the node; the script added to another machine's list.
- *Check.* Launcher test: the script is in the machine list exactly when
  the firmware's entry says it lacks the node. The patched firmware's
  tests on SS-600MP (node present, properties as in section 7.5) and
  SS-10 (node absent).

**I12. cm2's reply time is invisible to the guest.** For a run in which
nothing outside QEMU acts on the machine (no console input, no host I/O
completing, no monitor command that acts on the machine), the
guest-visible behavior, the stream of frames and its stamps included, is
the same whatever host time cm2 takes to answer each frame. The guest
network is such host I/O, so the premise excludes a run with `-N`
(section 6.14).

- *Why it holds.* By construction: vme-remote holds the BQL from a frame's
  stamp to its reply's application and never releases it (section 6.4),
  and everything else in QEMU that changes guest-visible state takes the
  BQL first. During a frame the virtual clock cannot move: the CPU
  executes nothing, and the main loop's warp of an idle CPU's clock runs
  with the BQL held (QEMU `util/main-loop.c:603`). Between frames the
  main loop runs file handlers, which in such a run change nothing the
  guest sees, and timers of the other clocks, which in the launcher's
  configuration change no guest-visible state; under instruction counting
  it runs no timer of the virtual clock's main list, which every device
  timer uses (`util/qemu-timer.c:138-141, 687-699`). So after any delay
  the CPU's thread resumes from the same state at the same virtual time.
- *What would break it.* Releasing the BQL anywhere in the send function's
  call chain; a thread that changes guest-visible state without the BQL,
  such as an I/O thread; a main-loop timer that changes guest-visible
  state. AioContext timers are such timers: the main loop's AioContext
  dispatch runs every clock type of its timer list (QEMU
  `util/aio-posix.c:404, 756`; `util/qemu-timer.c:627-635`), and the
  block layer creates them for QED images' consistency check, on the
  virtual clock (`block/qed.c:370`), and for I/O throttling, on the
  real-time clock or under qtest the virtual one
  (`block/throttle-groups.c:790-793`, `util/throttle.c:208`). The
  launcher configures no I/O thread, no QED image and no throttling
  (section 7.4).
- *Check.* cm2-qemu test `remote-reply-delay`: one workload, run against
  a test server whose replies are a function of the frames alone, once
  with prompt replies and once with some replies delayed by host time
  while the harness queries the monitor, gives identical frame logs,
  stamps included, and identical console transcripts (section 11.5).

**I13. Only the CPU's own accesses make bus cycles.** The 600MP interface
starts a bus cycle, and vme-remote therefore a frame, only for a load, a
store or an instruction fetch that the guest CPU makes through its MMU,
or a load or store it makes through an MMU-bypass ASI (0x21 to 0x2F).
Every other access to the interface's address ranges ends in a bus error
with no side effect.

- *Why it holds.* One predicate, at the top of every MMIO handler of the
  interface, admits only accesses whose transaction attributes are the
  CPU's. QEMU passes every bus master's attributes to the region (QEMU
  `include/exec/memattrs.h`); the CPU's load and store path passes the
  ones its TLB fill stored, all deliberately clear
  (`target/sparc/mmu_helper.c:219`; `accel/tcg/cputlb.c:1950, 2463`),
  and so does its instruction fetch from I/O memory, which takes the same
  load path (section 6.2; `accel/tcg/translator.c:494-502`,
  `accel/tcg/cputlb.c:2869-2872`); its loads and stores through the
  MMU-bypass ASIs pass the same clear attributes (cm2-qemu commit 3,
  `sparc_bypass_attrs` in `target/sparc/ldst_helper.c`); every other
  master in the SS-600MP
  model leaves them unspecified or marks itself a debugger (section
  6.2). A master that does not identify itself is refused, so the
  predicate fails closed. Under the qtest
  accelerator, which executes no guest code, every access but a debugger's
  stands for the CPU's. The hardware agrees: DVMA cannot reach VME space
  [S4MARCH §10.4; S4MPG §1.1].
- *What would break it.* A master in the SS-600MP model that passes
  specified attributes without being the CPU; a SPARC TLB fill that stops
  specifying them, after which no access makes a cycle and every test
  fails at once.
- *Check.* cm2-qemu test `vme-master` (section 11.5): DMA by the SCSI and
  Ethernet controllers mapped onto the window, a page-table walk through
  the window, and the monitor's `x`, `xp` and `pmemsave` make no frame,
  and QEMU keeps running; a jump into the window makes fetch
  cycles (`vme-master-fetch`). The qtests make cycles from qtest's
  accesses. Loads and stores through ASI 0x2D make their cycles, and
  those through ASI 0x2F reach the interface's control register
  (`vme-master-bypass`).

**I14. The control channel changes the stream only through recorded
inputs.** What the program that runs `cm2-emu` sends can change the
stream of frames in two ways and no other: a `pause` request makes a
later pausable yield's reply carry PAUSE, and that YIELD's record holds
the request; an `end` request ends the run, and END records it. A
`check` only reads. Reports are written, never read back.

- *Why it holds.* One function parses each request and maps its verb to
  one of three session actions (section 5.9). The session reads the
  control channel only between frames, so a request never lands inside
  one. Each action that changes the stream reaches the funnel only
  through `fe_yield()`'s pause parameter or `fe_end()`, which record
  what they change (sections 5.3, 6.5). When a request arrives decides
  which yield it reaches, and the recording holds that decision, so
  replay needs no control channel (invariant I5). A restored stream
  begins at its resuming HELLO, through `fe_begin_restored()`, and no
  request takes part (section 6.5).
- *What would break it.* A request that reaches the machine or a reply
  through any other path, such as one that sets a register or changes a
  credit.
- *Check.* Session tests drive each request between frames and replay
  the recording (section 11.2); firmware test `fw-interrupt` and the
  snapshot scenarios replay theirs (section 11.3; `design-snapshot.md`
  §11.5); `fuzz_felink` mixes control bytes into its inputs (section
  11.6).

**I15. A configuration has one name, whatever form gives it.** For the
same CM-2 settings, `cm2-emu` builds the same configuration, with the
same canonical text and the same configuration hash, whether a file
gives them (`-c`), `-s` flags give them in any order, or the canonical
text that a recording or a machine snapshot carries gives them; and the
text names the CM-2's settings alone.

- *Why it holds.* By construction. Every form reaches one parser, which
  applies each entry by the same rules (a known key, set once, a value
  of that key's form) and then the same check for missing keys and the
  same cross-field rules (section 5.7; design §9.4). `cm2_config_format()`
  renders the canonical text from the parsed configuration alone, so the
  input's form, order, comments and spacing leave no trace in it, and the
  hash is its SHA-256 (design §1.3). The key table holds the CM-2's keys
  and no other; the front end's settings are the launcher
  configuration's `frontend.` keys, which the launcher never passes to
  `cm2-emu` (section 5.7).
- *What would break it.* A second parser for the flags or for the
  carried text; a default for a missing key; a front-end key in the key
  table; a launcher that renders the canonical text itself.
- *Check.* A property test over random valid configurations: each,
  written as a file with its lines shuffled and comments and blank lines
  added, and as `-s` flags in shuffled order, parses to configurations
  with equal canonical texts and hashes, and the canonical text parses
  back to the same configuration. `fuzz_config` drives both forms. A
  launcher test checks that the hash in `ready` is the one `cm2-emu
  config` printed for the same flags (sections 11.2, 11.6).

**I16. The guest network is an attachment, not part of the machine.**
Whether a run has the guest network (`-N`) changes nothing that names
the machine or the front end, and no paired snapshot holds its state:
the configuration hash, the identity, the guest-configuration hash and
the recording's header are the same with it and without it, and every
paired snapshot restores with it or without it.

- *Why it holds.* By construction. `-N` adds one part to the run
  list, which the identity omits (section 7.4). The generator takes no
  input from a run's flags, so the guest's files are the same for every
  run (section 6.9). `cm2-emu` is never told (design D30). And `-O`
  with `-N` is refused when the arguments are checked, so no QEMU that
  has the network writes a paired snapshot's migration stream, and no
  stream holds slirp's section, which a QEMU without the network would
  refuse (section 6.14).
- *What would break it.* A network part in the machine list; a
  generated guest file that depends on `-N`; a way to take a paired
  snapshot that skips the argument check.
- *Check.* Launcher tests (section 11.2): the identity forms with and
  without `-N` are equal and the launch forms differ only in the
  network's part; `-O` with `-N` is refused, by `cm2-launcher run` and by
  `cm2-launcher restore`, before anything is spawned; the guest files' hash is
  the same either way. Scenario `network` restores a snapshot taken
  without the network with `-N` and reaches the host (section 11.4).

## 5. Data model

### 5.1 Contract types

The funnel's types follow cm2's style guide (`_t` typedefs,
[style.md](style.md)). They are route-independent: a unit and an offset,
never a VME address.

```c
/*
 * The kinds of access a front end makes (design §10.2).  A bus reset is
 * an access too: it reaches every unit at one time, and its place in the
 * stream matters.
 */
typedef enum fe_kind {
	FE_READ = 1,		/* register read */
	FE_WRITE = 2,		/* register write */
	FE_IACK = 3,		/* interrupt acknowledge at one level */
	FE_RESET = 4		/* bus reset */
} fe_kind_t;

typedef enum fe_status {
	FE_OK = 0,		/* completed; data valid for READ and IACK */
	FE_BERR = 1,		/* a unit signalled a bus error */
	FE_TIMEOUT = 2,		/* not answered by stamp + bus timeout */
	FE_PASS = 3,		/* IACK only: no unit requests this level */
	FE_DISCONNECT = 4	/* the run has ended: nothing was performed */
} fe_status_t;

/* Why a run ended; the values are the recording's END reasons. */
typedef enum fe_end {
	FE_END_EXIT = 1,		/* the front end exited, with BYE */
	FE_END_STOP = 2,		/* a modeled stop (design §1.2) */
	FE_END_PROTOCOL_ERROR = 3,	/* malformed frame or contract breach */
	FE_END_DETACHED = 4,		/* the front end rejected a reply */
	FE_END_INTERRUPTED = 5,		/* "end", or end of file, on control */
	FE_END_LOST = 6			/* end of file without BYE */
} fe_end_t;

/* Which route produced a stream; the values are the recording header's. */
typedef enum fe_route {
	FE_ROUTE_FULL_SYSTEM = 1,	/* full-system front end over felink */
	FE_ROUTE_USER_MODE = 2,		/* the user-mode route (design §10.4) */
	FE_ROUTE_NATIVE_API = 3		/* the native API (design §9.3) */
} fe_route_t;

typedef struct fe_access {
	uint64_t	stamp_ns;	/* front-end time at which it starts */
	fe_kind_t	kind;
	uint8_t		width;		/* 1, 2 or 4; 1 for IACK; 0 for RESET */
	uint8_t		unit;		/* FEBI unit (READ, WRITE) */
	uint8_t		level;		/* 1 to 7 (IACK) */
	bool		posted;		/* WRITE not awaited (design §10.2) */
	uint32_t	offset;		/* offset in the unit's 64 KB block */
	uint32_t	data;		/* WRITE data, zero-extended */
} fe_access_t;

typedef struct fe_reply {
	uint64_t	completion_ns;	/* from stamp_ns (6.5, step 7) */
	fe_status_t	status;
	uint32_t	data;		/* READ data or vector, zero-extended */
	uint8_t		irq_levels;	/* bit L-1: a unit requests level L */
	uint32_t	credit;		/* FIFO writes it may post next */
	bool		pause;		/* yields only: stop at this point */
} fe_reply_t;

/*
 * One stream of accesses as the funnel checks it, set once before the
 * first access and written into the recording's header.
 */
typedef struct fe_stream {
	uint64_t	start_ns;	/* initial last completion and reply */
	uint64_t	quantum_ns;	/* 0: no quantum rule (native API) */
	uint64_t	bus_timeout_ns;	/* 0: no bus timer (native API) */
	uint32_t	instruction_ns;	/* front end's; 0: counts none (5.7) */
	fe_route_t	route;		/* the route that produces the stream */
	bool		posting;	/* posted writes allowed (minor 1) */
} fe_stream_t;
```

`unit` and `offset` index the FEBI model's register blocks; the FEBI model
reduces them by the index rule (design §2.4). The units are FEBI windows
of the one front end: unit u answers at `febi-vme-base` plus 65,536 × u
(design §9.4), each unit has one posting window (section 5.2), and every
unit's accesses arrive in the one access stream, so the access cut orders
them like any others (`design-partitions.md` §6.13). A posted write gets
no reply on the wire; `fe_access()` still returns one, with
`completion_ns` equal to the stamp, because a posted write within the
credit completes at its stamp (design §10.2). Once the run has ended,
every access and yield returns `FE_DISCONNECT` with `completion_ns` equal
to the stamp (section 6.5). The native API runs a stream with no
quantum, no bus timer, no instruction time and posting off, because its
stamps are the machine's own time and none of its calls posts; with no
quantum rule a yield comes at any stamp at or after the last reply, where
the native API's runs and steps deliver it (section 6.5;
`design-sequencer.md` §7.3). `instruction_ns` is data: the funnel checks
no access against it, and the recording's header and a snapshot's
funnel row hold it, so the stream a run records and resumes is the one
the front end announced (sections 5.3, 6.6). The native API's register
calls, `cm2_machine_read()`, `cm2_machine_write()` and
`cm2_machine_issue()`, take a `unit` argument:
one native stream carries every unit, and a unit at or above
`febi-units` is refused with `CM2_ERR_INVALID` before any access
(`design-sequencer.md` §7.3). The route decides one thing in the funnel:
only a full-system stream serves the disconnected image once its run has
ended, so only its end records that selection (section 6.5, *Ending a
run*). A stream restored from a snapshot takes the route that the
snapshot's header names, which is the route of the stream it saved: the
native API for `cm2_machine_save()`'s snapshots and the full-system
route for a paired snapshot's machine half (`design-snapshot.md` §5.4).

### 5.2 The vme-remote protocol

QEMU and `cm2-emu` speak the vme-remote protocol, version 1.1, over
felink, the socket pair between them (section 6.8). Its specification,
cm2-qemu's `docs/interop/vme-remote.rst`, is normative: it gives the frames,
their fields and rules, the time rules, pausing, posting, the
disconnected image, the ways an exchange ends and versioning, and it
names nothing of cm2. In its terms QEMU's `vme-remote` device is the
*client* and `cm2-emu serve` the *server*. This section gives what the
server adds as cm2: how it checks HELLO against the machine, where the
contents of its replies come from, and which part of `cm2-emu` applies
each rule. This document cites the specification's sections by title,
as `vme-remote.rst` *Time rules*, the specification's file name without
its directory.

**One text, one repository.** The specification is reStructuredText, because
QEMU's documentation is (QEMU `docs/conf.py`, `source_suffix`), and it
is licensed GPL-2.0-or-later, the license QEMU gives every file that
names no other (QEMU `LICENSE`, point 2), so that QEMU can carry it as
its documentation; its SPDX line and its copyright line are part of the
text. The text lives only in the cm2-qemu repository, as QEMU's
`docs/interop/vme-remote.rst`, added by the commit that adds
`vme-remote` (section 15, change 7); cm2's tree holds no copy and no
GPL file (design §2.1). cm2's code implements the protocol and does not
derive from the text: no code or table is generated from it. A protocol
change is made to the specification in cm2-qemu first, and `cm2-emu` and
the QEMU device follow it. No other document restates a frame layout:
this document, `design-febi.md` and the code cite the specification.

Keeping the text only in cm2-qemu leaves one text and nothing to keep
equal, and cm2's tree, all BSD-2-Clause, holds no GPL file. A reader of
cm2 reaches the text in the cm2-qemu repository (branch `master`,
`docs/interop/vme-remote.rst`) or in an installation's
`share/cm2-qemu/vme-remote.rst` (section 7.4).

**HELLO against the machine.** The session accepts a HELLO only if it
describes the machine that `cm2-emu serve` built:

| HELLO field | The session accepts | Source |
|---|---|---|
| flags | without `-r`, zero; with `-r`, RESUME and no other | `vme-remote.rst` *Versioning*, *Resuming* |
| `instruction_ns` | without `-r`, any value, which the stream and the recording's header then hold; with `-r`, the restored stream's | section 6.6; decisions M15 and M24, section 17.2 |
| `am_mask` | the one bit that `febi-vme-am` names, 61 (0x3D) | design §9.4; decision Q4, section 17.2 |
| `base`, `size` | the configured units' window: `febi-vme-base`, and 65,536 × `febi-units` | design §9.4 |
| `bus_timeout_ns` | the period that `cm2-emu serve -E` names | section 7.1 |
| `quantum_ns` | the cost model's quantum | `design-timing.md` |
| `start_ns` | without `-r`, any value the specification allows; with `-r`, the restored delivery point's time, which `ready` reports | `vme-remote.rst` *Resuming*; `design-snapshot.md` §6.5 |
| `version` | any: the specification lets no server refuse it | `vme-remote.rst` *Validation* |

A HELLO of another major gets status 1. Any other difference gets
status 2 with the offset of the first field, in offset order, that
differs, and the session's `ended not-begun` names that field and both
values (section 5.9). `cm2-emu config` prints the values the program
that runs QEMU must give it so that HELLO matches (section 7.1). A
session started with `-r` also checks the quantum, the bus timeout and
the instruction time against the restored stream (`design-snapshot.md`
§6.5). HELLO's version string, which the codec checks to be printable,
goes into the recording's header (section 5.3).

**What the replies carry.** Everything the session sends comes from the
machine:

- the interrupt levels are the FEBI's requests at the reply's time, one
  level per unit from its CSR, latched conditions and enables
  (`design-febi.md`);
- a REPLY's status, data and completion are the funnel's (section 6.5).
  TIMEOUT completes exactly `bus_timeout_ns` after the stamp because
  the 600MP's master port aborts a cycle that long after it starts,
  whichever slave is addressed [VMEIG p. 8; VMEC1 §2.3.3]. DISCONNECT
  means that the run has ended (section 6.5, *How a session ends*);
- the disconnected image is the FEBI as the guest sees it when its CM
  side is disconnected: the register block answers, every HBUS-side
  condition reads as failed, and no interrupt is requested.
  `design-febi.md` §10.2 defines the values from the FEBI model, as a
  function of the configuration, with entries that mask offsets within
  a 64 KB block, so the same entries answer in every unit's block. The
  specification's lane rule, the lowest address on D31-D24, is the
  connected reads' own (`design-febi.md` §5.1, §10.2);
- the posting windows and the credit come from the FEBI model, below.

**Posting (minor 1).** Each unit's input FIFO register and its 1 KB
decode window (manual §10.2), offsets 0x4000 to 0x43FF of the unit's
block (`design-febi.md` §6.5), are that unit's one posting window, and a
configuration has at most four units (design §9.4), so the
specification's eight entries always suffice. The session has one credit
for all its windows: the least of the units' credits, each computed by
`design-febi.md` §6.5's rule, its unit's admission, then its capacity
(`design-partitions.md` §6.13). Under minor 0, or with posting switched
off (the fast path `fe-posting` of the registry, design §12.1, which
`-F` and `-n fe-posting` turn off), the session sends no window and
every credit is zero, which is the contract's synchronous case (design
§10.2). Both are the funnel's to apply: the session begins the stream
with posting off in either case, and the funnel then reports zero credit
and refuses every posted write, while the FEBI computes its credit the
same way in every stream (`design-febi.md` §6.5). The specification
posts only 4-byte writes, as the FEBI does, where narrow cycles do not
post (`design-febi.md` §6.5), and the funnel treats a narrow posted
write as a breach. Posting goes no further than input-FIFO writes
(decision Q2, section 17.2).

**Time range.** The specification keeps every stamp, `start_ns` and
BYE's `final_ns` below 2^62 and the quantum and the bus timeout at most
2^60, so a stamp plus a quantum plus a bus timeout stays below 2^63
(`vme-remote.rst` *Frames*); the codec treats a time field outside its
rule as malformed. The funnel keeps a bound of its own (section 6.5): a
stamp is a breach when a time derived from it could pass 2^63 - 1,
whether its bus-timer deadline, the next yield's time after its
completion, or a time the FEBI adds to it, at most the cost model's
reach, 1,000,000 ns in cost model version 1 (`design-timing.md` §6.10).
A stream the codec accepts never trips that bound, which stays as the
funnel's own guard for every caller, the native API and replay included.
So every completion cm2 sends is one QEMU can represent, and a time plus
a quantum, a bus timeout or the reach never wraps 64 bits. The cost
model names the same bound `CM2_TIME_MAX_NS` and refuses any stamp above
it (`design-timing.md` §5.1, §6.1), so the front end and the cost model
share one time range, and every time the FEBI derives from a stamp lies
in it (`design-timing.md` §6.6).

**BYE.** A BYE outside its bounds (`vme-remote.rst` *BYE*) is a
contract breach: it ends the run with PROTOCOL_ERROR if the run had not
ended, and the machine reports the clock unclean, so a bad clock never
reaches the session's high-water mark (sections 5.9, 6.7). The guest
clock's 2038 limit is the launcher's to apply, because only the
launcher knows the clock base (section 6.7, rule 4).

**Where each rule is checked.** cm2's codec checks the framing and each
field's own rule; its session checks HELLO, the sequence number and the
translation to a unit; its funnel checks every rule of the contract:
time order, the quantum bound, the bus timer, posting and the credit
(section 6.5). A failure ends the exchange as the specification's
*Ending the exchange* says: a malformed frame closes felink at once,
and a breach of the contract is answered with DISCONNECT (sections 6.4,
6.5). The protocol's lack of a checksum costs nothing here: felink is a
socket pair private to the two processes, and the kernel copies its
bytes without loss.

### 5.3 Recordings

A recording is the stream that crossed the funnel (design §10.2, item 6):
every input the funnel took and every reply it gave. It is
route-independent, so a user-mode run would produce the same format.

**Header,** 1,248 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | magic `CM2FREC` and a NUL byte |
| 8 | 4 | format version, 3 |
| 12 | 4 | header size, 1,248 |
| 16 | 32 | configuration hash (design §1.3): the SHA-256 of the text at offset 224 |
| 48 | 4 | cost-model version (design §11.3) |
| 52 | 1 | route (`fe_stream_t.route`): 1 full-system, 2 user-mode, 3 native API |
| 53 | 1 | posting (`fe_stream_t.posting`): 1 on, 0 off |
| 54 | 2 | the vme-remote protocol's major version, as the session spoke it; zero when no session drove the stream |
| 56 | 2 | its minor version, the lower of the two sides'; zero when none |
| 58 | 1 | the strict switch (`-I`, design D7): 1 on, 0 off |
| 59 | 1 | reserved, zero |
| 60 | 4 | the front end's instruction time, ns (`fe_stream_t.instruction_ns`), as HELLO reported it; zero for a front end that counts no instructions |
| 64 | 8 | stream start, ns (`fe_stream_t.start_ns`) |
| 72 | 8 | quantum, ns; zero for no quantum rule |
| 80 | 8 | bus timeout, ns; zero for no bus timer |
| 88 | 48 | front-end version string, as in HELLO; zero bytes when none |
| 136 | 32 | SHA-256 of the FEBI EEPROM's initial contents (`design-febi.md` §5.5) |
| 168 | 32 | starting snapshot digest (`design-snapshot.md` §5.5); zero for a stream that starts at power-up |
| 200 | 8 | the run's host-memory limit in bytes (`-M host-memory`, section 7.1); 2^64 − 1, the budget's unset limit, when none was given (design §2.4) |
| 208 | 8 | the run's microcycle limit (`-M microcycles`); 2^64 − 1 when none was given |
| 216 | 8 | the run's trace allowance in bytes (`-M trace-bytes`); 2^64 − 1 when none was given |
| 224 | 1,024 | the configuration's canonical text (section 5.7; `design-snapshot.md` §5.7), 1 to 1,023 bytes, then zero bytes to the field's end |

The first 16 bytes, the magic, the format version and the header size,
keep these offsets in every format version. A reader checks them before
it reads the rest, so a recording of another version is refused by its
version even when it is shorter than this version's header, and is
never called truncated. Every change to the layout of the header or of
a record takes the next format version (section 8.1): a recording of
format version 2, whose bytes 60 to 63 are reserved zeros, is refused
by its version, never read as a stream whose front end counted no
instructions.

The text field ends the header, and `src/frontend/recording.h` asserts
at build time that it holds exactly `CM2_CONFIG_TEXT_MAX` bytes, the
bound of every canonical text (`design-snapshot.md` §7.1), so the field
and the longest text cannot drift apart:

```c
#define FE_RECORD_HEADER_BYTES		1248
#define FE_RECORD_CONFIG_TEXT_OFFSET	224

_Static_assert(FE_RECORD_HEADER_BYTES - FE_RECORD_CONFIG_TEXT_OFFSET ==
    CM2_CONFIG_TEXT_MAX, "the header's text field is one canonical text");
```

The header names what the machine knows: its configuration, which it
carries whole, cost model, initial EEPROM, run parameters and starting
snapshot, and the stream as felink brought it, with the protocol's
version and HELLO's version string. The run parameters are the budget
limits and the strict switch (`fe_run_params_t`, section 7.2).

**The header holds every parameter that changes behaviour, and replay
takes no flag that could.** A parameter of a run either changes what the
run does, and then the header records it and replay builds its machine
from the recorded value alone, or it cannot, by design. The configuration,
the cost model, the budget limits and the strict switch change it: a limit
or the strict switch can stop a run, so a run one of them stopped replays
to the same stop. `-E` is HELLO's bus timer, which the stream in the
header carries, and posting, which HELLO's minor and the `fe-posting`
fast path (`-F`, `-n fe-posting`) decide, is the stream's too. The fast
paths cannot otherwise change what a run does, since each is equal to
the path it replaces (design §1.3), and `-U` changes only the control
channel's reports, which are no part of the stream. So `cm2-emu replay`
takes no `-M`, `-I`, `-E` or `-U`, and no setting that would let a
replay run under rules the run did not have. It takes `-F` and `-n`,
which can make it refuse a recording but never diverge from it: host
memory is charged when the machine is built and differs by engine, so a
recording with a tight host-memory limit can be refused under `-F`; in
replay, `fe-posting` changes nothing, since the recorded stream says
whether it posts. Every value of a limit field is a limit, so no value
of one is malformed, and every value of the instruction time is one a
HELLO can carry; the strict byte is 0 or 1. The header names no QEMU
binary, firmware, image, guest configuration or guest clock base. Those
belong to the front end, and the launcher records them in the result
file beside the recording's path (section 5.5), so a recording reads
the same whichever program drove the machine. The front end's
instruction time is the stream's, as HELLO brought it, so the header
holds it: a record of how fast the front end ran, which tells a run at
64 ns from one at 16 ns. Replay computes nothing from it, since it
takes every stamp from the stream (section 6.6).

The header holds the whole `fe_stream_t`, so replay checks every access
against the same bounds the run used. A stream that
`fe_begin_restored()` began from a snapshot (section 7.2) is recorded
from the snapshot's delivery point: the header names the snapshot by its
digest, its END counts the records since that point, and replay restores
the machine from that snapshot before the first record
(`design-snapshot.md` §6.7). The configuration, the cost-model version
and the initial FEBI EEPROM digest name the machine the stream ran on
(design §1.3), and replay builds that machine from the header alone.
The recording writer renders the configuration's canonical text with
`cm2_config_format()` from the machine's configuration. The reader
treats the text as untrusted: the bytes before the first zero byte, 1
to 1,023 of them, followed by zero bytes only, are parsed by the
configuration parser (section 5.7), and the parsed configuration's
canonical text must equal them byte for byte and its hash must equal
the header's; otherwise the recording is refused as invalid, naming the
rule, before a machine is built. A configuration given to replay with
`-c` or `-s` must have the header's hash, or replay refuses, naming both
hashes. Replay refuses, before the first access, a recording whose
initial EEPROM digest differs from that of the EEPROM input it builds
the machine with, naming both hashes. It builds the machine under the
recorded cost-model version, and refuses a recording whose version this
build does not contain, naming it (design §11.3). The EEPROM's current
bytes and its
pending write are machine state, which snapshots carry and recordings do
not (`design-febi.md` §5.5). `cm2-emu serve` and `cm2-emu
replay` take no EEPROM input and build the machine with the empty log of
`design-febi.md` §5.5;
a caller of the contract API that builds a machine with another input
replays its recordings with that input. The protocol's frames carry no
EEPROM data.

**Records,** 32 bytes each, in funnel order:

| Type | Layout (offset: field) |
|---|---|
| 1 ACCESS | 0: type; 1: flags (bit 0 posted); 2: kind; 3: width; 4: unit; 5: level; 6: reserved u16; 8: offset u32; 12: data u32; 16: stamp_ns u64; 24: reserved u64 |
| 2 REPLY | 0: type; 1: flags (bit 0 pause); 2: status; 3: irq levels; 4: reserved u32; 8: data u32; 12: credit u32; 16: completion_ns u64; 24: reserved u64 |
| 3 YIELD | 0: type; 1: flags (bit 0 pause requested, bit 1 pausable); 2-7: reserved; 8: stamp_ns u64; 16-31: reserved |
| 4 END | 0: type; 1: reason (1 EXIT, 2 STOP, 3 PROTOCOL_ERROR, 4 DETACHED, 5 INTERRUPTED, 6 LOST); 2: reserved u16; 4: stop code u32; 8: records before END u64; 16: last time ns u64; 24: reserved u64 |

END's stop code is design D26's: the subsystem that raised the stop in
bits 31:24, 0xfe for the funnel's own stops (`frontend.h`), and that
subsystem's reason in bits 23:0, 0xffffff for a machine failure, which
ends the run as a stop does (`design-sequencer.md` §7.3, §9). The values
are never renumbered or reused, so a recording names the same stop in
every later build. END and the machine stop record share the code but
not the time: END's last time is the stamp of the request at which the
stream ended, and the record's time is when the machine stopped, so
END's time is never earlier than the record's, and later when a run's
slot stops before the run's target. A synchronous ACCESS and every YIELD
are followed by their REPLY; a posted ACCESS has none. A pause request
is an input, decided outside the stream (`design-snapshot.md`), and so
is whether the front end could stop at that yield, so the YIELD record
carries both and replay feeds them back. An access that ends the run in
a modeled stop is followed directly by END with reason STOP; END's
reasons are the result file's `end` values but two: `launch-failed`, a
session that ended before its stream began and so wrote no END, and
`machine-lost`, which only the launcher can find (section 5.5). END is
last, so a recording's length is 1,248 + 32 × (count + 1) bytes. Records
are fixed-size and every field is validated when read, like a frame of
the protocol; a file that ends without END is reported as truncated
after its last complete record. Recordings of runs that loaded Thinking
Machines microcode contain it, so they stay out of cm2's own tree
(design §2.3); recordings of synthetic runs (section 11.3) are test
fixtures.

**Posted against synchronous.** A recording made with posting on is
compared with a synchronous rerun by replaying it with every posted
write sent synchronously: every ACCESS flagged posted is performed as a
synchronous write that stands in for it, whose reply must have status OK
and a completion equal to its stamp unless the run stopped there, and
that reply is then dropped; every other reply, and END, must equal the
recording in every field. The stand-in is what the posted write was to
the stream in everything but how it reaches the machine. The stream
keeps its posting switch, and the stand-in is checked against the
posting rules and takes a credit as the posted write did (section 6.5,
step 4), so a posted write the plain replay refuses is refused here too.
It is not a delivery point, so it moves the last completion but neither
the last reply nor the credit, and a yield still comes one quantum after
the reply before it, as QEMU's yield timer, which a posted write does
not rearm, sent it. And it draws from the trace allowance the one record
the posted write drew and is recorded as that posted ACCESS, so the
synchronous run stops where the recorded one did and counts the same
records.

**Breaches are not recorded.** An access or yield that breaks the
contract (section 6.5, steps 2 to 4) ends the run with END
PROTOCOL_ERROR and no record of its own. Its fields may break the very
rules every record is validated against, so it could not be replayed
as a record; and a breach is the front end's fault, not machine
behavior, so there is nothing for replay to reproduce but the end,
which it applies from END.

**What replay refuses.** A recording holds only what the funnel writes,
so replay reports as invalid, not as a divergence: a request that breaks
the contract when replayed, in either mode; a REPLY with status
DISCONNECT, since nothing is recorded after the run has ended; an END
whose count is not the number of records before it; and an end found
outside the funnel (EXIT, DETACHED, LOST, INTERRUPTED, PROTOCOL_ERROR)
whose time that end cannot have. The funnel states those times, so one
rule serves the session and replay: EXIT within the bounds of every
frame; DETACHED within them as they stood before the latest reply, the
one the front end rejected; LOST and INTERRUPTED at the last completion;
PROTOCOL_ERROR at any time up to 2^63 - 1, since a breach ends the run at
its own stamp. A modeled stop is never applied from END: the replayed
machine must stop by itself.

### 5.4 Image directory and manifest

An image directory holds what `cm2-mkimage` produced. The directory is
private to the user (mode 0700), because the image holds Thinking Machines
software (design §2.3). Sealing, adopting and every launch refuse an
image directory that is not private, one another user owns or whose
mode grants the group or others any access, with a diagnostic that
names `chmod 700`. They refuse an `image.qcow2` that, by its open
descriptor, another user owns or can write, and one that is a symbolic
link, which the open does not follow: a link could name a file in a
directory others can change. So the image is a file of the checked
directory, and only the same user can change it between its check and
QEMU's open (section 10.6).

| File | Content |
|---|---|
| `image.qcow2` | the guest disk, mode 0444 |
| `manifest` | what the launcher needs to know about the image, below; mode 0444 |
| `build-info` | text for people: the recipe and its version, the guest's host name, the units built into the kernel, the hashes of the SunOS CD and the three archives, of the symbol file, of the firmware and of the QEMU binary, and the QEMU version that built the image; no host path and nothing else about the host that built it, because image directories are shared; mode 0444; no program reads it |
| `paris-ucode.mis` | the symbol file that lies beside the control-store image of the runtime installed in the guest, the CM-2 runtime's, since the guest configuration generator maps only a CM-2 (section 6.9), copied from ARC611, mode 0444: the launcher's default for `-y` (`design-panel.md` §7.4). The manifest does not name it: `cm2-emu` identifies it against the known-file table when it reads it, and checks at run time that it is of the store's build (`design-panel-page.md` §6.6), so a manifest key would add a manifest version for no check of its own. An image directory without it gives the page no names |
| `logs/` | the build's console logs and the guest-side setup log |

The manifest is ASCII text with LF line endings, at most 4 KB. The first
line is `cm2-image 1`; each further line is a key, one space and a value.
Every key below appears exactly once, in this order, and any other line
fails the parse (a format version bump adds keys). `cm2-launcher image-seal`
writes it (section 7.1); the builder never writes a manifest itself.

| Key | Value | Use |
|---|---|---|
| `image-sha256` | 64 lowercase hex digits: the SHA-256 of `image.qcow2` | checked at every launch |
| `guest-config-sha256` | 64 lowercase hex digits: the hash of the generated guest files (section 6.9) | compared at every launch (invariant I7) |
| `guest-clock-end` | decimal seconds since 1970, below 2^31: the image's clock high-water mark (section 6.7) | the clock base of batch runs and of a session's first run |
| `tag` | 64 lowercase hex digits: HMAC-SHA-256 (RFC 2104) under the per-user key (design §2.4) of the label `cm2 image manifest`, one NUL byte, and every byte before this line | checked at every launch, before any other key is believed |

**Trust** (decision M7, section 17.2). An image reaches QEMU's qcow2
parser, which is no more hardened against hostile files than its snapshot
loader, so the launcher boots only images whose manifest carries a tag
made with this user's key, as design §2.4 requires of QEMU snapshots.
An image from elsewhere is refused with a message; `cm2-launcher
image-seal -a` adopts it explicitly, after printing that the image's
contents have not been checked. The tag also makes `guest-clock-end` and the
guest-configuration hash claims that only this user's launcher can have
written.

**The image header.** A qcow2 header can name other files for QEMU to open:
a backing file (header bytes 8 to 19), and an external data file that holds
the guest's clusters, which incompatible feature bit 2 (bytes 72 to 79)
turns on and a header extension of type 0x44415441 names [QEMU
`docs/interop/qcow2.rst`]. QEMU opens a data file named in the header by its
name (QEMU `block/qcow2.c:1749-1760`), so a hostile image could show the
guest any file the user can read. The launcher refuses such an image by
construction, with one check of the header that runs on the bytes it
hashes: reading the
header's fields as big-endian, as the format defines them, it requires the
magic `QFI\xfb`, version 3, a header length of at least 104 bytes, a
backing-file offset and size of zero, and no incompatible feature bit set,
which excludes an external data file. The check runs when an image is
sealed, when one is adopted, and at every launch, in the same read that
hashes the image, so the bytes QEMU is given are bytes that passed it,
within the residual of section 10.6: QEMU opens the image again by its path,
and the same user could replace the file in between. The header's virtual
size (bytes 24 to 31) is the size of every overlay made on the image
(section 6.8). The launcher runs the same check on a session's
`disk.qcow2` at every launch (section 6.8), so the rule covers session
disks too. `cm2-launcher session-import` runs it on the copy it makes, and
on each file of the source's backing chain it runs the layer check, which
admits a backing name and a version 2 header but no external data file
(section 7.1). A version 2 header ends at byte 72, before the feature
bits, which QEMU then takes as zero, so it cannot name a data file (QEMU
`block/qcow2.c:1460-1466`).

The check is the only thing that keeps a backing file out: the vector
names no backing for the image's node or for a blank disk, because in
`-blockdev`'s `key=value` form `backing=null` names a node called `null`
and QEMU refuses the launch (research survey §43).

**The key.** The tag uses the per-user key of design §2.4, the one that
authenticates paired snapshots; `design-snapshot.md` says where the key
lives and how it is created. The launcher's library holds the key and
computes every tag with Ruby's `openssl` extension (section 14). The
rules for manifests:

- `cm2-launcher image-seal`, in both forms, creates the key if it does not
  exist, as taking a paired snapshot does. `cm2-mkimage` creates and
  checks the key in its first step, through the same library, so a build
  never fails at its end for want of a key (section 6.9).
- Every use checks the key as design §2.4 checks it for snapshots: sealing,
  adopting and launching fail with a diagnostic if the key is unreadable,
  or readable or writable by another user. A launch that boots a sealed
  image, and every restore, fails if the key is missing; `cm2-launcher run -O`
  creates a missing key; a run on a blank disk without `-O` reads none.
  No option skips the check.
- The label at the start of the tagged bytes keeps manifest tags and
  snapshot tags apart: design §2.4 gives every use of the key a label of
  its own, so a tag made for one purpose never verifies for another.
- The launcher compares tags in constant time: it computes the expected
  tag and compares it with `OpenSSL.fixed_length_secure_compare`, which
  its documentation gives as a constant-time comparison for fixed-length
  strings such as HMAC results [RUBY-OPENSSL], present on the primary
  host (host measurements §10), so the time a refusal takes says nothing
  about how much of a forged tag was right.

### 5.5 Session, run and result files

A **session directory** gives a guest disk a life across runs
(section 6.12). It is private to the user (mode 0700), and its files are
mode 0600:

| File | Content |
|---|---|
| `session` | text: `cm2-session 1`, then `image-dir` (absolute path, or `none` for a blank disk), `image-sha256` (or `none`), `clock` (the high-water mark, decimal seconds) and `state` (`running` or `clean`) |
| `disk.qcow2` | a copy-on-write overlay on the image, or a blank disk |
| `lock` | locked with `flock` while a run uses the session |

`session` holds no control byte (0x00 to 0x1f and 0x7f); its lines end
in LF. Every value but `image-dir` is ASCII by its own rule, so a byte
above 0x7e can appear only in the image directory's path, which keeps the
bytes the host gives it, UTF-8 included.

The launcher rewrites `session` atomically (a temporary file in the
directory, then `rename`, then a flush of the directory) and validates
it like the manifest. Every flush goes through the drive's cache:
`F_FULLFSYNC` on macOS, whose `fsync` stops at the drive, which Ruby
reaches as `IO#fcntl(51)` on files and directories (host measurements
§10), and `fsync` on Linux; one helper of the launcher's host module
chooses (section 13). A macOS file system that lacks `F_FULLFSYNC`, as
some network file systems do, gets `fsync`, which reaches the drive but
not through its cache: the helper falls back when `F_FULLFSYNC` fails
with an error that means the operation is unsupported (`ENOTSUP`,
`EOPNOTSUPP`, `ENOTTY`, `EINVAL`; *inference:* which one each file
system gives is unmeasured), and raises every other error, so an I/O
error is never hidden behind an `fsync` that succeeds after it.

A session the launcher makes is durable by the same flushes, as far as
its file system flushes: its disk, which `qemu-img` wrote, is flushed before its
file is written, and the directory that holds it is flushed after the
`rename` that gives it its name, so a crash cannot leave a named session
whose file or disk the drive's cache lost. Creating a session makes
`lock` first, in the private temporary directory the session is made in
(section 6.8, step 3), and locks it before it makes anything else there;
no other run can open the file before then, since only the creating run
knows the directory's name. The creating run keeps that lock, so no
other run can open a session whose creation may still be undone or whose
disk is not yet made. QEMU inherits the lock's descriptor (section 6.8),
and an `flock` lock lasts while any process holds a descriptor for it,
so the session stays locked as long as the launcher or QEMU lives, even
after the launcher dies. `cm2-emu` never holds it: the machine writes no
disk.

A **run directory** is private to the user (mode 0700) and holds one
run's sockets and files:

| File | Written by | Content |
|---|---|---|
| `console.sock`, `monitor.sock` | QEMU | the console's and the monitor's sockets (section 7.4) |
| `qemu.pid`, `qemu.out`, `qemu.err` | QEMU | its process ID, standard output and standard error |
| `qemu.log` | QEMU | its log of guest errors, only with `-l` |
| `machine.err` | `cm2-emu` | its standard error: its diagnostics |
| `machine.pid` | the launcher | `cm2-emu`'s process ID, for tests that end the machine abruptly (section 11.4); the launcher itself signals only children it has not reaped (section 6.8) |
| `overlay.qcow2` | QEMU, or the launcher for a restore | a batch run's disk, or a batch restore's copy of the disk part; removed at the run's end, whatever its result |
| `panel.url` | the launcher | the front panel's URL, as the viewer reported it, with `-P` (`design-panel.md` §6.9) |
| `panel.log` | the viewer | the front-panel viewer's standard output and standard error, with `-P` (`design-panel.md` §7.5) |
| `machine.snapshot` | `cm2-emu` | the machine half that a `pause` writes while a paired snapshot is taken; removed at the attempt's decision and at the run's end (`design-snapshot.md` §6.3) |
| `restore.snapshot` | the launcher | a restore's copy of the machine half, which `cm2-emu serve -r` reads; removed once the machine reports `ready`, and at the run's end in any case (`design-snapshot.md` §6.4) |
| `vmstate` | QEMU, or the launcher for a restore | QEMU's migration stream while a paired snapshot is taken, removed at the attempt's decision, or a restore's copy of it, removed once QEMU has loaded it; removed at the run's end in any case |
| `result` | the launcher | how the run ended, below |

The launcher creates the directory with `Dir.mktmpdir` (`mkdtemp`) under
`TMPDIR` unless the caller passes one (section 7.1). When the run's exit
status is 0, the launcher removes a run directory it created, result
file included, unless the result's `panel` is `lost` or `killed`, since
the line that reports such a viewer points the user at `panel.log`
(`design-panel.md` §6.9); a caller that wants the result file of every
run passes a directory of its own (`-w`), as `cm2-guest` does. Whatever
the status,
the launcher removes `overlay.qcow2` at the run's end, so a failed run
keeps its logs and its result but not a disk that can hold gigabytes.

No file grows at the guest's will by default. QEMU keeps no console log:
the console's client does, and `cm2-guest` caps its transcript (section
6.10). The log of guest errors is opt-in, because a guest that repeats a
refused access can make it grow without bound; `-l` is for debugging.
`machine.err` and `panel.log` hold what `cm2-emu` and the viewer write
themselves, which no guest action makes long: the machine's warnings
travel as reports (section 5.9).

A **recording** file is written under a name of `cm2-emu`'s own beside
the path `-o` names, that path and six random characters, which
`mkstemp` creates exclusively with mode 0600, so it never writes
through a link or over an existing file. When the session begins,
`cm2-emu serve` gives the file the `-o` name with `linkat(2)`, which
takes no name that is taken, a link included, and then removes its own
name (section 7.1). On a file system without hard links the link fails,
and the recording keeps serve's name, which standard error gives. A
serve that is killed leaves its own name behind: before the session
began, a file that holds no stream, and between the link and the
removal, a second name of the recording.

The **result file** tells the caller how a run ended. The launcher
writes it, mode 0600, from its own facts and from `cm2-emu`'s
`ended` and `end` reports (section 5.9). It is ASCII text:
`cm2-result 3`, then one line per key, in this order, each a key, one
space and a value:

| Key | Value | From |
|---|---|---|
| `end` | how the run ended: the first row of the table below that applies | `ended`, else the launcher |
| `stop-code` | decimal, or `none` | `ended` |
| `message` | printable ASCII, or `none`: the launcher's reason when it ended the run itself (section 6.8, *Ending the run*), else `ended`'s text, else the launcher's diagnostic for an end it found | the launcher, else `ended` |
| `final-ns` | BYE's clock in decimal nanoseconds, or `none` | `end` |
| `clock-end` | `clean` after a valid BYE that rule 4 of section 6.7 accepts, `unclean` otherwise, `none` for a batch run | the launcher, from `end` |
| `qemu-status` | `exit N`, `signal N`, or `none` if QEMU never started | the launcher's wait |
| `machine-status` | the same for `cm2-emu` | the launcher's wait |
| `control-store` | `ended`'s STORE: the SHA-256 of the contents of each sequencer's control store when the run ended, as design §1.3 hashes them, 64 lowercase hex digits each, in sequencer order and joined by commas, so one digest for a one-sequencer machine (section 5.9); `none` without `ended`, or when its count of digests is not the configuration's `sequencers` (section 6.8) | `ended` |
| `recording` | the recording's absolute path, or `none` | the launcher |
| `panel` | `none` without `-P`; `ok` when the front-panel viewer exited by itself with status 0, which it does only at end of file after HELLO (`design-panel.md` §5.4), `lost` when it exited by itself with another status or died of a signal the launcher did not send, `killed` when the launcher signalled it; the order in which the children exit does not enter (`design-panel.md` §6.9) | the launcher's wait |
| `network` | `user` for a run with the guest network (`-N`), `none` otherwise (section 6.14) | the launcher |
| `identity` | 64 lowercase hex digits: the front end's identity hash (section 7.4), or `none` when the run failed before the launcher built the vector | the launcher |
| `guest-config` | 64 lowercase hex digits: the guest-configuration hash (section 6.9), or `none` for a run on a blank or imported disk | the launcher |
| `clock-base` | the guest clock's base B, decimal seconds since 1970 (section 6.7), or `none` when the run failed before the launcher chose it | the launcher |

`end` takes the first row that applies:

| The launcher's facts | `end` |
|---|---|
| no guest ran: the run ended before QEMU was spawned, however it ended (an input refused, a directory, a disk or a channel that could not be made, a machine that failed before `ready` or whose version line or `ready` failed the launcher's checks, a malformed report, a signal), or `cm2-emu` reported `ended not-begun` (the session ended before its stream began) | `launch-failed` |
| `cm2-emu` reported `ended` | its REASON: `exit` (QEMU said BYE while the exchange ran), `stop` (a modeled stop), `protocol-error` (a malformed frame or a contract breach), `detached` (QEMU rejected a reply), `interrupted` (the launcher's `end`, or the end of the control channel), `lost` (end of file without BYE) |
| no `ended`, and the launcher killed the machine for a malformed report or one out of its place | `machine-lost` |
| no `ended`, and the launcher's SIGKILL at the user's second signal or at a second unexpected exception reached a machine it had not yet reaped (section 6.8) | `interrupted` |
| no `ended` otherwise: the machine ended on its own after `ready` | `machine-lost` |

A stop followed by a clean halt therefore reads `end stop`,
`clock-end clean`. The free-text values, `message` and `recording`,
write the backslash and every byte outside printable ASCII as `\xNN`,
and a value that is the word `none` as `\x6eone`, so it never reads as
an absent value; `message` holds at most 200 characters before escaping,
and the launcher cuts a longer one there. The first row is one fact,
whether a guest ran, which the launcher derives once and which also
decides whether step 12 undoes the run's changes to the session (section
6.8). The launcher's exit status follows from three of the values and
three facts: 0 when `end` is `exit`, `qemu-status` is `exit 0` and
`machine-status` is `exit 0`, no report broke the control channel's
rules, no unexpected exception (a launcher bug, section 6.8) came, even
one after the machine reported `ended exit`, and every part of step 12
succeeded; 1 otherwise. A machine that
broke the channel's rules ended no run cleanly, whatever it reported
before the bad line, and its `machine-status` can read `exit 0` when it
exited before the launcher's SIGKILL reached it, so the status cannot
rest on that value alone. The launcher writes the file once and whole:
under a temporary name in the run directory, flushed through Ruby's
buffer and the drive's cache, then linked to `result`, so a reader never
finds part of it (section 10.4, `Files.publish`). Only a run directory
the run admitted gets one (section 6.8, step 5).

### 5.6 Exchange disk

An exchange disk is a raw image file that the guest sees as SCSI disk
`sd1` (target 1):

- Geometry: 512-byte sectors, 32 sectors per track, 8 heads, so 128 KiB
  per cylinder; two alternate cylinders; at most 8,192 data cylinders
  (1 GiB).
- Sector 0: a SunOS disk label, big-endian: label text (up to 128 bytes)
  at 0, rotation speed at 420, physical cylinders at 422, interleave at
  430, data cylinders at 432, alternate cylinders at 434, heads at 436,
  sectors at 438, eight partition entries {first cylinder u32, sectors
  u32} at 444, the magic 0xDABE at 508, and at 510 the XOR of the 255
  big-endian 16-bit words before it. SunOS 4.1.4 accepts this label
  (research survey §12).
- Partition `a` starts at cylinder 1 and covers the rest of the data
  cylinders, so a tar archive written to `/dev/rsd1a` never overwrites the
  label; partition `c` covers the whole disk.
- Partition `a` holds one tar archive at a time, starting at its first
  byte: the payload going in, or the results coming out.

Two tar forms meet on the exchange disk, both with 512-byte headers and
two zero blocks at the end:

- **What the host writes** is a subset of ustar: the `ustar` magic, names
  of at most 99 ASCII bytes with the prefix field unused, each directory
  (type `5`, name ending in `/`) before its contents, regular files (type
  `0`), no two names that differ only in case (so the archive extracts
  on a case-insensitive host), zero-padded octal fields, owner 0, group 0,
  file modes from the recipe and the front-end epoch (section 6.7) as
  every modification time.
  `cm2-xchg` writes a fresh disk each time, so every byte after the
  archive is zero. SunOS 4.1.4's `tar` extracts it, directories included,
  although it gives directories modes of its own. The guest always
  extracts with `tar xmf`, which gives each file the guest's time of
  extraction instead of the archive's, so a file moved in never looks
  older than the files the guest has written (research survey §12).
- **What SunOS writes** is the older pre-POSIX form: no magic, a NUL type
  byte for files and directories alike, a directory marked by a trailing
  `/` and a size of zero, and octal fields led by spaces (research survey
  §12).

The host reader accepts both forms and nothing else; section 10.2 lists
its rules.

### 5.7 Configuration

Two configurations meet in a run. The **cm2 configuration** names the
machine, its FEBI boards included, and nothing about the front end that
drives them (design §9.4, decision D30). The **launcher configuration**
is the one file a user gives the launcher: it holds the cm2
configuration's settings and the front end's, so one file describes a
run (decision M13, section 17.2).

**What a configuration holds.** A configuration says what the machine is
and, for the launcher's, what the front end is, and nothing else
(decision M13). What one run does with them is a flag of the command
that starts it: the image or the session, the outputs (`-o`, `-O`), the
budget (`-M`), the fast paths (`-F`, `-n`), the strict switch (`-I`),
pacing (`-R`), the front panel (`-P`), the guest's error log (`-l`), the
guest network (`-N`, section 6.14) and the like (section 7.1). Where the
host's programs are is the environment's or the tools' own place:
`cm2-emu` is the one `CM2_EMU` names, else on `PATH`, else beside the
tools (section 7.7), and `CM2_QEMU`, or `-q`, names the cm2-qemu
installation (sections 6.8, 7.4). So one configuration file
serves every run of its machine on any host, and no choice of a run
reaches it.

**The cm2 configuration.** Its keys, values and rules are design
§9.4's, which `design-febi.md` §14.1 owns. `cm2-emu` takes it in one of
two forms, never both:

- `-c FILE`, a configuration file;
- `-s KEY=VALUE`, one flag per key: the key before the first `=` and the
  value after it, each a token without blanks, as a file's line holds
  them, and the whole flag at most 256 bytes, as a line is. A flag has
  no comment syntax: a `#`, which starts a comment in a file's line,
  makes a flag malformed wherever it stands, so no text means one thing
  as a flag and another as a line.

Both forms reach one parser, which applies each entry by the same rules
(a known key, given once, with a value of that key's form), then
requires every key, since a configuration has no defaults, then checks
the cross-field rules; a diagnostic names the file's line, or the flag
by its position and key. The flags go through
`cm2_config_parse_settings()`, beside `cm2_config_parse()` and sharing
its per-entry code:

```c
/*
 * Parse a configuration from count settings, each "key=value" as one
 * -s flag gives it: the key before the first '=', the value after it.
 * Each entry goes through the rules cm2_config_parse() applies to a
 * line, then through the same check for missing keys and the same
 * cross-field rules, so equal settings give an equal configuration in
 * any order. A setting longer than CM2_CONFIG_MAX_LINE bytes, one
 * without '=', and an empty key or value, or one holding a blank, a
 * '#' or a byte outside printable ASCII, is malformed. Fails as
 * cm2_config_parse() does, the message naming the setting by its
 * position and key where a file's names a line.
 */
cm2_status_t	cm2_config_parse_settings(const char *const *settings,
		    size_t count, cm2_config_t *config, cm2_error_t *error);
```

Giving `-c` and `-s` together is a usage error (*labelled choice:* one
source per run keeps the parser's rules unchanged and every diagnostic
pointing at one place; flags that override a file's keys would need a
precedence rule and diagnostics that name two sources, for a
convenience a second file gives as well). The canonical text, the hash
and everything they name therefore do not depend on the form (invariant
I15). The launcher reads the machine's settings only as `cm2-emu config`
prints them (section 7.1), so the machine's parser is their one reader.
The front end uses these keys:

| Key | What the front end does with it |
|---|---|
| `febi-units` | the units in the window, the kernel's `device cm` lines and the device nodes (sections 6.5, 6.9) |
| `febi-vme-base` | the window's base: unit u answers at `febi-vme-base` plus 65,536 × u, every unit's block inside A24 space (design §9.4; `design-partitions.md` §6.13) |
| `febi-vme-am` | the window's address modifiers (decision Q4, section 17.2) |
| every other key | the guest configuration generator translates it into the guest's files, or names the reason the guest cannot see it (section 6.9) |

The `febi-` keys describe the FEBI board and belong to `design-febi.md`,
which owns design §9.4's table. The quantum belongs to the cost model
(design §11.3), and `cm2-emu config` prints it with the window (section
7.1). The front-end instruction time belongs to the front-end machine,
whose entry in the launcher's table of machines gives it (below); the
machine records it and computes nothing from it (section 6.6).

**The launcher configuration.** A text file in the cm2 configuration's
syntax (design §9.4): ASCII, at most 64 KB, lines of at most 256 bytes,
`#` starting a comment that runs to the end of its line, every other
non-blank line a key and one value separated by spaces or tabs, known
keys only, each exactly once, no defaults, decimal numbers without sign
or leading zeros. Reusing that syntax adds no format: the launcher's
reader, `config.rb`, applies the same rules in Ruby. One corpus of
syntax cases, `tests/data/config-syntax/`, keeps the two readers from
drifting apart. Each case is a file, `NAME.conf`, and its outcome,
`NAME.expect`: a line `entry LINE KEY VALUE` for each entry the file
holds, in order, or the one line `error LINE RULE` for the first rule it
breaks, LINE being 0 for a rule of the whole file and RULE one of the
syntax's rules as both readers name them, `file-size`, `line-length`,
`byte`, `no-value` and `extra-token`. The C parser's tests and the
launcher's tests run every case, each through its reader's syntax layer,
the part that reads lines into entries before any key is known (section
11.2). Its keys are of two kinds.

- **`machine.KEY`**, one per key of the cm2 configuration, with the
  value that key takes there. The launcher interprets neither: it
  checks that KEY is a name of lowercase letters, digits and hyphens,
  and hands each line to `cm2-emu` as `-s KEY=VALUE`, in the file's
  order. `cm2-emu`'s parser is the one judge of the machine's settings,
  through `cm2-emu config` (section 6.8, step 1), whose diagnostic the
  launcher prints after the file's path. A key the cm2 configuration
  gains is one the launcher configurations gain, with no change to the
  launcher.
- **`frontend.KEY`**, the front end's settings, which the launcher
  reads and checks itself:

| Key | Values | Use | Source |
|---|---|---|---|
| `frontend.machine` | an entry of the launcher's table of machines (below): `ss-600mp`, QEMU's `SS-600MP`, the machine that has the 600MP's VME interface | `-machine SS-600MP`, `-cpu TI-SuperSparc-II` and `-icount shift=6` in the machine list (section 7.4), and the bus timer's period that `cm2-emu serve -E` names (section 6.8, step 9) | the full-system route (design §10.3); the machine on which SunOS 4.1.4 was measured to install, boot and attach the FEBI (research survey §10 to §12) |
| `frontend.memory-mib` | a size that the machine's entry lists: 64 for `ss-600mp` | `-m 64` in the machine list | the size the research scripts run SunOS with (`research/qemu/run-sun4m.sh`; research survey §10 to §12) |
| `frontend.hostname` | 1 to 63 lowercase letters, digits and hyphens, the first a letter and the last not a hyphen, and none of `nil`, `t`, `host`, `localhost` and `loghost` (*The host name*, below) | the guest's generated files and the installation's answers (section 6.9) | [RFC952], [RFC1123] §2.1, narrowed by the choices below |
| `frontend.time-report-s` | 60 to 43,200 | `cm2-emu serve -U`, the interval I of the guest clock's reports (section 6.7, rule 3) | *labelled choice:* at most half the clock's allowance, so a session's mark leads the guest's time by more than 12 hours less one quantum and one instruction (section 6.7, rule 3), and at least a minute of virtual time between rewrites of the session file |

A missing, repeated or unknown key, a key of neither kind and a
`frontend.` value that breaks its rule are refused, naming the file, the
line and the rule, before anything is spawned. The launcher writes no
configuration file for either child: `cm2-emu` gets its settings on its
command line and QEMU its vector (sections 6.8, 7.4).

**The launcher's table of machines.** `frontend.machine` and
`frontend.memory-mib` take only values that a measurement supports, as
every behavior of cm2 has a source (design §1.2). One table in the
vector's module, `tools/frontend/lib/cm2fe/vector.rb`, holds them: an
entry for each machine the front end supports, with QEMU's name for it,
the CPU model QEMU runs it with, the memory sizes measured on it, the
bus timer's period that QEMU's model of it builds in, and its
instruction time. Its one entry is `ss-600mp`: QEMU's `SS-600MP`, the
CPU `TI-SuperSparc-II`, 64 MiB, 204,800 ns, the 600MP's period
[VMEIG p. 8], and 64 ns (section 7.4). The two keys' values are the
table's entries and the sizes an entry lists, so no other list of them
exists, and the CPU, the period and the instruction time are no
settings that a user could get wrong. The launcher passes the entry's
period to `cm2-emu serve -E`, and HELLO still brings the period QEMU's
model uses, which the machine checks against `-E` (section 5.2), so a
QEMU whose model differs is refused. The instruction time needs no
flag: the launcher runs QEMU at it, and HELLO reports QEMU's rate, which
the stream and the recording's header hold (sections 5.3, 6.6). The
entry is the rate's one home; `cm2-emu` holds no copy of it. A machine
or a size joins the table with the guest scenario that boots SunOS on
it (section 11.4).

```ruby
Machine = Struct.new(:name, :qemu_name, :cpu, :memory_mib,
                     :bus_timeout_ns, :instruction_ns, keyword_init: true)

MACHINES = {
  "ss-600mp" => Machine.new(name: "ss-600mp", qemu_name: "SS-600MP",
                            cpu: "TI-SuperSparc-II",
                            memory_mib: [64].freeze,
                            bus_timeout_ns: 204_800,
                            instruction_ns: 64).freeze
}.freeze
```

A launcher test holds every entry's instruction time to 2^N ns with N
from 0 to 10, so the vector's `-icount` shift always exists, and its CPU
name to letters, digits and hyphens, so the name renders as written
(sections 7.4, 11.2).

**The CPU** is a labelled choice: QEMU's `TI-SuperSparc-II`, the
SS-600MP model's default (QEMU 11.1.2 `hw/sparc/sun4m.c:1215`, research
survey §64; line 1269 in cm2-qemu's patched file, research survey §63).
Every measurement of SunOS 4.1.4 on the model ran on it, its kernel
naming the module `TI,TMS390Z55` (research survey §§10 to 12, 63).
Naming it makes the vector state the whole machine, so a QEMU whose
default changed would still run it, or refuse to start. The 600MP first
shipped with Cypress or ROSS MBus modules, later replaced by TI
SuperSPARC modules in the "/xx" models, and QEMU models no Cypress or
ROSS module, so no CPU of the first 600MPs is on offer (research survey
§64). QEMU's SuperSPARC-I models that, like the `-II`, have an MXCC,
`TI-SuperSparc-51` and `-61` (QEMU `target/sparc/cpu.c`), may be nearer
the "/xx" upgrades, whose modules Birdsall does not name, but SunOS
4.1.4 has not been measured on them. Instruction counting gives every
CPU model the same rate, so the CPU decides what the guest sees of its
module, never its speed.

**The instruction time** is a labelled choice: 64 ns, the rated speed
of a Sun-4/330 rounded to a power of two, the only rates QEMU's
instruction counting runs at (section 6.6). TMC timed the Paris 6.1
instructions from a Sun 4/370 front end on a CM-2 of 8K processors and
from a Sun-4/330 on one of 512; the times exclude the front end's own,
so the page names those front ends without timing them (research survey
§63, finding 7). Birdsall's reference gives both machines a Cypress
CY7C601 at 25 MHz and rates them at 16 MIPS, 62.5 ns an instruction,
without saying how its MIPS were counted (research survey §64). 64 ns
is the power of two nearest that rating. *Inference:* a scalar CY7C601
completes at most one instruction a clock, so no 25 MHz front end ran
faster than 40 ns an instruction (research survey §63, finding 7); 32 ns
would make the front end faster than either machine could be, and 64 ns
is the shortest power of two that does not. The rate is that of the
front ends TMC's timings name, not of the 600MP that QEMU emulates.
Birdsall rates a 36 MHz SuperSPARC at 86.1 MIPS, about 12 ns an
instruction (research survey §64), and no source in hand gives a
SuperSPARC 600MP's rate on SunOS and Lucid code, or says that TMC
supported one as a front end.

The rate decides whether TMC's Lisp cold boot works. CM-BOOT resets the
sequencer without waiting for ROUTER-INIT-CODE, so the routine ends only
if the front end's host code from the routine's FIFO write to the reset
outlasts it. That code is 5,568 to 5,840 instructions: 5,819 measured
at 16 ns and 5,840 at 64 ns in the `starlisp` band, 5,568 at 16 ns in
`lisp-paris`. At 64 ns it takes 356 to 374 µs, 9,978 to 10,465 ticks at
7 MHz, the `lisp-paris` figure computed from its count; the routine
lasts 3,136 ticks, cm2's count from the tick table, so it ends with
about 6,800 to 7,300 ticks to spare. At 16 ns the reset cut it short,
and runs at 64 ns of both sizes the survey tried, 8,192 and 65,536
processors, gave the right results (research survey §63, findings 4 and
6). At 32 ns the margin is about 2,000 ticks in the `starlisp` band,
measured, and about 1,850 in `lisp-paris`, computed from its count. The
Sun 4/490, another front end of record, rated at 22 MIPS, 45 ns an
instruction, falls between 32 and 64 ns (research survey §§63, 64;
decision M24, section 17.2).

The user-mode route, if it is ever built (design §10.4), has no QEMU
and no machine entry. It charges each guest instruction one constant of
its own front-end description, `FE_USER_MODE_INSTRUCTION_NS`, 64 ns, the
rate of the sun4 front ends TMC's timings name, and begins its stream
with that value, so its recordings hold its rate as the full-system
route's hold QEMU's (section 7.2).

**The host name.** `frontend.hostname` is one label of a host name as
RFC 952 defines it [RFC952, ASSUMPTIONS 1] and RFC 1123 §2.1 amends it
[RFC1123]. RFC 952 allows letters, digits, hyphens and periods, a letter
first and neither a hyphen nor a period last, in at most 24 characters;
RFC 1123 requires hosts to handle names of 63 characters and allows a
digit first. The launcher takes RFC 952's characters and RFC 1123's
length, with three narrowing choices (*labelled choices*): one label
without dots, since the CM runtime's host matching treats a dot apart
(manual §16.6); lowercase only, since `cm-update-config` stores a host
name in lower case and the runtime compares names ignoring case (manual
§16.6), so the name reads the same in every file; and a letter first,
since whether SunOS 4.1.4's tools take RFC 1123's digit first is
unverified. The CM software adds one exclusion: neither `nil` nor `t`,
which `cm-update-config`'s reader takes as Lisp's constants rather than
as a host's name (manual §16.6), so neither could name the host in the
machine description of section 6.9. The guest network adds three:
`host`, `localhost` and `loghost`, the other names of the generated
`/etc/hosts` (section 6.14), so that each name in that file has one
address.

*Inference:* SunOS 4.1.4 holds a host name of up to 63
bytes, its `MAXHOSTNAMELEN` less the terminating NUL, if its
`<sys/param.h>` keeps 4.3BSD's value of 64, the "maximum size of
hostname recognized and stored in the kernel" [BSD43]; SunOS's header
has not been read. *Unverified:* that `suninstall` and the CM runtime
take a name of that length; the guest scenarios run with `cmfe`, the
host name of the installation of research-methods §6.1, which the
shipped files give.

**Shipped files.** `tools/frontend/conf/` holds one launcher
configuration for each machine the front end supports, beginning with
`cm2-8k.conf`: the first supported machine of design §9.4 (8,192
processors, one sequencer, no FPU, one FEBI unit at 8,388,608) and four
`frontend.` lines, `frontend.machine ss-600mp`, `frontend.memory-mib
64`, `frontend.hostname cmfe` and `frontend.time-report-s 3600`.
`cm2-16k.conf`, `cm2-32k.conf` and `cm2-64k.conf` are the machines of
one, two and four full sections of 16,384 processors, one sequencer per
section (design §9.4); they keep `cm2-8k.conf`'s other settings and
differ from it in `processors`, and the latter two in `sequencers`.
`cm2-8k-wtl3132.conf` is the first machine with a WTL3132 FPU in every
node (plan, "Target machines"), and differs from `cm2-8k.conf` in `fpu`
alone. A user copies one to vary it. No setting has a default, so every
run names its machine and its front end explicitly, as a cm2
configuration names its machine (design §1.3).

**What records each setting.** The configuration hash names the
machine's settings in `ready`, in recordings and in machine snapshots,
and recordings and machine snapshots carry their canonical text (section
5.3; `design-snapshot.md` §5.4). Of the front end's, the identity covers
the machine, its CPU and instruction time and the memory, which the
machine list holds (section 7.4); the guest-configuration hash covers
the host name, which the generated files hold (section 6.9); the bus
timer and the instruction time are no settings, but follow from the
machine through the launcher's table, and the recording's header holds
both as HELLO brought them (section 5.3); and the time-report interval
decides only how often the launcher raises a session's mark, never what
the guest or the machine computes, so nothing records it. Changing a
setting therefore changes what a run records and which images boot, and
a paired snapshot restores only under the identity its header names
(`design-snapshot.md` §6.4). Launcher tests pin each `frontend.` key's
rule.

### 5.8 QEMU-side state

These sketches follow QEMU's coding style, because they are QEMU code.

```c
/* include/hw/vme/vme.h: one VME cycle as the bus and its slaves see it. */
typedef enum VMECycle {
    VME_CYCLE_READ,
    VME_CYCLE_WRITE,
    VME_CYCLE_IACK,
} VMECycle;

typedef enum VMEResult {
    VME_OK,          /* a slave acknowledged the cycle */
    VME_BERR,        /* a slave signalled a bus error */
    VME_TIMEOUT,     /* no slave answered; the bus timer ended the cycle */
} VMEResult;

typedef struct VMEAccess {
    VMECycle cycle;
    uint8_t am;           /* address modifier 0..63; unused for IACK */
    uint8_t level;        /* IACK: 1..7 */
    uint8_t size;         /* 1, 2 or 4 bytes */
    uint32_t addr;        /* VME address, A16/A24/A32 as am implies */
    uint32_t data;        /* write data in; read data or vector out */
    int64_t start;        /* QEMU_CLOCK_VIRTUAL ns, set by the bus */
    int64_t completion;   /* set by the slave or the bus timer, >= start */
    VMEResult result;
} VMEAccess;

/* Every time the bus hands a slave lies below VME_TIME_LIMIT. */
#define VME_TIME_LIMIT (INT64_C(1) << 62)
/* The bus timer's period lies from 1 to VME_PERIOD_MAX ns. */
#define VME_PERIOD_MAX (INT64_C(1) << 60)

struct VMESlaveClass {
    DeviceClass parent_class;
    /* The bus is about to run a cycle at 'when'; bring timed state up to it. */
    void (*advance)(VMESlave *s, int64_t when);
    /* A read or write cycle the bus decoded to one of this slave's windows. */
    void (*access)(VMESlave *s, VMEAccess *a);
    /* An IACK cycle at a->level reached this slave; return true to claim it. */
    bool (*iack)(VMESlave *s, VMEAccess *a);
    /* SYSRESET asserted at virtual time 'when'. */
    void (*bus_reset)(VMESlave *s, int64_t when);
};

/* For slaves, at realize and at run time. */
void vme_slave_add_window(VMESlave *s, uint64_t am_mask,
                          uint32_t base, uint32_t size, Error **errp);
void vme_slave_set_irq(VMESlave *s, unsigned level, bool asserted);

/* For the bus's master side (the bridge). */
void vme_bus_access(VMEBus *bus, VMEAccess *a, int64_t now);
void vme_bus_reset(VMEBus *bus, int64_t when);
int64_t vme_bus_busy_until(VMEBus *bus);
typedef bool (*VMEMasterHeldFn)(void *opaque);
void vme_bus_set_master_held(VMEBus *bus, VMEMasterHeldFn fn, void *opaque);

/* For slaves: whether the master holds a CPU for a cycle. */
bool vme_bus_master_held(VMEBus *bus);
```

The bus keeps its slaves in slot order, a window table checked for overlap
at realize, `busy_until` (the latest completion of any cycle), the timer
period, and for each of the seven levels the set of slaves asserting it,
from which it drives seven `qemu_irq` outputs.

The 600MP interface (`sun4m-vme`) keeps its control register, fault
address and fault status registers, one pending asynchronous error (due
time, status, address), and one hold record per CPU, indexed by the CPU's
index (whether a hold is pending, the time it ends, one timer); all of it
is migration state, so a snapshot taken inside a hold restores the hold.
A hold belongs to the CPU it stops, so the interface makes no assumption
about how many CPUs the machine has.

vme-remote keeps three kinds of state, all of which section 6.4 explains.

**The exchange** is not migrated. It belongs to one connection, and no
snapshot load reaches a live one: the reset with which a snapshot load
begins ends the exchange first, and an incoming QEMU opens its
connection only after its load (section 6.4, *Snapshots and loads*).
It holds:

- the exchange's state, *awaiting*, *attached* or *ended* (section 6.4,
  *Opening the exchange*), and why it ended;
- the socket character device, which the device holds with a reference
  of its own (section 6.4);
- the link's busy flag and the next sequence number;
- `start_ns` and the instruction time HELLO announced;
- the last completion, the last reply, the remaining credit, the latest
  reply's levels and whether they are still pending, the yield and level
  timers, and whether a PAUSE is pending;
- the floor below which BYE's clock never falls (`vme-remote.rst`
  *BYE*);
- the posting windows and the disconnected image.

**The levels the device drives** are the slave's own, migrated through
`VMSTATE_VME_SLAVE` as every slave's are, so the bus and the interrupt
controller agree after a load, as they do for any device (section 6.1).

**The resume facts** are migrated: whether a PAUSE is pending, and the
last reply, which at a PAUSE is the paused delivery point's time. They
travel in one temporary copy, QEMU's `VMSTATE_WITH_TMP` (QEMU
`include/migration/vmstate.h:825-845`), in a section of version 1. The
copy's pre-save hook fills it from the exchange. Its post-load hook
keeps the two facts for the VM's first start while the exchange is
awaiting, and drops them otherwise, so a load changes no exchange.

A snapshot never sees the link busy, because QEMU saves device state with
the BQL held and a frame keeps the BQL from its stamp to its reply
(section 6.4).

### 5.9 The control channel

The control channel joins `cm2-emu serve` and the program that
started it, here the launcher. It is a stream socket pair, and the
machine's end is its descriptor 4. It carries lines of text: printable
ASCII bytes (0x20 to 0x7E), words separated by one space, each line ended
by one line feed and at most 2,048 bytes long with it (*labelled
choice:* about twice the longest line, an `ended` report whose text has
all 200 of its characters escaped). The first word names the line. The
program sends **requests**; the machine sends **reports**, some of which
answer a request. Each side reads into one buffer of 2,048 bytes and
validates a line whole before it acts on any of it: a longer line, a
byte outside the range, an unknown first word, a wrong number of words
or a word that breaks its own rule makes the line malformed.

**Text.** A word of free text keeps each byte from 0x21 to 0x7E but the
backslash, and writes every other byte, the space and the backslash
included, as `\x` and two lowercase hexadecimal digits; a text that
would read `none` is written `\x6eone`. A free text holds at most 200
characters before escaping, and the writer cuts a longer one there. One
function writes such a word in the machine, and one function in the
launcher reads it and refuses a backslash that `x` and two lowercase
hexadecimal digits do not follow.

**Reports,** from the machine:

| Report | Sent | Meaning |
|---|---|---|
| `cm2-control 1` | first, always | the channel's version, 1; this line has the same form in every version |
| `ready CONFIG T` | once, when the machine is built (with `-r`, restored) and the recording created, before the front end's first frame is read | the configuration hash, 64 lowercase hexadecimal digits (design §1.3); and, with `-r`, the restored delivery point's time, the funnel's last completion in decimal nanoseconds, or `none` without `-r` |
| `time NS` | while the machine answers a frame that brings the funnel's last completion to the next multiple of the `-U` interval or past it: before that frame's reply and, at a yield whose reply carries PAUSE, before `paused` (section 6.5) | the front end's clock has reached at least NS nanoseconds, the last completion; each NS is above the one before |
| `paused saved DIGEST NS` or `paused unsaved TEXT` | at the pausable yield a `pause` reaches, after the machine has written its snapshot and before it sends the reply that carries PAUSE | the machine's snapshot of this delivery point is the `-O` file, with snapshot digest DIGEST, 64 lowercase hexadecimal digits, and the delivery point's time NS, the funnel's last completion in decimal nanoseconds; or writing it failed, for the reason TEXT, and the machine has removed the file if it created it |
| `checked still` or `checked moved` | in answer to `check` | whether any byte has arrived on felink since the last PAUSE reply, served or still unread |
| `ended REASON CODE STORE TEXT` | once, when the run ends (section 6.5), before the machine answers any later frame | how the run ended, below |
| `warning TEXT` | after the session has ended, one per entry the machine's warning log kept, its first 64 (`design-sequencer.md` §7.3); then, when the log counted more than it kept, one more whose text is `N more warnings not kept`, N in decimal | one entry, as `cm2-emu boot` prints them, or how many the log did not keep |
| `end FINAL CLOCK` | once, last; then the machine closes the channel and exits | the session's last facts, below |

After `ended` the machine sends only `warning` and `end`, and answers no
`pause` or `check`, outstanding or later: the program learns of the end
from `ended`.

The words of `ended` and `end`, each `none` where the run has no value,
are:

- REASON: the run's END reason, `exit`, `stop`, `protocol-error`,
  `detached`, `interrupted` or `lost` (section 5.1), or `not-begun`
  when the session ended before its stream began, so that no END was
  written;
- CODE: the stop code in decimal (design D26);
- STORE: the SHA-256 of the contents of each sequencer's control store
  when the run ended, 64 lowercase hexadecimal digits each (design §1.3),
  in sequencer order and joined by commas into one word, so a
  one-sequencer machine gives one digest and a four-sequencer machine
  four, 259 bytes. Each sequencer's store is loaded on its own: cold
  boot loads the sequencers the user is attached to (manual §16.4), and
  a host's control-store writes reach only its write group, which Nexus
  R0 changes at run time (`design-partitions.md` §6.3), so nothing makes
  the stores of a machine agree, and one digest could not describe
  them;
- TEXT: by REASON, as the table below gives;
- FINAL: BYE's clock, in decimal nanoseconds;
- CLOCK: `clean` when a BYE within its bounds arrived (section 5.2), and
  `unclean` otherwise.

| REASON | TEXT |
|---|---|
| `exit` | `none` |
| `stop` | the stop's explanation (design D26) |
| `protocol-error` | the frame's sequence number and the rule it broke |
| `detached` | DETACH's reason, its number and its meaning (`vme-remote.rst` *DETACH*) |
| `interrupted` | `none` after `end`; `control channel closed` after end of file or an error on the channel; `malformed control request` after one, whose first 64 bytes go to standard error |
| `lost` | `end of file without BYE`, or the error of the felink read or send that failed |
| `not-begun` | why the session ended before its stream began: HELLO's mismatch, naming the field and both values; end of file on felink before HELLO; the error of `fe_begin_restored()` at a resuming HELLO; or, when `end`, the control channel's end or a malformed request ended it, the text the `interrupted` row gives for that cause |

**Requests,** from the program:

| Request | Allowed | What the machine does |
|---|---|---|
| `pause` | after `ready`, with `-O`, when no `pause` is outstanding; one is outstanding from its sending until the machine reports `paused` or `ended` | asks for PAUSE at the next yield that carries PAUSABLE; there it creates the `-O` file, which must not exist, writes its snapshot, reports `paused` and sends the reply (`design-snapshot.md` §6.3) |
| `check` | after a `paused` and before the next `pause` | reports `checked` |
| `end` | while the run goes on | ends the run with reason INTERRUPTED at the last completion; answers every later frame that awaits a reply with DISCONNECT, and reads on to BYE or end of file (section 6.5) |

Once the run has ended, or the session without one, the machine reads
no more requests. Any the program sent before it read `ended`, a second
`end` or a `pause`, could change nothing, and a program that keeps
writing cannot keep the machine from reading BYE. Before then, a
malformed line, or a request the table does not allow then, is the
program's bug. The machine writes its first 64 bytes, escaped, to
standard error, stops reading the channel, and acts as on `end`.

**The channel's end.** End of file, and any read or write that fails, in
either direction and with any error (`EPIPE`, `ECONNRESET` or another),
end the channel. For the machine that is `end`: the program that could
end the run has gone, or can no longer hear it. End of file or a failed
read ends only the requests: the machine still writes its reports, so a
program that has shut down its sending side still reads `ended`, whose
text names the channel's end, and `end`. After a write fails the
machine writes no more reports; it ends the run as on `end` and exits as
usual. The launcher treats its side the same way (section 6.8).

**Order.** The machine reads the channel only in its waits, in the one
`poll()` that also waits for a felink frame, for the rest of a frame
that has begun to arrive, or for room to send a reply (section 6.5), so
a request never lands while the machine handles a frame, and while the
run goes on an `end` is seen in every wait. When felink and the channel
are both ready between frames they take turns, a request first unless
the last turn was the channel's. Inside a frame the channel is looked
at only while the rest of the frame has not yet arrived, and a request
found then is served before the frame is read on. Where such an `end`
falls, before or after that frame, depends on how the frame's bytes
arrive; the recording captures where it fell, so replay is unaffected.
It writes each report whole with blocking `send()`
calls, which raise no SIGPIPE when the program has gone (section 13),
before the felink reply that follows it. Three orders follow, and the
pairing of `design-snapshot.md` §6.3 rests on them:

1. A `paused` report is in the channel before QEMU can have received the
   reply that carries PAUSE, and so before QEMU can make any message
   about what follows that reply.
2. A `checked still` report is written after the machine has found
   felink empty and has read no felink byte since the PAUSE reply, so
   every byte QEMU sent before that moment would have shown.
3. A `time` report is written before the reply of the frame that made it
   due, and at a yield whose reply carries PAUSE before `paused`. So a
   `time` written after the PAUSE reply was made due by a frame that the
   machine read after that reply, the frame a `check` would report as
   `checked moved`.

**Limits.** Reports are few: `cm2-control`, `ready`, `ended` and `end`
once, one `time` per interval of the front end's clock, one `paused` and
one `checked` per attempt, and at most 65 warnings, the last of them
saying how many more the log did not keep. Requests are fewer. Both
programs read the channel in every wait, so a report never waits long
for room; a program that stops reading stalls the machine at its next
report and corrupts nothing. The program reads until end of file,
`ended` and the warnings after it included: a socket pair that nobody
reads takes 8,192 bytes before a write blocks on the primary host (host
measurements §10), less than the warnings alone (section 7.1).

**Versions.** The first line is `cm2-control` and the channel's version,
in a form no version changes. The launcher reads it before it validates
any other line, and a first line that is not `cm2-control 1` ends the run
`launch-failed` before QEMU starts, naming the line it read: the
launcher closes its end of the channel, which every version of the
machine reads as `end`, and reaps the machine in its loop (sections 6.8,
8.1). The requests carry no version; the program speaks the version the
machine announced or ends the run.

## 6. Algorithms and behavior

### 6.1 The VME bus

`hw/vme/` models a VMEbus backplane [VMEC1]. The 600MP's interface is the
bus's parent and its only master; slaves are devices on the bus with a
`slot` property, unique, from 2 to 21. Slot 1 is the system controller,
which on the 600MP is the CPU board: it starts the interrupt acknowledge
daisy chain and runs the bus timer [VMEIG pp. 8, 31].

**Windows.** A slave claims address windows when it is realized, each
{address-modifier set, base, size}. Realize fails if a window's size is
zero, if its modifiers name address widths that differ, if it extends past
the top of its address space (2^16, 2^24 or 2^32), if it claims a reserved
modifier, which a slave must not answer [VMEC1 §2.2.2, rule 2.3], or if it
overlaps another slave's window under a shared modifier. Overlap is checked
once, so every cycle decodes to at most one slave. Modifiers 0x10 to 0x1F
are user-defined and name no address width [VMEC1 §2.2.2, Table 2-3]; the
bus treats them as A32 for these checks, so a window under them is checked
against the whole 32-bit space, and a slave that gives them another
meaning decodes them itself.

**A read or write cycle.** `vme_bus_access(bus, a, now)`:

1. Sets `a->start` to the later of `now` and `busy_until`. One cycle at a
   time is the bus's own rule, and it is what makes time order hold for
   every slave (invariant I1). A start at or past `VME_TIME_LIMIT` ends
   the cycle here (*Time limit*, below).
2. Calls every slave's `advance` with `start`, so each slave's timed state
   (its yields and interrupt levels, for vme-remote) is current before the
   cycle decodes. One step for every cycle kind, and for bus resets, means
   no slave method has to remember to do it.
3. Finds the window containing every byte of the access under `a->am`. With
   no window, the bus timer ends the cycle: `VME_TIMEOUT`, completing at
   `start` plus the timer period [VMEC1 §2.2.4.4, §2.3.3].
4. Otherwise calls the slave's `access`, which sets the result, the read
   data and a completion from `start` to `start` plus the timer period; the
   bus treats a later completion as a slave bug and asserts. A slave that
   does not model time sets the completion to `start`.
5. Sets `busy_until` to the completion.

**An acknowledge cycle.** Steps 1 and 2 above apply, then an IACK cycle at
level L goes down the daisy chain in slot order and is offered only to
slaves that assert L, as an interrupter answers only at the level it
requests and passes the cycle on otherwise [VMEC1 chapter 4, rule 4.4]. The
first slave whose `iack` claims the cycle supplies the vector and the
completion. Passing takes no time. If no slave claims it, the bus timer
ends it at `start` plus the period. `busy_until` is updated as for any
cycle.

**Interrupt lines.** For each of the seven levels the bus keeps the set of
slaves asserting it and drives its output line high while the set is not
empty, so the lines are wired-OR by construction. An interrupter's release
policy, on acknowledge or on a register access [VMEC1 chapter 4, rule
4.5], is the slave's business: it changes its levels when its policy says.

**Bus reset.** `vme_bus_reset(bus, when)` calls every slave's `advance`
with `when` and then its `bus_reset`, in slot order, and ends by driving
every interrupt line from the slaves' requests. A slave signals a request
only when it changes, and the interrupt controller behind the lines may
have reset since, so a bus reset that follows the controller's reset
leaves every requested level asserted (section 6.2, *Reset*). It does not
change `busy_until`, so time order survives a reset.

**Time limit.** Every time the bus hands a slave lies below
`VME_TIME_LIMIT`, 2^62 ns (about 146 years), and the timer period that
the master gives the bus lies from 1 to `VME_PERIOD_MAX`, 2^60 ns, as
`vme_bus_init()` asserts, so a start plus the period, the latest
completion a slave may set, stays below 2^63 and fits the clock's
`int64_t`. A cycle whose start would reach the limit,
which only a crafted snapshot's clock or `busy_until` can bring about,
reaches no slave and calls no `advance`: the bus ends it at once with
`VME_BERR`, its start and completion both `now`, leaves `busy_until` as
it was, and logs it as a guest error (`LOG_GUEST_ERROR`). A bus reset at
or past the limit calls no slave and only drives the lines again. This
is the bus's one admission check, so no slave needs one of its own.

**Master hold.** The master registers a predicate that tells whether it
holds a CPU for a cycle; slaves ask it through `vme_bus_master_held()`.
vme-remote does, to decide whether a yield is PAUSABLE (section 6.4).

**Test slave.** `vme-testdev` is a slave for tests: one window of RAM, with
properties for a fixed completion delay, an address that answers with a
bus error, and an interrupt level and vector that a register write asserts
and an acknowledge releases. Read-only properties report what the bus did
to it: the cycles it answered, how often and with what time the bus called
its `advance`, and the positions of its latest `advance` and `bus_reset`
calls in one sequence that all test slaves share, so a test sees the order
in which the bus calls slaves (section 7.4). QEMU's tests of the bus and
of the 600MP interface use it, so neither needs cm2 (section 11.5).

### 6.2 The 600MP VME interface

`hw/sparc/sun4m_vme.c` models the CPU side of the SPARCsystem 600MP's
VMEbus interface [S4MARCH §3.2.1, §5.6, §9.5; VMEIG]. The SS-600MP machine
creates it, puts the bus under it, and announces it to the firmware
(section 6.13).

**Physical address map.**

| Physical address | Function | Source |
|---|---|---|
| 0xA_0000_0000 to 0xA_FFFF_FFFF | VME, user, 16-bit data | S4MARCH §3.2.1; VMEIG p. 4 |
| 0xB_0000_0000 to 0xB_FFFF_FFFF | VME, user, 32-bit data | same |
| 0xC_0000_0000 to 0xC_FFFF_FFFF | VME, supervisor, 16-bit data | same |
| 0xD_0000_0000 to 0xD_FFFF_FFFF | VME, supervisor, 32-bit data | same |
| 0xF_D000_0000 to 0xF_D000_000F | interrupt-vector registers | S4MARCH §5.6.2; VMEIG p. 26 |
| 0xF_DF00_0000 to 0xF_DF00_7FFF | I/O cache tags | VMEIG p. 26 |
| 0xF_DF00_8000 to 0xF_DF00_FFFF | I/O cache data, diagnostic | VMEIG p. 26 |
| 0xF_DF01_0000 | control register | S4MARCH §5.6.1 |
| 0xF_DF01_0004 | asynchronous fault address register (VFAR) | S4MARCH §5.6.3.2 |
| 0xF_DF01_0008 | asynchronous fault status register (VFSR) | S4MARCH §5.6.3.1 |
| 0xF_DF02_0000 to 0xF_DF02_7FFF | I/O cache flush | VMEIG p. 26 |

One range of the model's map has no counterpart on the 600MP. QEMU's
SS-600MP machine puts its firmware configuration device, fw_cfg, at
physical address 0xD_0000_0510: a 2-byte control register and, at
0xD_0000_0512, a 1-byte data register (QEMU `hw/sparc/sun4m.c`,
`CFG_ADDR`; `hw/nvram/fw_cfg.c`, `fw_cfg_mem_realize`). The machine maps
the four VME spaces below every other device, so fw_cfg takes
precedence: a supervisor 32-bit-data access to A32 VME addresses 0x510 to
0x512 reaches fw_cfg and makes no cycle. The FEBI window lies in A24
space, which the shadow does not touch.

**Decode within a VME space.** The low 32 bits of the physical address
select the address width, and the space selects user or supervisor
modifiers, whatever mode the CPU is in [S4MARCH §9.5; VMEIG p. 8, Table 5;
the PROM's `ranges` property, VMEIG pp. 32-33]:

| PA<31:0> | Width | Modifier, user / supervisor | VME address |
|---|---|---|---|
| 0xFFFF0000 to 0xFFFFFFFF | A16 | 0x29 / 0x2D | PA<15:0> |
| 0xFF000000 to 0xFFFEFFFF | A24 | 0x39 / 0x3D | PA<23:0> |
| 0x00000000 to 0xFEFFFFFF | A32 | 0x09 / 0x0D | PA<31:0> |

So the FEBI's unit 0, at A24 address 0x800000, is at physical address
0xD_FF80_0000, where SunOS 4.1.4 addresses it (research survey §10); the
documented decode settles what research survey §10 labelled an inference.

**Data widths.** The 32-bit-data spaces take 1-, 2- and 4-byte accesses.
The 16-bit-data spaces do not allow 4-byte accesses [S4MARCH §9.5].
*Inference:* such an access ends like a bus error. The master port moves at
most 4 bytes per cycle [VMEIG p. 15]; *inference:* an 8-byte access
(`ldd`, `std`) also ends like a bus error. The driver's register accesses
are 32-bit (manual §10.2). SPARC's atomic instructions (`ldstub`, `swap`)
reach the interface as a read followed by a write; the bus-locked
read-modify-write cycle [S4MARCH §9.5] is not modeled (section 2.3). The
read holds the CPU until its completion and the write then enters the free
buffer at once, so the instruction ends at the read's completion.

**Who accesses.** Only the CPU's own accesses make bus cycles. On
the 600MP no other master reaches the VME master port: a DVMA master may
reach main memory, the MBus's reserved spaces and SBus slaves, and an
IOMMU mapping to any other physical address ends in an error acknowledge
to the master [S4MARCH §10.4], so DVMA between an SBus master and a VME
slave is not possible [S4MPG §1.1]. The interface decides with one
predicate, at the top of each of its MMIO handlers, from the transaction
attributes that QEMU passes with every access (QEMU
`include/exec/memattrs.h`):

- The CPU's loads, stores and instruction fetches through its MMU make
  cycles. They carry the attributes that the SPARC TLB fill stored with
  the page, all deliberately clear. TCG makes these accesses only where
  the virtual clock may be read: it translates a load or store from I/O
  memory that is not the last instruction of its block again, so that it
  is; it translates a block that starts in I/O memory as a single
  instruction, which it fetches through the same load path while it
  translates, between blocks; and it runs such a block at most once, so
  every execution of an instruction in the window fetches it again.
  Section 6.3 says what a hold does to a fetch. (QEMU
  `target/sparc/mmu_helper.c:219`, `sparc_cpu_tlb_fill`;
  `accel/tcg/cputlb.c:1950, 2463, 1283-1285`;
  `accel/tcg/translate-all.c:276-279, 505-522`;
  `accel/tcg/translator.c:494-502`; `accel/tcg/cpu-exec.c:389, 443`.)
- The CPU's loads and stores through the MMU-bypass ASIs 0x21 to 0x2F
  make cycles too. Such an access generates its physical address without
  the MMU, PA<35:32> from the ASI's low four bits [S4MARCH §3.2.1], and
  SunOS 4.1.4's kernel programs the interface's control register through
  ASI 0x2F early in its boot (observed on the SS-600MP model, as
  cm2-qemu's commit 3 records). QEMU performs these accesses in a helper,
  outside the TLB (the 0x21 to 0x2F cases of `helper_ld_asi` and
  `helper_st_asi`, `target/sparc/ldst_helper.c`). cm2-qemu's commit 3
  gives them the CPU's clear attributes and ends the translation block
  after every instruction whose immediate ASI lies in that range
  (`translator_io_start()` in `resolve_asi()`,
  `target/sparc/translate.c`), so the interface may read the virtual
  clock during them. A bus failure of such an access sets SFSR's TO or
  BE bit like any other access's (section 15, change 2). SFAR holds the
  32-bit address of the fault [S4MARCH §4.4.2], and a bypass access has
  no virtual address, so SFAR takes its 32-bit address operand,
  PA<31:0>. ASI 0x20 goes through the TLB with the physical MMU index, so
  it carries the TLB's attributes.
- A debugger's accesses (the monitor's `x` and `memsave`, the gdb stub)
  are marked `debug` (`hw/core/cpu-system.c:66-72`). They end in a bus
  error without a cycle: reading a FEBI register has side effects, and the
  interface cannot know what a register would read without one.
- Every other access arrives with unspecified attributes
  (`MEMTXATTRS_UNSPECIFIED`): DMA through the IOMMU
  (`hw/dma/sparc32_dma.c:74-165`, translated into system memory,
  `hw/sparc/sun4m_iommu.c:297`), the MMU's own page-table walks
  (`target/sparc/mmu_helper.c:106-150`), the MXCC's stream copies
  (`target/sparc/ldst_helper.c:881-910`), the monitor's `xp`
  (`monitor/hmp-cmds.c:639-641`) and `pmemsave`
  (`system/cpus.c:913`; `system/physmem.c:3478-3482`). They end in a bus
  error without a cycle, and a read returns zero.

The predicate admits an access only when it is positively the CPU's, so a
master that does not identify itself makes no cycle. One case differs from
the hardware. QEMU's IOMMU model does not refuse a mapping into VME space,
so with the 36-bit translation of change 8 (section 15) such a DVMA transfer
reaches the interface, which refuses it, and the DMA controller model
ignores the error (*inference:* no SunOS driver programs
such a transfer, which the porting guide rules out). Under
the qtest accelerator, which executes no guest instructions, every access
but a debugger's stands for the CPU's and makes its cycle, and nothing is
held. So inspecting memory cannot pop a FIFO word, and no device's DMA can
drive the FEBI (invariant I13).

**Reads.** A load becomes a read cycle. The interface calls
`vme_bus_access()`, holds the CPU until the completion (section 6.3), and
returns the data, or a bus error: `MEMTX_ERROR` for `VME_BERR` and
`MEMTX_DECODE_ERROR` for `VME_TIMEOUT`. Read errors are synchronous
[S4MARCH §5.6.3]; the CPU reports them in its synchronous fault registers
(section 15, change 2).

**Writes and the write buffer.** The interface has a one-deep write buffer:
an accepted write releases the processor and must complete or report an
error, and a later access waits for it [VMEIG pp. 8, 46]. The model needs
no buffer state beyond the bus's `busy_until`, because the interface is
the bus's only master:

1. A store becomes a write cycle, started at the later of the clock and
   `busy_until`, which is when the buffer is free.
2. The CPU is held until that start, if it is later than the clock, and
   then continues: the write is accepted. It is not held for the write's
   completion.
3. If the cycle ends in `VME_BERR` or `VME_TIMEOUT`, the interface
   schedules an asynchronous error for the completion time, or applies it
   at once if that time is not later than the clock.

Every later cycle starts no earlier than that completion, by the bus's
rule. This is design §10.2's contract in its general form: the front end
makes no later access and reaches no delivery point before a completion,
and only a modeled write buffer lets the guest run on meanwhile (decision
Q1, section 17.2).

**Asynchronous errors** [S4MARCH §5.6.3]. At the error's time: from a
virtual-clock timer, or at the start of any access to the interface that
begins at or after that time, whichever comes first, so an error never
waits behind a cycle (section 6.4):

- If VFSR's ERR bit is clear, VFSR captures the size code (bits 31:29: 000
  for 4 bytes, 001 for 1, 010 for 2), TO (bit 28) or BERR (bit 27), S (bit
  24) for a supervisor space, and ERR (bit 25); VFAR captures the low 32
  bits of the physical address; and the interface asserts its level-15
  source, bit 27 (V) of the system interrupt pending register
  [S4MARCH §5.7.3.1, §6.3].
- If ERR is already set, the registers stay frozen and ME (bit 23) is set.

A write to VFSR clears it, unfreezes both registers and deasserts the
level-15 source. A read of VFSR waits for the write buffer
[S4MARCH §5.6.3]: the interface computes t, the later of the clock and
`busy_until`, applies any error due by t, holds the CPU until t, and
returns VFSR's value at t. VFAR reads do not wait. WB (bit 26) reports
I/O-cache and slave-port errors, which are not modeled, so it reads as
zero.

**Control register** [S4MARCH §5.6.1]. C (bit 31, I/O cache enable), S
(bit 30, slave port enable) and L (bit 29, loopback) are stored and read
back; the functions they enable are not modeled (section 2.3). R (bit 28)
resets the VMEbus: a write that changes R from 0 to 1 calls
`vme_bus_reset()` once (*inference:* the register's description gives no
pulse width, and a level held while R stays set changes nothing a slave
model sees). IMPL (bits 3:0) reads as 0 (*inference:* no source gives the
600MP's implementation number). Power-on reset clears the register.

**Interrupt-vector registers** [S4MARCH §5.6.2; VMEIG pp. 13-14]. A
one-byte read at 0xF_D000_000X with address bit 0 set runs an acknowledge
cycle at the level in address bits 3:1. The interface calls
`vme_bus_access()` with an IACK cycle, holds the CPU until the completion,
and returns the vector, or `MEMTX_DECODE_ERROR` when no slave claims the
cycle and the bus timer ends it. The 600MP is not an interrupter and passes
acknowledge cycles on [VMEIG p. 14]. NetBSD catches the fault of an
unclaimed acknowledge and treats the interrupt as spurious
[NETBSD-VME `vmeintr4m`]; *inference, not checked:* SunOS 4.1.4 does
the same. *Inference:* a read with bit 0 clear, of level 0, or of another
width ends in a bus error without a cycle.

**I/O cache ranges.** Tag and data reads return 0 and writes are ignored;
flush writes are ignored (*inference:* no I/O cache is modeled; NetBSD
writes the tags to invalidate them at attach and never needs them back).

**Interrupts** [S4MARCH §5.7.3.1, §6.3]. Bus line L drives input L-1 of the
interrupt controller, which raises SPARC level 2, 3, 5, 7, 9, 11 or 13 for
VME levels 1 to 7 (`intbit_to_level` in `hw/intc/slavio_intctl.c` has the
same table). QEMU's machine also wires the M48T08 clock's interrupt to input
0 (`hw/sparc/sun4m.c`), so the SS-600MP machine combines the two through an
OR gate (`TYPE_OR_IRQ`) rather than letting two sources drive one line.
Inputs 0 to 6 have mask bits 6:0 in the controller's system interrupt mask
register, which the guest sets and clears like the others [S4MARCH
§5.7.3.2]. QEMU's controller holds those bits set, since no other sun4m
machine it models has a VMEbus, so the SS-600MP machine turns on the
controller's `vme-levels` property, which makes them ordinary mask bits
(cm2-qemu tests `/sun4m-vme/interrupt-delivery` and
`/sun4m-vme/no-vme-interrupts`). Without it, no VME interrupt reaches the
CPU.

**Reset.** A machine reset reaches the interface in two of QEMU's reset
phases (QEMU `docs/devel/reset.rst`, "Multi-phase mechanism"). In the
hold phase it clears the registers and any pending error, deasserts the
level-15 source and cancels a hold (section 6.3). In the exit phase,
after every device, the interrupt controller included, has reset, it
asserts SYSRESET by calling `vme_bus_reset()`, so the levels the slaves
request after the bus reset reach the controller and stay asserted
(section 6.1; cm2-qemu test `remote-reset-levels`). *Inference:* the
600MP drives the bus's SYSRESET on a system reset; its "VME Reset Out"
jumper is installed by default [VMEIG p. 5, Table 4].

**Snapshots.** The registers, the pending error with its timer and the hold
with its timer are migration state, so a snapshot can be taken at any
point and restores exactly (section 5.8).

### 6.3 Holds

A hold stops a guest CPU until the virtual clock reaches a time. One
primitive does it, in the interface, with one hold record per CPU
(section 5.8):

1. `hold(cpu, until)`: if `until` is earlier than the clock, or equal to
   it for an access that succeeds, return. Otherwise record `until` in
   the CPU's hold record, arm its virtual-clock timer for `until`, and
   call `cpu_pause()`. Called from the MMIO handler, which runs on the
   CPU's own thread, this stops the CPU at once: the current instruction
   completes and no further one starts. A failing read that completes
   at the current time is held too: TCG gives back the faulting
   instruction's time, so without the hold the trap handler would start
   one instruction early (cm2-qemu commit 6, `sun4m_vme_hold`).
2. When the timer fires, forget the hold, and call `cpu_resume()` if the
   VM is running (`runstate_is_running()`). If it is not, the CPU stays
   stopped, and QEMU resumes it with every other CPU when the VM starts.
3. A VM state-change handler, registered at realize, runs when the VM
   starts running. For each pending hold it queues a work item on the
   held CPU (`async_run_on_cpu()`) that pauses it again. QEMU runs
   state-change handlers before it resumes the CPUs (QEMU
   `system/cpus.c:765-800`, `vm_prepare_start`), and a CPU runs queued
   work before any guest instruction, so `cont` during a hold cannot
   release the CPU early.

Steps 2 and 3 make one rule: a hold never changes whether the VM runs.
Step 2's test keeps QEMU's record of the CPU consistent with the run
state, because a stopped VM can still run a virtual-clock timer. QEMU's
CPU loop enables the virtual clock again for a CPU that cannot run (QEMU
`accel/tcg/tcg-accel-ops-rr.c:274-276`), so a hold's timer that fell due
just before a stop can fire after it. `cpu_resume()` would then mark the
CPU running in a stopped VM (`system/cpus.c:624-629`). The CPU would
execute nothing, because QEMU runs a CPU only while the VM runs
(`system/cpus.c:79-82, 333-342`), but its flags would disagree with the
run state. QEMU sets the run state before it pauses the CPUs
(`system/cpus.c:296-307`, `do_vm_stop`), so the test sees every stop.

**Where QEMU resumes a CPU.** Holds rest on one fact about QEMU, and the
PAUSE of section 6.4 rests on the same one: a paused CPU runs again only
when something resumes it, and in the launcher's machine three things do.
The VM's start resumes every CPU, after the VM's state-change handlers have
run and only if the VM was not running (QEMU `system/cpus.c:765-807`,
`vm_prepare_start` and `vm_start`); the gdb stub's `vCont` takes the same
path, `vm_prepare_start` and then a resume of each CPU it continues
(`gdbstub/system.c:568-592`), whether the stub comes from the command line
or from the monitor's `gdbserver`. A machine reset resumes every CPU after
the reset handlers have run, if the VM runs (`system/runstate.c:913-917`;
`system/cpus.c:672-683`). And device code may resume one, which in this
machine only the interface's hold timer does (step 2). The wakeup path
resumes CPUs only for a suspended VM (`system/runstate.c:928-934`), and this
machine cannot ask to be suspended (QEMU requests a suspend only from ACPI,
sPAPR and Loongson code); a hot-plugged CPU (`hw/core/cpu-common.c:265-268`)
does not exist in it. Step 3 handles the VM's start and the reset handler
below handles the reset. The list is closed for QEMU 11.1.2, and cm2-qemu's
test `resume-callers` keeps it so: it searches the tree for callers of
`cpu_resume()` and `resume_all_vcpus()`, and for every assignment to a
CPU's `stop` or `stopped` field, and fails if either list differs from the
one recorded for the pinned release, so a release that adds a resume point
is caught when cm2-qemu is rebased onto it, whether the new code calls
`cpu_resume()` or clears the flags itself. In QEMU 11.1.2 only
`cpu_resume()` clears `stopped` (QEMU `system/cpus.c:624-629`). One
rule in one place would need QEMU's core to ask whether a device holds
a CPU before it runs it, and `cpu_can_run()` reads only the CPU's own
flags and the run state (`system/cpus.c:333-342`); no hook offers more,
and a patch to the core would weigh more upstream than three resume
points that a test keeps closed.

With instruction counting, one thread runs every CPU and the virtual-clock
timers of QEMU's main timer list, the interface's among them, between
translation blocks (QEMU `accel/tcg/tcg-accel-ops-rr.c:241-252`;
`accel/tcg/tcg-accel-ops-icount.c:124-131`); the main loop runs none of
them (`util/qemu-timer.c:138-141, 687-699`), and AioContext timers, the
one exception, are absent from the launcher's configuration (invariant
I12). A paused CPU counts as idle, so the clock jumps to the hold's end
at once, and a hold costs no host time beyond pausing and resuming the
CPU: run B's 16 holds took the same host time as run A, about 0.03 s, at
that measurement's resolution.
Research survey §12 records the runs; their sources (the interface's hold
patch, the peer, the console driver and the commands) are kept on
cm2-qemu's branch `research/hold-experiment`, in `research/hold/`:

| Run | Setup | Result |
|---|---|---|
| A | completion = stamp | 16 reads, consecutive stamps 3,408 ns apart (213 instructions at 16 ns) |
| B | completion = stamp + 10,000 ns | every gap 13,408 ns; each read stamped exactly 3,408 ns after the previous completion; every resume timer fired at its time; host time unchanged |
| C1 | 2 s holds, `stop` and `cont` during a hold, re-pause on | the CPU paused again at `cont`; the next read came after the hold's end |
| C2 | same, re-pause off | the next read was stamped before the previous completion |

Run C2 is why step 3 exists: without it, a monitor command would break
time order.

**Faults during a hold.** For a read that ends in an error, the handler
holds the CPU and then returns the error. QEMU enters the trap handler
before its CPU loop sees the pause, and the trap handler's first
instruction runs at the completion time. *Unverified:* the measurement
covered reads that succeed; test `hold-fault` covers this path
(section 11.5).

**A fetch during a hold.** An instruction fetch from the window is a read
cycle, and the interface holds the CPU for it as for a load. QEMU makes
the fetch while it translates the instruction (section 6.2), after its
loop has checked for a pause request (QEMU `accel/tcg/cpu-exec.c:947,
975`), but the block it translates checks again at its start
(`accel/tcg/translator.c:72-77`), so it exits before the instruction
runs. QEMU runs a block translated from I/O memory at most once
(`accel/tcg/translate-all.c:505-522`), so after the hold it translates
the instruction again and fetches it again. A held fetch therefore never
lets its instruction run: a guest that jumps into the window stays at
that instruction, and each attempt is another bus cycle. The CPU is not
wedged: QEMU takes pending interrupts between attempts, before each
translation (QEMU `accel/tcg/cpu-exec.c:947`), and the clock advances by
each hold, so only that instruction is stuck, and the kernel can preempt
or kill the process that executes it. A fetch whose cycle completes at its
start on an idle bus is not held (step 1), and its instruction runs, one
cycle per execution. Invariant I2 holds either way. *Inference:* the
hardware runs the instruction once its fetch completes; no driver
executes from the FEBI's registers, which it maps to read and write them
(manual §10). Decision M10 (section 17.2) accepts the stall as a
documented limitation: the model does not refuse fetches, because QEMU
gives a region no way to tell a fetch from a load (QEMU
`include/exec/memattrs.h`), and turning a held fetch into a bus error
would take a patch to TCG's core. *Unverified:* this behavior is read
from QEMU's source, not run; test `vme-master-fetch` covers it (section
11.5).

**Reset during a hold.** A held CPU executes nothing, so only an outside
agent (the monitor's `system_reset`) can reset the VM during a hold.
QEMU pauses and then resumes all CPUs around a reset, and the reset
discards the held instruction, so the interface's reset handler cancels
the hold. Time order still holds: the bus keeps `busy_until`, and
vme-remote stamps no frame before its last completion.

### 6.4 The forwarding slave

`vme-remote` (`hw/vme/vme-remote.c`, cm2-qemu commit 7, written for
upstream QEMU) is a VME slave that forwards its cycles as the client of
the vme-remote protocol, over a socket character device. It knows a
window, a quantum and a connection, and nothing about the FEBI or cm2.

**Properties.** `chardev` (required: a socket character device that is
connected when the device is created), `base`, `size`, `am-mask`,
`quantum-ns` (from 1 to 2^60, the specification's range) and `slot`;
and, for test `remote-pause-stop` alone, `x-hold-pause-stop`, a boolean
that `qom-set` can change while QEMU runs: while it is on, a PAUSE
records that its bottom half is due instead of scheduling it, and
setting it off schedules a bottom half that is due (*Pause*, below).
The launcher never sets it.

**Startup.** Realize first checks what the device needs, and fails,
with a message that names the requirement, unless every row holds:

| Requirement | Why |
|---|---|
| exactly one CPU | a PAUSE stops that one CPU (*Pause*, below) |
| a deterministic virtual clock: TCG with instruction counting at a fixed rate, `-icount shift=N` with N from 0 to 10, and `sleep=off`, as the launcher's machine runs (sections 2.3, 7.4); or the qtest accelerator, whose clock moves only when a test steps it, as the device's upstream qtest runs (section 11.5) | only instruction counting runs the device's timers between guest instructions and makes its stamps exact (section 6.6); with `shift=auto` QEMU changes the rate as it runs, so the stamps would drift from the rate HELLO announces; with `sleep=on` an idle CPU's clock follows host time, so the stamps would depend on host timing |
| an instruction time of at most 1,024 ns | the guest clock's lead over the machine counts on at most one such instruction (section 6.7), and QEMU's own range ends there (below) |
| `chardev` names a socket character device that is connected | only that kind reads synchronously (QEMU `chardev/char-socket.c:1561`, the one `chr_sync_read` among QEMU's character devices), and HELLO goes out before QEMU's main loop runs, so a server that has not connected by then cannot connect in time |
| `base` is a multiple of 4 | the specification's rule, which makes a disconnected read's byte lane the address's own (`vme-remote.rst` *HELLO*, *The disconnected image*) |

**The adaptive rate.** The device recognizes `shift=auto` itself, also
with `sleep=off`, which QEMU lets through: QEMU's option check reads the
global `sleep` setting before it has set it from the option (QEMU
`accel/tcg/icount-common.c:447-452`).

**The instruction time.** One function gives it: `icount_to_ns(1)`
under instruction counting and 0 under qtest. The device calls it when
it sends HELLO, so HELLO announces the rate QEMU runs at then, a
restored rate included, and it opens no exchange at more than 1,024 ns.
QEMU's option check limits the shift to `MAX_ICOUNT_SHIFT`, 10 (QEMU
`accel/tcg/icount-common.c:49, 439-442`), so only a restored snapshot
can carry another rate (*Snapshots and loads*, below), and no snapshot
load reaches an open exchange, so the rate HELLO announced holds for the
exchange's life, but for the Xen residual named there.

**Opening the exchange.** The device then takes the connection (*The
connection*, below), claims its window, reads the bus timer's period
and registers an exit notifier for BYE. The exchange has three states:
*awaiting*, before HELLO; *attached*, from an accepted HELLO_REPLY; and
*ended*, for the rest of the process once anything ends it. A device
that is not attached serves its image, which is empty, every read 0,
until a HELLO_REPLY gives one (`vme-remote.rst` *QEMU's client*). In a
QEMU whose run state is `inmigrate`, which QEMU enters when it parses
`-incoming`, before it creates and resets the machine, and leaves when
the incoming migration has loaded (QEMU `system/vl.c:3559-3563`;
`migration/migration.c:696-721`), the device stays awaiting until the VM
first starts (*Snapshots and loads*, below). Otherwise it sends HELLO
with sequence number 1 at once and waits for HELLO_REPLY. HELLO carries
the instruction time and the version string of *Version string*,
below. A refusal, an invalid reply or a channel error fails realize
with a message naming the reason, a refused field by its name, and QEMU
exits before the guest runs. On acceptance the exchange is attached:
the device stores the disconnected image (and, under minor 1, the
posting windows and credit), takes the initial interrupt levels, which
it drives in its reset exit phase (*Bus reset*, below), and arms its
yield timer one quantum after `start_ns`. QEMU then resets the machine
before starting it, so the next frame is the RESET of that reset.

**The connection.** The device holds its character device through a
frontend that registers an event handler and nothing else. With no read
handler QEMU's main loop never reads the socket (QEMU
`chardev/char.c:231-240`; `chardev/char-socket.c:144-153`), and only the
send function, below, reads and writes it, with
`qemu_chr_fe_write_all()` and `qemu_chr_fe_read_all()`. The event
handler acts on `CHR_EVENT_CLOSED` alone, and only on the device's own
state: it ends the exchange (*Detaching*, below) and calls nothing of
the character device. The socket character device sends that event from
inside its disconnection, with its write lock held
(`chardev/char-socket.c:460-478`, `tcp_chr_disconnect_locked`), on every
path that drops the connection: the device's own
`qemu_chr_fe_disconnect()`, a write that fails inside
`qemu_chr_fe_write_all()` (`chardev/char.c:152`;
`chardev/char-socket.c:128-133`), end of file inside a read (`:552-554`)
and the hang-up watch (below). A call from the handler that takes that
lock, `qemu_chr_fe_disconnect()` or any write, would deadlock QEMU at an
ordinary disconnection of the server, and there is nothing left to
close. Every one of those paths runs with the BQL held, the main loop's
dispatch included, which takes the BQL after its poll (QEMU
`util/main-loop.c:313-315`), so the handler changes the device's state
under the BQL, as every other path does. The event comes before a
reconnecting device schedules its next attempt or a listening one can
accept a new client (`chardev/char-socket.c:460-478`), so the first
close ends the exchange for good and no frame ever reaches a later
connection. Ending is idempotent, so a close inside the device's own
read or write, during a frame, changes nothing that the send function
does not do itself once that call returns. The TPM emulator backend
sends its control commands and reads their answers the same way (QEMU
`backends/tpm/tpm_emulator.c:125-171`), and the TPM interface calls it
from a vCPU's MMIO access with the BQL held
(`hw/tpm/tpm_tis_common.c:358`). The socket stays non-blocking except
inside a read, which the character device makes blocking for its
duration (`chardev/char-socket.c:528-552`); a write that finds the send
buffer full is retried every 100 us of host time until it completes
(`chardev/char.c:152-162`). The character device's own hang-up watch
closes the socket from the main loop when the server goes
(`chardev/char-socket.c:518-524`, `tcp_chr_hup`), which sends the event
above. The device never asks for received descriptors: the protocol
passes none, and the socket character device keeps at most one batch of
any that arrive until the next batch or its own end
(`chardev/char-socket.c:277-312`). `chardev-change` is refused, because
the device gives no change handler (`chardev/char.c:1219-1221`), and
`chardev-remove` because the device holds the character device
(`chardev/char.c:1290-1291`). Where the device closes its connection
itself, after a channel error, when it runs out of time or at a load
(*Snapshots and loads*, below), it calls `qemu_chr_fe_disconnect()`,
which frees the socket, so the server reads end of file
(`chardev/char-fe.c:372-379`; `chardev/char-socket.c:460-484, 1562`).

The device takes a reference to its character device at realize and never
drops it, since a VME slave is never unplugged: the VME bus has no
hot-plug handler (*Non-CPU accesses and the monitor*, below). QEMU's
cleanup removes every character device before `exit()` runs the exit
notifiers (QEMU `system/runstate.c:1047`, `qemu_chr_cleanup()`; the
notifiers are registered with `atexit` at `:984`), and a character device
that goes clears its frontend's pointer (`chardev/char.c:342-347`), so
without the reference BYE, which the exit notifier sends, would go nowhere
on every orderly exit (*BYE*, below). The TPM emulator reaches its channel
at exit through the place of `tpm_cleanup()` before `qemu_chr_cleanup()`
in `qemu_cleanup()` (`system/runstate.c:1043-1047`), a place a device
cannot take.

**Version string.** HELLO's version string is `QEMU`, a space and
`QEMU_FULL_VERSION`, cut at 48 bytes, with each byte outside printable
ASCII written as `?` (`vme-remote.rst` *QEMU's client*).
`QEMU_FULL_VERSION` is the release, followed, in a build configured
with `--with-pkgversion`, by that package version in parentheses (QEMU
`scripts/qemu-version.sh`). cm2-qemu's build passes its revision as the
package version, so a cm2-qemu QEMU sends `QEMU VERSION (cm2-qemu
REVISION)`, VERSION being the QEMU version of the fork's base, and prints the same version for `-version` (section 7.4).
The device names nothing of cm2.

**Waiting with the global lock.** Every frame is sent, and its reply read
and applied, with QEMU's global lock (the BQL) held, and the device never
releases it. Every caller already holds it: TCG takes it around each CPU
access to an I/O region (QEMU `accel/tcg/cputlb.c:1980, 1999, 2494,
2512`), the CPU's thread runs timers with it
(`accel/tcg/tcg-accel-ops-rr.c:239-252`;
`accel/tcg/tcg-accel-ops-icount.c:124-131`), and the main thread holds it
while it resets the machine, starts the VM or exits. So a frame is
indivisible for the rest of QEMU: from its stamp to its reply's
application no other device, timer, monitor command or main-loop handler
runs, and the CPU executes no instruction. vme-remote's state, the bus's
and the interface's change only with the BQL held, so every frame starts
from the state the previous one left, by construction.

The whole of QEMU waits for each frame, and the wait is bounded per
frame: cm2 advances the machine at most one quantum plus one bus timeout
of modeled time per frame (invariant I1), so QEMU waits at most that
span times cm2's slowdown, plus a round trip (section 12.1). Under
instruction counting one thread runs every CPU (QEMU
`accel/tcg/tcg-all.c:127-132, 195-198`), so a frame stalls the guest as
a VME cycle stalls the 600MP processor that issued it, a stall the bus
timer caps at 204.8 us of modeled time [VMEIG p. 8]. QEMU's console and
monitor wait too, which is the cost that the gate of section 12.3
measures. The guest cannot tell: the virtual clock does not move during
a frame (invariant I12), so whatever waited runs afterwards at the same
virtual time. QEMU's vfio-user client waits for its server the same way,
with the BQL held (QEMU `hw/vfio-user/proxy.c:703-744`; section 15). No
host-time timeout falls inside a run, in `cm2-emu` (design §11.1),
in vme-remote or in the launcher; the harness, `cm2-guest`, has them
(section 6.11). The front panel's bounded waits on its viewer, the
launcher's for the viewer's URL and for its exit and `cm2-emu`'s final
flush, come before QEMU starts or after the route has ended, and pacing
only delays a reply (`design-panel.md` §§6.5, 6.6, 6.9).

**One send function.** Every frame between HELLO and BYE goes out
through one function. With the BQL held throughout, it:

1. sends nothing and returns the detached outcome unless the exchange is
   attached. While a PAUSE is pending, a yield stays due and is not sent
   (*Which frames wait*, below), and any other frame ends the PAUSE
   first, which sends the withheld yields (*How the PAUSE ends*, below);
2. stamps the frame: a cycle with its start on the bus, a yield or a bus
   reset with the later of its time and the last completion (invariant
   I1). A cycle that starts before the last completion, which no run
   brings about (*Snapshots and loads*, below), or a stamp outside the
   specification's range, 0 to 2^62 - 1, ends the exchange instead: the
   device closes the connection without a frame (`vme-remote.rst` *Time
   rules*) and returns the detached outcome;
3. marks the device's *link* busy, applies the pending level change,
   which is due by then (*Advancing and levels*, below), and assigns the
   next sequence number;
4. writes the frame and, unless the write is posted, reads the reply;
5. validates the reply: every field rule of the specification, the
   sequence number, a completion from the stamp to the stamp plus the bus
   timer's period, PAUSE only on a reply to a PAUSABLE YIELD;
6. applies the outcome and marks the link free.

The function has two outcomes. A valid reply updates the last
completion, the last reply and the credit, hands the interrupt levels to
the level function, and re-arms the yield timer for one quantum after
the completion. Anything else (a DISCONNECT, an invalid reply, end of
file, a channel error, a stamp step 2 refuses) ends the exchange
(*Detaching*, below). Every completion QEMU accepts, a posted write's
stamp and a DISCONNECT's completion included, and the stamp of a DETACH
it sends, raise the floor of BYE's clock (`vme-remote.rst` *BYE*), which
is connection state and never falls. Because the BQL is held from step 1
to step 6, at most one frame is outstanding, frames leave in the order
they are sent, and each is stamped from the state its predecessor left:
the stream is ordered by construction, whichever thread sends.

The link is busy only while the sending thread holds the BQL, so a
thread that finds it busy holds the BQL itself and is that sender, which
the exit notifier relies on (*BYE*, below); nothing waits on the link.
Two places read it: the exit notifier, which runs with the BQL held
(QEMU `system/runstate.c:966-970`, `BQL_LOCK_GUARD` in
`qemu_run_exit_notifiers`), so a busy link it sees is its own thread's,
inside the frame's own call chain; and the snapshot hook, as a guard
(*Snapshots and loads*, below). A write waits only while the socket's
send buffer is full, which only a run of posted writes can cause, and
then in steps of 100 us of host time (*The connection*, above), while
cm2 drains the buffer in order; a read blocks until cm2 replies.

**Advancing and levels.** `set_levels(levels, at)` drives the bus lines: at
once if `at` is not later than the clock, otherwise from the level timer,
which holds one pending change. The `advance` method, which the bus calls
with a time before every cycle and every bus reset (section 6.1), first
sends every yield that falls due at or before that time, then applies the
pending change if it is due by then. So no cycle sees stale levels, no
frame is stamped more than one quantum after the last reply, and a cycle
whose start lies past the clock, because the bus was busy, still meets the
delivery points before it in time order. Levels applied early this way
change nothing the guest can see, because the CPU is held from then until
the cycle's start. One pending change is always enough, by construction:
a change takes effect at its reply's completion, which becomes the last
completion; every later frame is stamped at or after the last completion
(invariant I1); and the send function applies the pending change before
it writes a frame (step 3). So the slot is empty whenever a reply
arrives.

**Read and write cycles.** Under minor 1, a write is posted when credit
remains and it is a 4-byte write wholly inside a posting window (narrow
cycles do not post, `design-febi.md` §6.5; the funnel treats a narrow
posted write as a breach): the frame carries POSTED, no reply is read,
the credit drops by one, and the cycle completes at its start, which
becomes the last completion. A posted write
is not a delivery point, so the yield timer stays armed one quantum after
the last reply. Every other cycle waits in the send function for its
reply, which gives the completion, the result (BERR becomes `VME_BERR`,
TIMEOUT `VME_TIMEOUT`) and the read data.

**Acknowledge cycles.** The `iack` method passes without a frame unless
the device asserts the level: an interrupter that does not request a level
passes its acknowledge on [VMEC1 rule 4.4]. Otherwise it forwards the
IACK. OK claims the cycle with the vector and completion; PASS lets the
daisy chain go on.

**Bus reset.** The `bus_reset` method sends ACCESS with kind RESET,
stamped at the reset's time or the last completion, whichever is later,
and applies the reply like any other; a RESET during a PAUSE ends the
PAUSE first (*Pause*, below). A device that is not attached sends
nothing, so the start-up reset of a QEMU that an incoming migration then
loads reaches no server: a paired restore's stream holds no frame for
it, which the delivery point that the machine half was saved at never
saw (`design-snapshot.md` §6.5). The device's levels, credit and timers
change only through replies and the exchange's end, so a machine reset
reaches the exchange as the bus reset and in no other way, but for a
snapshot load's. The device has two reset phases. Its hold phase
forgets the resume facts and, when the reset's type is
`RESET_TYPE_SNAPSHOT_LOAD`, ends the exchange (*Snapshots and loads*,
below). Its exit phase asserts the levels it holds, those of the latest
reply, once more. QEMU runs every device's exit phase after the enter
and hold phases of all of them (QEMU `docs/devel/reset.rst`,
"Multi-phase mechanism"), so the levels of HELLO_REPLY and of the RESET
reply reach the interrupt controller after the controller's own reset
has cleared it, whatever order the devices reset in, and a snapshot
load has ended the exchange before the interface's exit phase resets
the bus (cm2-qemu commit 6, `sun4m_vme_reset_exit`). The exit phase
changes no level, so invariant I3 holds (cm2-qemu test
`remote-reset-levels`).

**Yields.** When the clock reaches a yield's time, the yield timer's
callback sends every yield that is due, in order, each stamped exactly one
quantum after the last reply. The callback runs with the BQL held, on one
of two threads; the device's timers are on QEMU's main timer list
(`timer_new_ns`):

- Under instruction counting, on the CPU's thread between translation
  blocks, that is between two guest instructions, the one place QEMU
  then runs the virtual-clock timers of that list (QEMU
  `accel/tcg/tcg-accel-ops-rr.c:241-252`, `icount_handle_deadline`;
  `accel/tcg/tcg-accel-ops-icount.c:124-131`; `util/qemu-timer.c:138-141,
  687-699`). So the clock can stand past the yield's time by less than
  one instruction when it runs, and the yield still carries its own time
  (*BYE*, below, caps its clock for the same reason).
- Under the qtest accelerator, on the main thread, inside the test's
  `clock_step`, which moves the clock from one timer deadline to the
  next and runs the timers due at each (QEMU `system/qtest.c:709-731`;
  `util/qemu-timer.c:701-719`), so the clock stands exactly at the
  yield's time.

Sending from the callback cannot deadlock. Stopping the VM disables the
virtual clock and waits for its running callbacks to return
(`util/qemu-timer.c:152-172`), but only a holder of the BQL may disable it
(the rule at `util/qemu-timer.c:152-158`, which every caller keeps:
`system/cpus.c:649, 680`; `accel/tcg/tcg-accel-ops-rr.c:276`;
`gdbstub/system.c:595` only enables it), and while the callback waits for
cm2 its thread holds the BQL.

A yield that the callback sends on the CPU's own thread, while the CPU
runs, neither stopped nor asked to stop (QEMU `system/cpus.c:79-82`,
`cpu_is_stopped`, and the CPU's `stop` request), and while the interface
holds no CPU (`vme_bus_master_held()`, section 6.1), is flagged
PAUSABLE: QEMU can stop the guest there without running another
instruction or sending another frame. The thread test is needed under
qtest, whose CPU flags say that the CPU runs while the callback runs on
the main thread inside `clock_step`; there a qtest access that came
before the stop's bottom half would end the PAUSE with a frame. The hold
test does not rest on the CPU's flags: a hold's end resumes its CPU
(section 6.3, step 2), which would undo the PAUSE's pause. Every other
yield is sent without the flag: by the callback under qtest, or while
the CPU is held or the VM is stopping, or by `advance` before a cycle
that starts at or after the yield's time, when the guest is inside an
instruction, before a bus reset, or when a PAUSE ends (*Pause*, below).
Either way the yield's reply's completion is its stamp, its levels go to
the level function, and the timer is re-armed one quantum later. The
timer is armed one quantum after every reply, so a yield never falls
inside a cycle of the device's own, and a running guest meets a delivery
point at least once per quantum (design §11.2). The level timer sends
nothing.

**Pause.** A REPLY to a PAUSABLE yield may carry PAUSE. PAUSE asks QEMU
to stop its virtual machine at that delivery point, so that a QEMU
snapshot taken there can be paired with cm2's state at the same point;
`design-snapshot.md` says when the launcher asks `cm2-emu` for one.
How QEMU handles PAUSE decides two things, and not a third:

- *Whether a requested pair forms.* It forms when QEMU stops before it
  sends the machine anything more (*When the pair forms*, below).
- *Whether the launcher can leave the VM stopped.* The launcher's
  attempt stops the VM itself with QMP's `stop` once the machine has
  reported the PAUSE, and its last act is `cont`. That leaves the VM
  running only if nothing of the PAUSE's can stop a running VM after
  that `stop`, which two rules below ensure: the bottom half stops the
  VM only while the PAUSE is pending, and every start of the VM ends the
  PAUSE first (`design-snapshot.md` §6.3, *Why the attempt stops the VM
  itself*).
- *Whether a pair is sound* does not depend on QEMU. The launcher pairs
  the two halves only if QEMU has sent the machine nothing since the
  PAUSE reply and has not resumed its guest before the launcher has read
  QEMU's half (design §2.4). A frame in between, whatever part of QEMU
  sends it, costs the pair and never makes a wrong one, and so does a
  load inside QEMU, which closes the connection (*Snapshots and loads*,
  below): the machine then finds felink readable at end of file, or has
  already ended at it.

**What the device does with PAUSE.**

1. It pauses the CPU at once (`cpu_pause()`, which on the CPU's own
   thread stops it before another instruction), so no guest instruction
   runs past the yield.
2. It records that a PAUSE is pending.
3. It schedules a one-shot bottom half on QEMU's main loop, which calls
   `vm_stop()` if the PAUSE is still pending when it runs.

The stop is a bottom half because a stop requested from the CPU's thread
itself is only queued (QEMU `system/cpus.c:746-755`), and a `cont` that
arrives before the main loop acts on it cancels it
(`system/cpus.c:771-784`; `system/runstate.c:279-286`), which would
leave the CPU paused in a running VM. Nothing cancels a bottom half that
way. The launcher's attempt stops the VM as well, with QMP's `stop`, but
a round trip through the launcher later; the bottom half stops it within
one pass of the main loop, before the clock of a guest whose only CPU is
paused can move past the next yield's time (*When the pair forms*,
below).

**Which frames wait.** While the PAUSE is pending, the device withholds
yields and no other frame. The CPU stays paused until QEMU resumes it,
which QEMU does only at the VM's start or at a machine reset (section
6.3), and each of those ends the PAUSE first (below). A yield can still
fall due during a PAUSE, because a stopped VM can still run a
virtual-clock timer: QEMU's CPU loop enables the virtual clock again for
a CPU that cannot run (QEMU `accel/tcg/tcg-accel-ops-rr.c:276`), so a
timer that was due at the stop, which the main loop's warp of an idle
guest's clock can bring about just before it (`util/main-loop.c:603`),
runs at the CPU thread's next wake-up. The yield stays due.

**How the PAUSE ends.** Every frame but a yield or BYE ends the PAUSE
before it is sent: a bus reset, whether the VM runs, after which QEMU
resumes the CPU (`system/runstate.c:913-917`), or is stopped, where the
monitor's `system_reset` resumes nothing (`system/cpus.c:676-678`); and
any frame the CPU itself causes, which the list of section 6.3 rules out
during a PAUSE. The VM's start ends it too, through the device's
state-change handler, which QEMU runs before it resumes any CPU (section
6.3). Ending the PAUSE clears it and calls `advance` with the clock,
which sends the yields that fell due, in order, each exactly one quantum
after the last reply and without PAUSABLE; the frame that ended it goes
out after them. Withheld yields therefore go out at their own times and
before any later frame, so the stream stays in time order by
construction, and no guest instruction runs while one is withheld. BYE
does not end the PAUSE, since the process is exiting (*BYE*, below), and
the exchange's end forgets it (*Detaching*, below).

**When the pair forms.** Usually the bottom half stops the VM before
anything sends a frame, and the pair joins cm2's state after its PAUSE
reply to QEMU's state at the stop, with the CPU paused and its yields
withheld. After its poll the main loop dispatches what became ready, the
bottom half included (`util/main-loop.c:291-292`;
`util/async.c:339-353`), and handles a reset request only at the end of
the pass (`system/runstate.c:949-950, 913-917`); a reset already in
progress asks the CPU to stop before it releases the BQL
(`system/cpus.c:650-660`), so a yield whose callback takes the BQL then
is not PAUSABLE; and a `cont`, like a debugger's `vCont`, finds the VM
running and does nothing (`system/cpus.c:771-773`;
`gdbstub/system.c:568-570`). QEMU's clock can move on before the stop,
but at most to the next yield's time: the main loop warps an idle
guest's clock once per pass, after its dispatch (`util/main-loop.c:603`),
to the earliest virtual-clock deadline, so never past the yield timer,
and not at all once the VM has stopped
(`accel/tcg/icount-common.c:303-305, 334-367`).

One order defeats the pair: a main-loop handler that releases the BQL,
such as a failing `device_add` in its RCU wait (below), and a reset
request in the same pass. The CPU's thread takes the BQL and receives
the PAUSE; the bottom half scheduled then waits for the next pass
(`util/main-loop.c:291-292`; `util/async.c:339-353`); the reset, handled
at the end of this pass, ends the PAUSE with its RESET frame; and the
attempt's `check` finds that frame, so the launcher pairs nothing
(design §2.4). One HMP monitor cannot produce this order: it reads one
byte per pass of the main loop (QEMU `monitor/monitor.c:599-604`,
`monitor/hmp.c:1650-1653`; `chardev/char-socket.c:144-152, 494-501`;
`chardev/char-fd.c:56-59, 78-85`; `chardev/char-mux.c:205-209,
212-227`), and the reset that the last byte of `system_reset` requests
is handled at the end of that same pass. Two command sources can, and
test `remote-pause-reset` produces the order with two monitors.

**What each property rests on.**

| Property | Rests on |
|---|---|
| a pair is sound | the launcher's check (`design-snapshot.md` §6.3) |
| the stream stays in time order | the send function, which sends withheld yields before any later frame |
| no guest instruction runs while a yield is withheld | section 6.3's list of the places that resume a CPU, which holds rely on too and which test `resume-callers` keeps closed |
| no stop of the PAUSE's outlives the launcher's attempt | the attempt's own `stop`, which QEMU runs only after it has applied the PAUSE reply, and two rules of the device: the bottom half stops the VM only while the PAUSE is pending, and every start of the VM ends the PAUSE before any CPU resumes. From that `stop` on, the PAUSE is pending only in a stopped VM, so the bottom half never stops a running one, whatever the machine reports (`design-snapshot.md` §6.3) |
| a requested pair forms | the order of events above |

`cont` after the stop resumes the VM. *Unverified:* the withholding has
not been measured; tests `remote-pause`, `remote-pause-hold` and
`remote-pause-reset` cover it, and `remote-pause-stop` covers the
attempt's `stop` (section 11.5).

**Record and replay.** QEMU's record and replay needs no special case.
Under it the CPU's thread holds replay's own lock from the start of each
execution slice to its end (QEMU `accel/tcg/tcg-accel-ops-icount.c:117,
147`) and while it runs timers (`accel/tcg/tcg-accel-ops-rr.c:240-257`),
and the main loop needs that lock to return from its poll
(`util/main-loop.c:307-313`). So under replay the main loop never runs
while the CPU executes or runs its timers, which is where every frame but
the main thread's is sent, and holding the BQL through a frame adds
nothing to that ordering. The character device takes no part in
replay's log of character-device input: `-chardev` creates it without
replay's flag (QEMU `chardev/char.c:768-773`, `system/vl.c:1231`), so a
replayed run sends its frames to a server again, as the recorded run
did. *Unverified:* no run has combined record and replay with
vme-remote.

**Non-CPU accesses and the monitor.** vme-remote sees only the cycles the
interface makes, and the interface makes them only for the CPU's own
accesses (section 6.2, invariant I13), so DMA, the MMU's walks,
the monitor and a debugger never reach the device. Monitor commands run
between frames, because each needs the BQL. The VME bus has no hot-plug
handler, so the monitor can neither add a device to it nor remove one
(QEMU `hw/core/qdev-hotplug.c:33-64`). `device_add` and `device_del` of
other devices run between frames like any command. The RCU wait that a
failed `device_add` makes (`system/qdev-monitor.c:883, 1029`,
`drain_call_rcu`) releases the BQL first (`util/rcu.c`), so it never
blocks a frame. It waits for the frame in progress and for the CPU to
leave its execution slice, because TCG's RCU read-side section spans
`cpu_exec` (`accel/tcg/cpu-exec.c:1036`); the RCU thread kicks the CPU
to end the slice early (`util/rcu.c:97-105`;
`accel/tcg/tcg-accel-ops-rr.c:141-144`).

**No deadlock.** A frame's thread holds the BQL and waits only for cm2.
Every other thread that needs the BQL waits for the frame, and nothing
the frame does waits for another thread: the yield callback holds the BQL
that disabling the virtual clock requires (above), and although an RCU
grace period may wait for a frame, which runs inside TCG's RCU read-side
section (QEMU `accel/tcg/cpu-exec.c`, `cpu_exec`), QEMU waits for a grace
period only in its RCU thread, which takes the BQL only to run callbacks,
or after releasing the BQL (`util/rcu.c`, `synchronize_rcu`,
`drain_call_rcu`). So only a cm2 that does not answer can stop QEMU
(below).

**Detaching.** The exchange ends for the rest of the QEMU process when
the send function does not return a valid reply, at the first close of
the connection, and at a load (*Snapshots and loads*, below). The device
first marks the exchange ended, so that ending it again, as the close
event of a later write or disconnection does, changes nothing. Ending
changes the device's own state alone; what the device writes or closes
after it, the DETACH below or a close of its own (*The connection*,
above), it does outside the event handler. The device logs one message
naming the reason and keeps no timed state: it drops its interrupt
levels and the pending level change, stops its yield and level timers,
and forgets a PAUSE. If the reason is an invalid reply, it sends DETACH
with the reason and the stamp of the frame whose reply it rejects, which
kept the time rules when it was sent (`vme-remote.rst` *DETACH*), still
inside the send function, so cm2 learns of it while the channel works; a
DISCONNECT needs no DETACH, and after end of file or a channel error
there is no one to tell. From then on every cycle in its window is
answered from the disconnected image (section 5.2; `vme-remote.rst` *The
disconnected image*): a read returns the image's value at the cycle's
start, a write completes at its start, and an acknowledge passes,
because the device requests no level. The guest sees a FEBI whose
register block answers while its CM side is disconnected, whichever side
failed, and keeps running, so it can sync and halt (invariant I10).

**BYE.** The exit notifier sends BYE if it can do so without waiting,
and then marks the exchange ended, so that nothing is sent after it. It
can when HELLO has gone out and the connection is still open, as it is
while the device is attached and after a DISCONNECT or a DETACH; when no
frame is in flight (a busy link can only be the notifier's own thread's,
when the process exits inside a frame's call chain, *One send function*,
above); and when the thread may read the virtual clock, which QEMU
forbids to the CPU's thread in the middle of a translation block by
exiting the process (QEMU `accel/tcg/icount-common.c:107-115`). A
pending PAUSE does not stop it (`vme-remote.rst` *Pausing*). BYE's clock
is the virtual clock, capped while the device is attached at the next
yield's time, one quantum after the last reply, and then raised to the
floor of `vme-remote.rst` *BYE*: the latest completion of any cycle
forwarded on the connection, a posted write's and a DISCONNECT's
included, or a DETACH's stamp if later (*One send function*, above). A
result of 2^62 or later lies outside the specification's range, and then
the device has run out of time and sends no BYE (`vme-remote.rst` *Time
rules*). The cap is needed because the yield timer runs at the first
instruction boundary at or after its time, so a stop or an exit can land
with the clock past the next yield's time by less than one instruction,
before that yield goes out; at shift 10 most quits during the boot land
there (host measurements §14). The trace event `vme_remote_bye_capped`
marks a capped BYE. BYE is written once, with `qemu_chr_fe_write()`,
which makes one attempt on the socket, non-blocking outside a read (*The
connection*, above): a write that would block or fails drops BYE, and a
partial write leaves a truncated frame followed by end of file, which
cm2 treats as no BYE (section 6.5). The device's reference keeps the
character device, and so the socket, open until then (*The connection*,
above). Under QEMU's record mode the character device layer retries
every write until it completes (QEMU `chardev/char.c:207-216`), so there
BYE can wait for room; no run has combined record and replay with
vme-remote (*Record and replay*, above). The notifier runs with the BQL
held (QEMU `system/runstate.c:966-970`, registered with `atexit` at
`:984`) on every exit through `exit()`: the guest powering off, the
monitor's `quit`, the console's Ctrl-A x and SIGTERM, which reach it
after `qemu_cleanup` has stopped the CPU (`system/main.c:44-56`), and
exits that bypass `qemu_cleanup`, such as a fatal error in any thread.
It does not run when QEMU is killed or crashes. Without BYE the clock
ends uncleanly (section 6.7, rule 5); with it, the launcher sets the
guest clock from BYE's clock, which `cm2-emu` reports (section 5.9).

**A `cm2-emu` that stops answering** keeps the CPU's thread inside
its frame with the BQL held, so QEMU's main loop blocks taking the BQL
after its poll (QEMU `util/main-loop.c:313`) and acts on nothing: the
monitor's `quit`, the console's Ctrl-A x and SIGTERM all wait for the
frame, as does a VM stop that is already waiting for the CPU
(`system/cpus.c:659-660`). Only SIGKILL ends such a QEMU. The launcher
sends it, to QEMU and to `cm2-emu`, on a second signal (section
6.8), and the harness's escalation reaches the launcher (section 6.11).
When `cm2-emu` exits instead, the device reads end of file,
detaches, completes the access from the disconnected image, and QEMU
goes on.

**Snapshots and loads.** The exchange does not outlive the QEMU state it
belongs to (`vme-remote.rst` *Resuming*): no snapshot load but
`xen-load-devices-state`, a residual (below), reaches a live exchange,
and the device checks no loaded state against a live one.

*Saving.* QEMU saves device state with the BQL held, after stopping the
VM (QEMU `migration/savevm.c:3271, 3318, 3347`, `save_snapshot`), as
does the migration to a file that takes a paired snapshot's half
(`design-snapshot.md` §6.3), and a frame keeps the BQL from its stamp to
its reply, so a snapshot never sees a frame in flight. The argument
rests on the BQL, not on the CPU being paused, so it holds in every run
state: stopping the VM pauses the CPUs only when the VM was running
(`system/cpus.c:296-307`), and forcing a stop state pauses nothing when
the VM is not live (`system/cpus.c:821-835`). A `pre_save` hook fails
the save, naming the device, if the link is busy all the same.

*Loading.* QEMU 11.1.2 loads device state in four places.
`load_snapshot()`, behind `loadvm`, `-loadvm` and `snapshot-load`, and a
COLO checkpoint reset the machine with type `RESET_TYPE_SNAPSHOT_LOAD`
before they load (QEMU `migration/savevm.c:3519-3526`;
`migration/colo.c:737-739`; `system/runstate.c:527-528`); an incoming
migration loads into a QEMU started with `-incoming`
(`migration/migration.c:763`); and `xen-load-devices-state` loads into
a stopped VM with no reset (`migration/savevm.c:3430-3448`).

- *A snapshot load*, through `load_snapshot()` (its callers at QEMU
  `migration/migration-hmp-cmds.c:484`, `system/vl.c:2829` and
  `migration/savevm.c:3622`) or a COLO checkpoint, ends the exchange in
  the device's reset hold phase (*Bus reset*, above): the device closes
  the connection without a frame and serves its image. The server reads
  end of file, which cm2 ends as LOST (section 6.5), and the guest goes
  on from the loaded state with a disconnected FEBI. A load that fails
  after its reset leaves the same.
- *An incoming migration* finds the exchange awaiting (*Opening the
  exchange*, above). The post-load hook keeps the migrated PAUSE flag
  and last reply T (section 5.8), and every reset forgets them, so they
  describe the loaded state only while no reset has followed the load.
  At the VM's first start, the device's state-change handler, which QEMU
  runs before it resumes any CPU (section 6.3), sends HELLO with RESUME
  and `start_ns` T if it holds the facts of a pending PAUSE and T lies
  in the specification's range. On acceptance the exchange is attached,
  with T as its last completion and last reply, the PAUSE pending,
  HELLO_REPLY's levels and image, and its yield timer one quantum after
  T; the handler then ends the PAUSE (*How the PAUSE ends*, above).
  Without those facts, or after a refusal, an invalid reply or a channel
  error, the device logs why, closes the connection and serves its
  image, which is empty without an accepted HELLO_REPLY.
- *`xen-load-devices-state`*, a QMP command for Xen's device model, is a
  residual: it can turn the clock and the device's levels back under a
  live exchange. If it turns the clock back, the device ends the
  exchange at its next cycle (below); otherwise the exchange goes on
  with a guest that no longer matches the slave (section 10.6).

Three rules keep any loaded state harmless to the device without a
check of it. Every cycle frame carries the cycle's start, and a cycle
that would start before the last completion ends the exchange (*One
send function*, above), so the bus's own check of a completion holds by
construction (section 6.1, step 4); no run trips the rule, since every
completion the device takes is a bus cycle's, which raises the bus's
busy-until time to it, or a yield's or a reset's, at a time that the
clock or the busy-until time has reached (*Advancing and levels*,
above), and neither moves back but through a load. Every stamp lies in
the specification's range, or the device has run out of time. And at
every start of the VM the state-change handler, after it has opened or
ended an awaiting exchange and ended a pending PAUSE, makes a device
that is not attached drive no level, since a load may have restored
levels through `VMSTATE_VME_SLAVE` that no server can change (section
5.8); so no level stays asserted that nothing could release (cm2-qemu
test `remote-loadvm`).

The machine half is not the device's to check: the launcher's key
vouches for a paired restore's two halves (`design-snapshot.md` §6.6),
and the machine half names its machine as a recording does, by the
configuration, the cost model and the initial FEBI EEPROM digest, so a
restore into a machine that differs in any of them fails; the EEPROM's
current bytes and its pending write are mutable state that the half
carries (`design-febi.md` §5.5). A crafted icount shift outside 0 to 10,
or a crafted clock, is QEMU's own to refuse: QEMU checks no range when
it loads a shift, and every read of its virtual clock shifts by it
(`accel/tcg/icount-common.c:123-127, 156-159`), which no device can
prevent (section 17.1).

### 6.5 The cm2 session and the funnel

`cm2-emu serve` serves felink on one thread, in a loop that the
frames and the control channel drive; between frames the machine does
not run (design §11.2). Every wait of the session is one `poll()` on the
felink socket and the control channel, between frames, while the rest of
a frame that has begun to arrive is awaited, and while the session waits
for room to send a reply on its non-blocking socket, so while the run
goes on a request is seen in every wait, and a QEMU that stops reading
its replies or stops inside a frame cannot keep an `end` from ending the
run. The control channel's writer alone waits on its own, for room for a
report, since a report waits only for the program it is for. When
felink and the channel are both ready between frames they take turns, a
request first unless the last turn was the channel's, so neither can
hold the other off. Inside a frame the channel is looked at only while
the rest of the frame has not yet arrived, and a request found then is
served before the frame is read on; where such an `end` falls, before
or after that frame, depends on how the frame's bytes arrive, and the
recording captures where it fell, so replay is unaffected. Once the run has ended, or
the session without one, the channel is left out of the waits and no
request is read (section 5.9): a wait for a frame, for BYE or for room
to send one, a DISCONNECT in closing included, then ends only when QEMU
sends, reads or exits, or when the launcher's escalation ends the
processes (section 6.8). The session and the control channel make their
socket calls through one small table, `felink_io_t`, which is
the system's calls in every build and which the session's tests replace
to set where a request or a failure lands at an exact point of the
session's progress (section 11.2). The session (`src/felink/`)
knows frames, VME addresses and the control channel; the funnel
(`src/frontend/`) knows the contract and nothing about VME. Each rule has
one home:

| Rule | Home |
|---|---|
| framing (magic, type, length, flags but HELLO's, reserved bytes) and each field's own range | the codec |
| HELLO first and once, its parameters, its flags among them, the sequence number, the window and the translation to a unit and an offset | the session |
| the control channel's lines, the time reports, the pause request's place in the stream, and the `ended` and `end` reports | the session (section 5.9) |
| time order, the quantum bound and the yield's time, the bus timer, posting and the credit, the end of the run, the recording | the funnel |

**Session states.**

- *Waiting,* before HELLO, which is the only valid frame. The session
  checks HELLO against the machine: its flags, the window and its
  address modifiers that the configuration gives, the quantum, and the
  bus timer period that `-E` names (section 5.2); it refuses a HELLO
  of another major with status 1, and one that differs otherwise with
  status 2, naming the first field that differs; a refusal ends the
  session with `not-begun`, which the machine reports before it sends
  the refusing HELLO_REPLY. HELLO's instruction time is not checked:
  the stream takes it as it is, 0 from a front end that counts no
  instructions (section 6.6). Otherwise it computes the posting
  windows and the disconnected image from the FEBI model, starts the
  stream with `fe_begin()` (HELLO's `start_ns`, the quantum, the bus
  timeout, HELLO's instruction time, the full-system route and the
  posting switch), which runs the machine to `start_ns` and reads the
  interrupt levels and the credit there, sends HELLO_REPLY, and moves to
  *serving*.
- *Serving.* Each ACCESS and YIELD goes to the funnel, and the reply it
  returns goes back to QEMU unless the write was posted. Once the run has
  ended, the funnel answers every access and yield with DISCONNECT and
  performs nothing (below). So the first frame that awaits a reply after
  the end, whether the end came from that frame or from an earlier posted
  write, is answered with DISCONNECT, and posted writes in between are
  dropped. They still count against the credit QEMU last received, so at
  most that many are dropped; one beyond it closes the channel, as a
  malformed frame does. Sending DISCONNECT, or receiving DETACH, moves the
  session to *closing*.
- *Closing.* QEMU serves the disconnected image and sends nothing but
  BYE; the machine reads on only to receive it.
- *Ended.* Nothing more is read.

A session started with `-r` goes on from a restored stream instead of
beginning one (`design-snapshot.md` §6.5). Its *waiting* state checks
HELLO against the snapshot's stream as well: RESUME set, `start_ns`
equal to the restored delivery point's time that `ready` reported, and
the quantum and the bus timeout equal to the stream's (section 5.2).
It answers HELLO without `fe_begin()`: `fe_begin_restored()` begins the
stream at that delivery point, naming the digest the machine computed
when it read the `-r` snapshot, and the session sends HELLO_REPLY with
the levels and the credit there and serves. If `fe_begin_restored()`
fails, the session ends with `not-begun` and the error as its text, and
closes its end of the felink pair without a reply. QEMU sends HELLO only
when the restored VM first starts, at the launcher's `cont`, and no
frame before it (section 6.4), so neither QEMU's start-up reset nor its
load reaches the machine.

**Time reports.** With `-U`, the session keeps the next report time R,
the first multiple of the interval after the stream's start. After each
frame whose handling leaves the funnel's last completion L at or past R,
it reports `time L` and sets R to the first multiple after L, so one
report covers every multiple L passed (section 5.9). The session writes
the report as soon as the funnel has returned, before anything else the
frame causes: before the frame's reply, if it has one, and at a yield
whose reply carries PAUSE before the snapshot and `paused` (*Pause
requests*, below). So no report a frame owes follows that frame's reply
(section 5.9, order 3). The cost is one write to the control channel
inside QEMU's wait, once per report interval of virtual time.

**Pause requests.** A `pause` request sets the session's pause request,
which it passes to the next `fe_yield()` of a yield that carries
PAUSABLE (section 6.4). When that yield's reply carries PAUSE, the
session writes the yield's `time` report if one is due, then the
machine's snapshot of the delivery point to the `-O` file with
`machine_snapshot_write()` (`design-snapshot.md` §6.1), reports
`paused`, clears the request and only then sends the reply. From that
reply on it notes whether any felink byte is read. A `check` reports
`checked moved` if any byte has been read from felink since the PAUSE
reply, whether it began a frame, completed one or still waits in the
receive buffer, or if the felink socket is readable at that moment, by
a `poll()` that does not wait, and `checked still` otherwise
(`design-snapshot.md` §6.3). So a `check` served while a frame is half
read answers `checked moved`.

**Each frame.** The session reads the 16-byte header and validates it,
reads the payload, whose size follows from the type, and validates every
field (section 5.2). It checks the frame against the state and the
sequence number, then translates: a read or write at VME address `a`
reaches unit `(a - base) / 0x10000` at offset `(a - base) % 0x10000`. The
window is exactly the configured units, so validation has already bounded
both. An acknowledge carries its level, a reset nothing.

**Observers.** The session takes an optional observer
(`design-panel.md` §7.2). It calls the observer's `before_reply` after
the funnel returns a reply and before it sends it, and `after_reply` once
it has sent it; a posted write gets neither. It calls `ended` once, after
the run has ended and the reply that carries the end, if any, has been
sent, before it reads on to BYE. An observer reaches the machine only
through an inspection handle that drains and reads, so the replies are
the same with or without one (`design-panel.md` P2).

**How a session ends.** The first end found is the run's end: the funnel
writes END once, with that reason, and later events change only what
`end` says about the clock.

| Event | State | What the machine does | END reason, if the run had not ended | Clock |
|---|---|---|---|---|
| a modeled stop while serving an access or a yield | serving | the funnel ends the run and returns DISCONNECT, which the session sends | STOP | clean if BYE follows |
| an access or yield that breaks a contract rule | serving | the same | PROTOCOL_ERROR | clean if BYE follows |
| a malformed frame: the codec or the session rejects it | serving or closing | ends the run; closes its end of the felink pair at once and sends nothing, because the frame's sequence number cannot be trusted; QEMU reads end of file and detaches | PROTOCOL_ERROR | unclean |
| DETACH | serving | ends the run at DETACH's stamp, which must be the stamp of the request the latest REPLY answered, with no frame between that REPLY and the DETACH (`vme-remote.rst` *DETACH*); any other DETACH is a contract breach; moves to closing | DETACHED, or PROTOCOL_ERROR for a breach | clean if BYE follows, or unclean for a breach |
| BYE | serving or closing | checks BYE's clock against its bounds (`vme-remote.rst` *BYE*); ends the run at that clock and records it; ended | EXIT, or PROTOCOL_ERROR if the clock breaks a bound | clean, or unclean if the clock breaks a bound |
| any frame but BYE | closing | writes the frame's type and sequence number to standard error; closes its end | — | unclean |
| end of file on felink, between frames or inside one, or a read or send that fails | serving or closing | ends the run; ended | LOST | unclean |
| `end`, a malformed request, or the control channel's end: end of file, or a read or write that fails (section 5.9) | serving or closing | seen in every wait, inside a frame that has begun to arrive too. Answers the frame in hand, if any, then ends the run at the last completion; answers every later frame that awaits a reply, a frame still arriving included, with DISCONNECT, because QEMU's CPU runs until QEMU stops it; reads on to BYE or end of file (section 5.9) | INTERRUPTED | clean if BYE follows |
| the same | waiting | no stream has begun, so nothing is recorded; closes its end of the felink pair at once, which a QEMU still in HELLO's exchange or still stopped reads as end of file | none: `ended` says `not-begun` | unclean |

A frame the machine sends goes out whole, or felink is lost: no state of
the session cuts a frame short, so a reply or a refusal that waits for
room goes out whole once there is room, whatever ended the run or the
session meanwhile. A felink send that fails, because QEMU closed its
end or with any other error, or a wait for room that fails, loses felink
at once, as end of file does, with the error as the end's text, so no
reply is dropped while the session goes on. A control-channel write
that fails is the channel's end (section 5.9). No
write raises SIGPIPE, which is suppressed on the machine's sockets
(section 13). The session's other endings before its stream begins, a
malformed frame, a refused HELLO, end of file before HELLO and a
`fe_begin_restored()` that fails at a resuming HELLO, are reported as
`not-begun` too.

A front end that stops inside a frame, as a QEMU stopped in the middle
of a write would, does not keep `end` from ending the run: the wait for
the rest of the frame watches the channel too, so the run ends at the
last completion and `ended` goes out at once. The frame is still read
whole if it comes, and answered with DISCONNECT as any frame after the
end; until then the session waits for it as it waits for BYE after any
end, and the launcher's escalation covers a front end that never sends
it as it covers a QEMU stuck in a frame: a second signal, which the test
harness sends after a grace period, makes the launcher send SIGKILL to
both children (sections 6.8, 6.11). The front end's frames are 24 to
112 bytes, and QEMU writes each with one call.

**The end of the process.** The machine reports `ended` when the run
ends, before it sends any later frame and before it next waits for
felink, so the launcher can tell the user at once while QEMU runs on.
The control channel's writer waits for room only for the program, which
`ended` is for. `ended` names the first end, whoever made it: the
session keeps that end in one record. It ends a run only through one
function, which notes the end there unless an end came before it and
then hands it to the funnel; and it takes a modeled stop or a breach the
funnel found on its own into the record right after the funnel call that
found it, named by its frame, and in any case before any later end is
noted and before `ended` is written, so a stop while HELLO begins the
stream is named by its explanation even when end of file or BYE follows.
When the session has ended, the machine
flushes and closes the front panel's channel if it has one
(`design-panel.md` §6.5), reports
each entry of its warning log and then `end` (section 5.9), closes the
control channel and exits: 0 when the run ended with EXIT, and 1
otherwise. It waits for no process, because QEMU is not its child; the
launcher waits for both (section 6.8). `cm2-emu serve` catches no
signal: every orderly end comes through the control channel, and a
signal ends the process as its default action does, which the launcher
sends only when its user insists or the machine breaks the channel's
grammar (section 6.8).

**Warnings.** The machine's warning log reaches the launcher as
`warning` reports once the session has ended, and the launcher prints
each on standard error prefixed `cm2-launcher: warning:`, after its own name, as
`cm2-emu boot` prefixes its own `cm2-emu: warning:`
(`design-sequencer.md` §7.3, §7.4), so the lines never interleave
with an interactive console. A warning changes neither the end nor the
exit status. The log is not machine state, and recordings do not carry
it.

**The funnel's state.** `fe_begin()` sets the stream (section 5.1), or
`fe_restore_state()` sets it from a snapshot, the route from the
snapshot's header and the rest together with the times and the credit
the snapshot saved, and `fe_begin_restored()` begins it (section 7.2).
The funnel then keeps the *last completion* and the *last reply*, as the
specification defines them (`vme-remote.rst` *Time rules*), the two as
they stood before the latest reply (the bounds of a DETACH that rejects
it), the remaining credit, and, once the run has ended, the end's reason
and code. One internal function ends a run (*Ending a run*, below), and
makes every later call return DISCONNECT. Modeled stops, contract
breaches and `fe_end()` all go through it, so END is written exactly
once and nothing else writes it.

**Ending a run.** The end function takes three steps, in this order:

1. It fixes the run's end: the reason, the stop code and the time of the
   first end found. Nothing later changes them.
2. If the stream's route is full-system and the reason is not EXIT, the
   session selects the disconnected image: from then on a QEMU that
   still runs answers from it (section 6.4). The end function then
   records the inference `febi-disconnected-image` through
   the port, which calls the machine's non-stopping recorder,
   `cm2_array_record_inference()`, where the machine stands, while the
   machine's record is open, also after a modeled stop
   (`design-febi.md` §16.1; design D7). The call never stops, never
   advances time and never changes the end, in strict mode too.
3. It writes END and closes the recording. Nothing is recorded into the
   machine's record after this step.

The selection is a derived fact: the route and the reason decide it, so
no end path has to remember it, and replay, which applies the recorded
END through the same function on a stream with the recorded route,
leaves the same machine record. An EXIT records nothing, because QEMU
has exited without serving the image; HELLO_REPLY's transmission of the
image records nothing either. Native and user-mode streams serve no
image. The selection records even when no guest read follows it, as
`design-febi.md` §16.1 declares, so a record may name the entry although
QEMU never answered from the image. Design D7 asks for those cases to be
listed: a lost channel whose QEMU has died, a BYE whose clock breaks its
bounds (PROTOCOL_ERROR after QEMU has exited), and an interrupt after
which QEMU exits before the guest touches the window.

**`fe_access()`:**

1. If the run has ended, return the end's code with a DISCONNECT reply at
   the stamp. Nothing is performed or recorded.
2. Validate the access: kind, width, unit, offset and its alignment to
   the width, level. The session has checked all of them, so a failure
   here is a route's bug; it ends the run with PROTOCOL_ERROR instead of
   reaching the FEBI with a bad index. A misaligned access is such a
   breach, from every route: no source says how the FEBI answers one,
   so none reaches it (`design-febi.md` §5.1).
3. Check time. The stamp must be at least the last completion and, when
   the stream has a quantum, at most one quantum after the last reply; and
   it must keep the *time bound*: the stamp plus the larger of the quantum
   plus the bus timeout, and the reach, must be at most 2^63 - 1, where a
   stream without a quantum counts it as 0. The reach is the longest time
   the FEBI adds to a stamp, an HBUS expiry or an EEPROM write's
   completion, `reach_ns` of the machine's cost-model version, 1,000,000
   ns in version 1 (`design-timing.md` §6.10, §7.1). So the bus timer's
   deadline, every completion and the next yield's time after it stay
   times the front end can represent, as the specification requires
   (`vme-remote.rst` *Frames*), and every time the FEBI
   derives stays in the cost model's range. A stream whose start breaks
   the time bound, whose quantum or bus timeout is above 2^63 - 1, or
   whose route is none of `fe_route_t`'s, does not begin, and a recording
   header with one is invalid.
4. Check posting. A posted write needs posting on, a write of four bytes
   wholly inside a unit's posting window (narrow cycles do not post,
   `design-febi.md` §6.5), and credit; it uses one credit. Computing the
   credit consumes no inference provenance: it changes transport cost
   alone (`design-febi.md` §6.5).
5. Advance the machine to the stamp, drawing microcycles from the budget
   (below).
6. Apply a posted write at the stamp, through the FEBI model's ordinary
   preparation of a synchronous write there, so it records the
   dependencies a synchronous write would (`design-febi.md` §6.5). If a
   synchronous write there would have lost its word or faulted, the run
   ends in the modeled stop that names posting, without performing the
   write, which a rerun with credit zero reproduces synchronously (design
   §10.2). Otherwise the write completes at its stamp, which
   becomes the last completion, and it is recorded as an ACCESS flagged
   posted, with no REPLY. The call returns.
7. Perform any other access through the FEBI model's accessors
   (`design-febi.md`), with a deadline of the stamp plus the bus timeout.
   A read or write gives data, a status and a completion from the stamp to
   the deadline: a cycle the FEBI has not ended by the deadline ends there,
   in TIMEOUT, as the 600MP's bus timer ends it, and `design-febi.md`
   defines what the aborted cycle leaves in the FEBI's state. A stream
   with no bus timer, the native API's, gives no deadline: a waiting
   transfer then ends at the FEBI's own HBUS expiry, within the reach of
   its stamp (`design-febi.md` §6.1). An
   acknowledge goes to the FEBI model, which offers it to the units that
   request the level, in ascending unit number (`febi-unit-chain`), and
   returns a vector or PASS. A bus reset reaches every unit in one commit.
8. Advance the machine to the completion, when it is later than the stamp.
9. Collect the interrupt levels the units request at the completion,
   which, when strict mode refuses an inference a request rests on,
   ends the run in a modeled stop at the access's stamp, the one the
   funnel passed (`design-febi.md` §9.1; section 7.2), and the credit,
   the least of the units' credits (zero with posting off;
   `design-partitions.md` §6.13), whose failure, an internal error,
   ends the run at the same stamp (section 7.2).
10. Record the ACCESS and its REPLY (section 5.3). The completion becomes
    the last completion and the last reply.

A breach in steps 2 to 4 ends the run with reason PROTOCOL_ERROR, and the
access is not recorded (section 5.3); an exhausted budget or a modeled
stop in steps 5 to 9 ends it with reason STOP, and the access is recorded
before END, so replay makes it and stops there too. Either way the call
returns the end's code with a DISCONNECT reply.

**`fe_yield()`** does step 1, then requires the stamp to be exactly one
quantum after the last reply or, in a stream with no quantum rule
(`quantum_ns` 0, the native API), at or after the last reply; like every
stamp it is never before the last completion and keeps the time bound of
step 3. It advances the machine to the stamp, collects the levels and the
credit at it as step 9 does, a modeled stop included, records the YIELD
with its pause request and whether it was pausable, and the REPLY with its
pause flag, which is set when both are, and sets the last completion and
the last reply to the stamp. The pause request comes from the control
channel's `pause` (section 5.9), outside the stream, so it is a parameter
of the call and the recording carries it. A request at a yield that is
not pausable has no effect there; the session passes it again at the next
yield.

**`fe_end()`** ends a run for a reason the session found (the table
above), at the time it names, which must be one that end can have
(section 5.3, *What replay refuses*); the reason is never STOP, which
only the machine reports. A call that breaks either is a caller's bug.
It does nothing if the run has ended.

**Budget.** No frame can make the machine run far, because the funnel
checks invariant I1's bounds on every stamp and completion. The
machine's budget (design §2.4) bounds the session as a whole. Advancing
draws microcycles from it (`design-sequencer.md` §6.12), and every
record draws its 32 bytes from the trace allowance,
which keeps room for two records: the access or yield that finds it
exhausted, and END. Both are written, as for every modeled stop at an
access (section 5.3), so replay makes the same request and stops there
too. `fe_begin()` charges the header and those two records before it
writes anything, so a recording never outgrows the allowance: an
allowance too small for them ends the run as it begins, in the
allowance's stop, with the recording closed empty, since END follows
only an admitted header, and the end's recording status saying so.
Exhausting either is a modeled stop. The limits are the run's policy,
given with `cm2-emu serve -M` (section 7.1), and the recording's header
carries them, with the strict switch, whose stops are modeled stops too
(section 5.3), so replay applies the same limits and switch and reaches
the same stop: the header holds every parameter that changes behaviour,
and replay takes no flag that could. A session lasts as
long as its user wants, so an interactive run may leave the
microcycle limit unset (design §2.4). A write error on the
recording also ends the run in a modeled stop, because a run that cannot
be recorded cannot be compared; the recording then ends truncated. A
failure to write END, or to close the recording, leaves the run's end as
it was, and the end information reports beside it that the recording
is incomplete (`fe_end_info_t.recording`).

### 6.6 Time

Stamps and completions are nanoseconds on QEMU's virtual clock. QEMU runs
with `-icount shift=N,sleep=off,align=off`: each guest instruction
advances the clock by 2^N ns, the front end's instruction time, which
the launcher's entry for the front-end machine gives, 64 ns for the
SS-600MP (section 5.7); an idle CPU's clock jumps to its next timer
instead of waiting for the host; and nothing paces the clock to host
time (design §10.3). cm2 converts each stamp to machine time with the cost
model's conversion (`design-timing.md`) and rounds each completion up to a
whole nanosecond, so the front end's next stamp can never fall before the
machine's completion.

A machine event raised at time E reaches the guest at the first delivery
point at or after E: the completion of a synchronous access, or a yield. A
yield comes one quantum after the last reply, and an access that starts
no later than that completes at most one bus timeout after its start, so
the delay is at most one quantum plus one bus timeout (design §11.2). The
quantum is the cost model's; `design-timing.md` sets its value, and this
document's estimates use 1 ms. The bus timeout is the 600MP's 204.8 us
[VMEIG p. 8].

Run B of section 6.3 shows the arithmetic: with every completion 10,000 ns
after its stamp, each next access was stamped exactly 3,408 ns after the
previous completion, the 213 instructions of the firmware's loop at 16 ns
each (N = 4), the rate of that measurement. At the SS-600MP entry's
64 ns the same loop takes 13,632 ns.

vme-remote does not start under TCG without instruction counting, with
the adaptive rate (`shift=auto`), with `sleep=on`, or with an
instruction time above 1,024 ns; under the qtest accelerator, which the
launcher never uses, it reports an instruction time of 0 (section 6.4,
*Startup*). Without instruction counting, or with the adaptive rate,
QEMU's clock follows the host and runs are not comparable; the research
tools remain the way to run like that.

**The machine records the rate and computes nothing from it.** The
instruction time is no rule of the contract: design §10.2 asks of a
front end only time-stamped accesses within the quantum and bus-timer
bounds, and every stamp is already a time on the front end's clock, so
the machine advances to a stamp the same way whatever rate produced it
(`design-timing.md` §6.8). The session takes HELLO's `instruction_ns`
into the stream as it is, any value, and the recording's header holds
it (section 5.3). A front end that counts no instructions, such as a
native host program that stamps accesses from a clock of its own,
reports 0 and is accepted; the funnel's bounds hold for its stamps as
for QEMU's, and a recording replays it exactly (invariants I1, I5;
decision M15, section 17.2). The rate's one home is the front-end
machine's entry (section 5.7), and the record of each run's rate is its
recording, so a research run at another rate records what it ran at.

**A resumed stream keeps its rate.** A machine snapshot saves the
stream, its instruction time included, and the resuming HELLO of
`cm2-emu serve -r` must report the saved instruction time, as it must
the saved quantum and bus timeout; another is refused with status 2
naming `instruction_ns` (`design-snapshot.md` §6.5). The recording that
goes on from the snapshot then names the rate its front end runs at.
In a paired restore the two agree by construction. QEMU saves no shift
for a fixed rate, only for the adaptive one (QEMU 11.1.2
`system/cpu-timers.c:155-158, 187-197`), so the restored QEMU runs at
the shift of its own vector; `cm2-launcher restore` loads the pair only
under the saved front end's identity, which names that shift (section 7.4), so
the resuming HELLO reports the saved rate.

### 6.7 The guest clock

The guest's time of day at virtual time t is B + t, where B is the clock
base. The launcher passes it as `-rtc base=YYYY-MM-DDTHH:MM:SS,clock=vm`,
in UTC: besides `utc` and `localtime`, QEMU accepts a starting time only
in that form or as a date alone (QEMU `system/rtc.c`,
`configure_rtc_base_datetime`), so the launcher converts its seconds
since 1970 with `Time.at(B).utc`, which never consults the host's time
zone. SunOS stamps files with the time of day, and `make`-like tools
compare those stamps. With one fixed B, every boot of a persistent disk
restarts the clock, and files from an earlier session look newer than
files written since; research survey §11 records `cm-update-config`
skipping an edited configuration for that reason. SunOS's 32-bit `time_t`
also bounds B + t below 2^31 s (January 2038).

Each disk lineage carries a **high-water mark** H: an upper bound on every
time the guest can have written to that disk. The launcher keeps it, in
the session file and the manifest; `cm2-emu` knows no clock base and
only reports the front end's time (section 5.9). The rules:

1. **Blank disk.** A session created with a blank disk (`cm2-launcher run -B`)
   starts with H at the front-end epoch, 1995-06-01T12:00:00Z
   (802,008,000 s), the clock base of the runs research survey §10 and §12
   record (*labelled choice:* any time after SunOS 4.1.4's release and
   before 2038 would do). The image builder's install step creates such a
   session, so every image's lineage starts there, and the manifest
   records the session's H at the end of the build as `guest-clock-end`.
2. **Batch run** on a fresh overlay, discarded afterwards: B is the
   image's `guest-clock-end`. Every batch run of one image starts at the
   same time, so batch runs are repeatable; nothing is written back.
3. **Session run:** B is the session's H. Before it starts QEMU, the
   launcher writes H = B + A with the allowance A = 86,400 s, and
   `state running`. During the run `cm2-emu` sends a `time NS` report
   once per interval I of virtual time, the launcher configuration's
   `frontend.time-report-s`, at most A / 2 and 3,600 s in the shipped
   files (section 5.7). In each pass of its loop that reads time
   reports, the launcher writes H = min(B + ceil(NS / 10^9) + A,
   2^31 − 1) for the last NS the pass read, atomically. Each NS is
   above the last (section 6.8, *Reports*), so that H is at least the H
   of each report the pass read, and the one rewrite serves them all; a
   pass holds one rewrite at most, with its two durable
   flushes, however many reports wait in the channel, so a signal waits
   behind no more than that (section 6.8, *The loop*). Until the
   next report the funnel's last completion stays below NS + I, and
   QEMU's clock stays below that plus one quantum Q and one instruction
   time J, at most 1,024 ns: it passes the next yield's time, one quantum
   after the last reply, by less than one instruction (section 6.4,
   *BYE*). So H leads every time the guest has reached by more than
   A − I − Q − J: 12 hours less one quantum and one instruction at the
   longest interval allowed, 43,200 s, and 23 hours less one quantum and
   one instruction at the shipped interval, 3,600 s. The launcher writes
   H in the pass of its loop that reads the report, and no step of the
   loop holds a report back for more than one bounded piece of work
   (section 6.8, *The loop*). The guest gains about one quantum of
   virtual time per felink round trip at most, since its clock stops
   within one instruction of its next yield's time, so at the round
   trip's median of 5 to 9 µs (research survey §10) it needs about 7 to
   12 minutes of host time to use up the shipped interval's lead, and
   3.5 to 6.5 minutes at the longest interval allowed (*estimate*), far
   more than such a piece takes. A rewrite that fails at any of its
   steps (section 5.5), the directory's flush included, ends the run,
   naming the step, the error and the path (section 6.8, *Ending the
   run*). The file then holds the value of the rewrite before, or of the
   start, or this rewrite's when only the flush failed. A pass reads one
   report while reports come further apart than a pass lasts: at the
   shortest interval allowed and Q = 1 ms they come at least 60,000
   round trips, about 0.3 s, apart, and a pass lasts about one rewrite,
   whose two flushes took 6 to 17 ms each in host measurements §11
   (*estimate*). The rewrite before is then the report before's, and
   each value still leads the guest's time at the failed report by more
   than A − I − Q − J; a launcher the host held up loses I of that lead
   for each further report a pass read, as it does for each report still
   waiting in the channel. The run's end stops QEMU at once. A run that
   went on would keep the guest's clock moving while H stood still, and
   after about A / I failed reports, 24 at the shipped interval, the
   guest would pass it. Ending
   the run stops the guest without its cooperation, as the first signal
   does; a session file that cannot be rewritten usually means a file
   system that is full or failing, which QEMU's writes to the session's
   disk beside it meet too.
4. **Clean end.** QEMU's BYE carries its virtual clock F at exit,
   capped at the next yield's time, which the clock can pass by less
   than one instruction (section 6.4, *BYE*); so F + J bounds every time
   the guest can have written. The `end` report carries F with `clean`
   (section 5.9). The launcher sets H = B + ceil(F / 10^9) + 1, whose
   added second covers J, and `state clean`, unless that value reaches
   2^31 − 1, SunOS's limit; then the clock ends uncleanly (rule 5), with
   a diagnostic naming the limit. A BYE outside its bounds reaches the
   launcher as `unclean` and never moves H. A rewrite that fails here
   leaves the file as rule 3 last wrote it, which still leads the guest's
   last time, and the next run reads the end as unclean (rule 5); the
   launcher prints the error and the path. Ruby's integers do not
   overflow, so no sum wraps.
5. **Unclean end.** Without a clean clock in `end` (QEMU killed or
   crashed, the channel closed after a malformed frame, a BYE outside
   its bounds), with no `end` (`cm2-emu` died), or when the
   launcher itself dies, H keeps its last value. That value exceeds the
   last time the machine reported by at least A − I − Q − J, less I for
   each further report the pass of a failed rewrite read (rule 3), so the
   clock goes backwards only if the guest ran on unobserved, after a
   stop, a detach or the machine's death, for longer than that (section
   10.6). At the next start `state running` with no lock holder tells the
   launcher that the previous run ended uncleanly; it says so and uses H
   as written.

   A `cm2-launcher run` whose result reads `end launch-failed` ran no
   guest: QEMU never started, or exited before the machine accepted its
   HELLO, and vme-remote holds QEMU in realize until then, so the VM never ran
   (section 6.4). The session's H, as step 3 of section 6.8 read it,
   therefore still bounds every time the guest can have written, and the
   launcher leaves the session as it found it: an existing session gets
   back the file it had before step 10 wrote `B + A` and `state running`,
   and a session the run created is removed (section 6.8, *Failures
   before QEMU starts*). A QEMU that cannot be started, one that exits
   before HELLO and one whose HELLO the machine refuses are alike in
   this. A `cm2-launcher restore` whose resuming HELLO fails has started
   its VM at the launcher's `cont`, before that HELLO, but only in the session
   and on the copies the restore made, which the launcher removes
   (`design-snapshot.md` §6.4, *Cleanup*).
6. **Limit.** The launcher refuses to start a run when B + A reaches
   2^31 − 1, with a diagnostic naming SunOS's 2038 limit.
7. **Snapshots.** A paired snapshot records the clock base B of the run
   that took it and the snapshot's time T, and its QEMU half holds QEMU's
   virtual clock V at the stop, at least T and at most one quantum past
   it (section 6.4), with the clock's written offset (section 15,
   change 9). `cm2-launcher restore` starts QEMU with that B, so the
   guest's time of day goes on from B + V, as it would have in the run
   that took the snapshot. It refuses a snapshot for which B + ceil(T /
   10^9) + A reaches 2^31 − 1 (rule 6). A session it creates starts with
   H = B + ceil(T / 10^9) + A and `state running`, at least every value
   rule 3 could have written by T and above every time the guest can have
   written, since V − T is at most one quantum; rules 3 to 5 then apply,
   with that B, as to any session run. A batch restore writes nothing
   back, as in rule 2 (`design-snapshot.md` §6.4).

Worked example, with Q = 1 ms. An image is sealed with `guest-clock-end`
802,010,000, and a session is created from it, so H = 802,010,000. Run 1
starts with B = 802,010,000 and writes H = 802,096,400; the guest halts
after 20 minutes, before the first report, and `end` carries BYE's F =
1,200.0004 s, so H = 802,010,000 + 1,201 + 1 = 802,011,202. Run 2 starts
at 802,011,202, later than any time run 1 could have written (at most B +
F + J, below 802,011,200.0005), so a configuration edited in run 2 is
newer than the file compiled in run 1. Run 3 starts at B = 802,011,202 and
writes H = 802,097,602. At T = 600 s, before any report, `cm2-emu` is
killed; QEMU detaches, the user halts the guest ten minutes later, and
QEMU's BYE finds no reader. H stays at 802,097,602, above the guest's last
time of about 802,012,402. Had run 3 gone on for 30 hours, its report at
108,000 s would have set H = 802,011,202 + 108,000 + 86,400 = 802,205,602,
and the guest could not have passed 802,011,202 + 111,600.001 s and one
instruction before the next report raised it again.

**Writes to the clock.** QEMU keeps a time the guest writes to the M48T08
as an offset from the host's clock, also under `clock=vm` (QEMU
`system/rtc.c`, `qemu_timedate_diff`; `hw/rtc/m48t59.c`). In stock QEMU a
guest that writes back the time it has just read therefore moves its clock
by the difference between the virtual and the host time elapsed since
QEMU started, which varies from run to run and can be hours under
instruction counting. cm2-qemu's clock change (section 15, change 4)
measures a written time against the clock the RTC reads, so writing the
current time changes nothing and every write is deterministic. The recipe
never sets the date. *Unverified:* whether accepting the current time in
`suninstall` writes the chip; with the change it makes no difference. A
user who sets another date in the guest (`date`) moves the clock
deterministically but outside the lineage, which section 2.3 excludes and
the user-facing documentation states.

Neither program consults the host's wall clock: `cm2-emu` reads
none (design §11.1), and the launcher derives every clock value from B
and the machine's reports, so batch runs do not depend on when they
run. Pacing (`-R`) reads the monotonic host clock and changes only when
replies are sent, never the guest clock's base or a reply's content
(`design-panel.md` §6.6).

### 6.8 The launcher

The launcher, `tools/frontend/cm2-launcher`, is a Ruby program that uses only
Ruby's standard library and loads code only from `tools/frontend/lib/`,
never from the current directory or a data directory. It holds no
machine state. `cm2-launcher run` (section 7.1) checks its inputs, starts
`cm2-emu` and QEMU, connects them, keeps the run's bookkeeping while
they serve, and ends the run:

1. **Configuration.** Read the launcher configuration that `-c` names
   through the input funnel (section 10.4) and check it: its syntax,
   its `frontend.` keys, and that each `machine.` key is a name
   (section 5.7). Locate `cm2-emu`: the program the environment
   variable `CM2_EMU` names, or else the first on `PATH`, or else the
   one beside the tools (section 7.7), resolved to an absolute path
   without symbolic links (`File.realpath`). Run
   `cm2-emu config` with the machine settings as `-s` flags (section
   7.1) and parse its output strictly: the version line, the
   configuration hash, each key's canonical line, the felink window
   and the quantum. Settings the machine refuses end the run here, with
   the machine's diagnostic after the launcher configuration's path.
2. **Inputs.** Locate the cm2-qemu installation (section 7.4). Resolve
   every input file (the QEMU binary, `qemu-img`, the firmware, the
   image) to an absolute path without symbolic links, the image as a
   file of its real directory that is no link itself (step 3); that
   path is the one hashed and the one the child gets, so QEMU never
   resolves a name
   of its own, as it would for a relative `-bios` name, which it tries in
   the current directory and then in its data directories (QEMU
   `util/datadir.c:39-43`). Every file the launcher reads, here and in
   the steps below, it opens through its input funnel, which refuses
   anything but a regular file before reading a byte and never blocks in
   `open` (section 10.4). Hash the firmware and look it up in the
   launcher's table of known firmware, whose entry also says whether the
   firmware lacks the `vme` node and so needs the NVRAM script (section
   6.13); an unknown firmware is refused, naming its hash. Hash the QEMU
   binary and record it (builds are not reproducible across hosts, so
   there is no table for it).
3. **Image and session.** For an image: read and validate the manifest,
   check its tag (section 5.4), hash `image.qcow2` and check its header
   in the same read (section 5.4) and compare the hash, generate the
   guest files in memory from the key lines step 1 read and the host
   name and hash them (section 6.9), and compare that hash with the
   manifest's (invariant I7). Only this step knows a run's image, an
   existing session's included, so only a run on an image generates the
   files; a run on a blank or imported disk uses nothing from them: its
   result names no guest configuration, and a configuration the
   generator cannot map does not stop it. For an existing
   session: check that its directory is private (owned by the user, mode
   0700, not a symbolic link, by `File.lstat`); open its `lock` file,
   which creating the session makes, so a missing one means a damaged
   session and is refused, without following a symbolic link, which
   would make the lock another file's (a `lock` that is a link is
   refused); take an exclusive `flock` without waiting,
   failing if another process holds it; validate the session file; check
   its image the same way, and that the image's hash is the session's
   `image-sha256`, since its disk is an overlay on that image; and check
   its `disk.qcow2` as an image is checked: opened without following a
   symbolic link, owned by the user and writable by no one else on its
   open descriptor, and passing the image header check, so a session
   disk that another user could change, or whose header names a backing
   or data file, is refused before QEMU opens it (section 5.4). A
   session that
   does not exist is made under a temporary name beside its directory,
   `.cm2-session.` and six random characters, made with `Dir.mkdir` and
   mode 0700 (another name is drawn if that one exists), with its `lock`
   created and locked before anything else (section 5.5), and takes its
   name in step 10.
4. **Clock.** Choose B (section 6.7).
5. **Run directory.** Create it, or check the caller's: owned by the
   user, mode 0700, empty. Check that every socket path fits the
   platform's limit (104 bytes on macOS, 108 on Linux), and refuse a run
   directory whose path holds a `%`, which QEMU's log file name could not
   hold (below, *Escaping*). A directory the caller gave becomes the
   run's only once it has passed every check, and only the run's
   directory gets a result file or loses a file in step 12, so a refused
   one keeps whatever it held. One the launcher creates is the run's
   from its creation.
6. **Disk.** Create the disk QEMU writes: for a batch run the overlay
   `RUN/overlay.qcow2`, and for a new session `disk.qcow2` in its
   temporary directory, an overlay on the image or, with `-B`, a blank
   disk. Both are made with `qemu-img create -f qcow2 DISK SIZE`, SIZE
   being, for an overlay, the virtual size in the image's header
   (section 5.4), so `qemu-img` opens no file but the one it creates.
   DISK is absolute, so it cannot be read as a protocol prefix such as
   `nbd:` (QEMU `block.c`, `path_has_protocol`). An overlay stores no
   backing path: QEMU attaches the image as its backing node from the
   command line, whatever the overlay's header says (QEMU
   `block.c:3660-3665`; section 7.4), and qcow2 decides by the attached
   node where an unallocated cluster reads from and whether a discard
   leaves a zero cluster (QEMU `block/qcow2.c:2430-2433, 2502-2503`;
   `block/qcow2-cluster.c:1960-1985`). So an overlay behaves as one with
   a stored path would, passes the image header check like any disk, and
   a paired snapshot's copy of it names no host path
   (`design-snapshot.md` §6.3, invariant SN10). Either disk is then set
   to mode 0600, since `qemu-img` creates it under the umask, which may
   leave it too narrow for QEMU to open to write. A new session's disk is
   flushed through the drive's cache (section 5.5) before step 10 writes
   the session file that names it.
7. **Vector.** Build QEMU's argument vector from its two lists (section
   7.4), naming a new session's disk by its final path, and record the
   identity hash.
8. **Channels.** Create the felink pair and the control channel with
   `UNIXSocket.pair`, which sets close-on-exec on both ends (host
   measurements §10); for a run that takes or restores a paired
   snapshot, a third pair for QMP (`design-snapshot.md` §6.8); and with
   `-P`, the panel channel and the viewer's report pipe
   (`design-panel.md` §6.9).
9. **The viewer and the machine.** With `-P`, spawn the front-panel
   viewer first, with its end of the panel channel and the pipe's write
   end, and close the launcher's copies of both (`design-panel.md`
   §§6.9, 7.5). Spawn `cm2-emu serve` with one `-s KEY=VALUE` for each
   `machine.` line of the launcher configuration, `-E` with the bus
   timer's period from the table of machines' entry for
   `frontend.machine` and `-U` with `frontend.time-report-s` (sections
   5.7, 7.1), `-F`, `-I`, `-M`, `-n`, `-o`, `-O RUN/machine.snapshot`
   and `-R` as the run asks (section 10.5), and `-P 5` when the run has
   a viewer. Its descriptors are exactly 0 and 1 on `/dev/null`, 2 on
   `RUN/machine.err`, 3 its end of the felink pair, 4 its end of the
   control channel and, with `-P`, 5 its end of the panel channel
   (`close_others: true`); it gets a process group of its own
   (`pgroup: true`) and the launcher's environment, which can change
   nothing the machine computes. Write its process ID to
   `RUN/machine.pid` (section 5.5). The step ends by closing the
   launcher's copies of the machine's ends, whether the spawn succeeded,
   failed, or was never tried because `machine.err` could not be opened,
   so the control channel reads end of file when the machine exits, and
   the viewer reads it on the panel channel then, or at once when no
   machine holds the other end: a viewer cannot outlive a machine that
   never ran. Then run the loop below until `ready` and, with `-P`, the
   viewer's accepted report: the version line and `ready` are acted on
   as *Reports* says, and the report as `design-panel.md` §6.9 says. End
   of file, a mismatch, a report that fails or a signal ends the run
   `launch-failed`, with the last lines of `machine.err` or the viewer's
   diagnostic. A failed report is acted on only once the control channel
   has given `ready` or its end (*The loop*, step 5), so a machine that
   ended before `ready` gives the run its failure, since the viewer then
   failed only for want of HELLO (`design-panel.md` §6.9).
10. **Session clock.** For a session run, write H = B + A and
    `state running` into the session file (section 6.7, rule 3). A
    session that the run creates has its file written in its temporary
    directory, which then takes its name with `File.rename`; the rename
    fails, and so refuses the run, if a directory that is not empty has
    appeared there, and the directory that holds the session is flushed
    after it (section 5.5). Nothing but QEMU's spawn follows this step.
    Every change to the session goes through one object, the session's
    handle (`Session::Handle` in `session.rb`), which holds the lock,
    rewrites the file and undoes the run's changes; its first rewrite, this
    step's or a `time` report's read before it, counts as begun before
    it is tried, so a failed launch writes back the file step 3 read
    whichever step of the rewrite failed, the directory's flush
    included.
11. **QEMU.** Spawn QEMU with an exact descriptor map: 0 to 2 are the
    terminal for an interactive run, and `/dev/null`, `qemu.out` and
    `qemu.err` otherwise; 3 is QEMU's end of the felink pair, on which the
    vector opens vme-remote's socket character device (section 7.4); 4,
    for a session run, is the session's lock; 5, for a run that takes or
    restores a paired snapshot, is QEMU's end of the QMP pair; every
    other descriptor is closed (`close_others: true`). The environment
    is exactly `LC_ALL=C` and `TMPDIR` set to the run directory
    (`unsetenv_others: true`), so the user's environment cannot change
    QEMU's behavior. A run without `-i` puts QEMU in a process group of
    its own (`pgroup: true`), so a terminal's signals reach the launcher
    alone and the launcher decides what QEMU gets. An interactive run
    keeps QEMU in the launcher's group, because QEMU reads the terminal,
    and saves the terminal's mode first (`IO#console_mode`, of Ruby's
    `io/console`), which it restores once QEMU has been reaped
    (`IO#console_mode=`), so a QEMU killed in raw mode does not leave
    the terminal raw: the restore brings echo back at once, also when
    another process made the terminal raw (host measurements §10); while
    QEMU owns the terminal, every line the launcher prints ends in a
    carriage return and a line feed. A spawned child starts with an
    empty signal mask, also when the launcher itself started with
    SIGTERM blocked, and the default disposition of every signal the
    launcher handles (host measurements §10). Close the launcher's
    copies of QEMU's ends of the felink and QMP pairs at once, so each
    channel's end of file follows from its owner's exit. A spawn that
    fails sends `end` to the machine, which reports `ended not-begun`,
    and the run ends as *Failures before QEMU starts* says. For a run
    without `-i`, print the console socket's path to standard error:
    QEMU waits for a console client before it starts the VM (section
    7.4), so a run with no client waits until one connects.
12. **Serve and end.** Run the loop below until every child has been
    reaped (QEMU, `cm2-emu` and, with `-P`, the viewer, which the
    launcher ends with the end wait of `design-panel.md` §6.9, begun
    once `cm2-emu` has been reaped and the viewer's report accepted,
    whichever comes last) and the control channel has been read to its
    end, so no report the machine wrote is left unread. Then remove
    `RUN/machine.snapshot`,
    `RUN/restore.snapshot`, `RUN/vmstate`, `RUN/overlay.qcow2` and any
    staging directory the run made, whether or not an attempt ran, since
    a child can write its file after the launcher decided to end
    (`design-snapshot.md` §6.3) and a batch run's disk is discarded in
    any case (section 5.5); print the held warnings, write the result
    file (section 5.5), update the session (section 6.7: first H for the
    last `time` report read, if a pass that an exception cut short left
    it unwritten, then the clock's end) or, for a run
    that ran no guest, leave it as step 3 found it (below), remove the
    run directory if the launcher created it, the exit status is 0 and
    the result's `panel` is neither `lost` nor `killed` (section 5.5),
    close the session's lock, last, and exit with that status. Every way
    out of the run comes here, also a second unexpected exception
    (*An unexpected exception*), and each of these parts runs whatever
    the others did: a part that fails is reported, as a launcher error,
    and makes the exit status 1.

**Failures before QEMU starts.** A failure in steps 1 to 11 ends the run
`launch-failed` before QEMU exists, through `end_run` (*Ending the run*,
below), which sends `end` to a machine already spawned and closes the
launcher's copy of QEMU's end of felink, so that a machine that does not
read `end` still finds end of file there; the loop reaps it, and a
viewer already spawned as `design-panel.md` §6.9 says. The run then ends
as step 12 says, removing the run's files, the overlay included, and
writing the result file, but it does not update the session. The rule is
one fact the launcher derives once, whether a guest ran: none ran when
QEMU was never spawned, however the run ended before then (a failed
step, a malformed report, a signal, an escalation), or when the machine
reports `ended not-begun`, since a QEMU that exits before the machine
accepted its HELLO exits before its VM runs (section 6.7, after rule 5);
a restore whose resuming HELLO fails has run its VM only in the session
and on the copies the restore made, which this removes
(`design-snapshot.md` §6.4). The same fact makes the result's `end`
`launch-failed` (section 5.5). Once every child has been reaped, step 12
has the session's handle undo the run's changes with the lock still
held: a session the run created is removed, under its temporary name or,
after step 10's rename, first renamed to a fresh temporary name so that
no run can open it by its name while it goes; an existing session gets
back the file step 3 read, if a rewrite began. The lock is closed after
that. That covers a QEMU spawn that fails, a QEMU that exits before
HELLO and a HELLO the machine refuses alike. The run directory stays,
with `machine.err` and the result file, as for any failed run (section
5.5). A launcher killed before step 10's rename leaves the temporary
directory of a session it was creating, named `.cm2-session.` and six
random characters, which holds no session and which the user may remove;
one killed between step 10 and QEMU's start leaves the session in
`state running`, which the next run reads as an unclean end (section
6.7, rule 5).

`cm2-launcher restore` launches in the order `design-snapshot.md` §6.4
gives. It checks its arguments, the key, the paired snapshot's header and the
launch before it creates anything; then it creates the run directory
and, with `-S`, the session it restores into, under a temporary name as
for any new session, and copies the snapshot's three parts into them in
place of step 6, hashing each as it copies it (the machine half to
`RUN/restore.snapshot`). It starts the machine with
`-r RUN/restore.snapshot` and the launcher configuration's machine
settings as `-s` flags, which the machine checks against the
configuration its snapshot carries, and QEMU with the clock base the
snapshot records, `-S`, `-incoming defer` and the QMP pair, and joins as
`design-snapshot.md` §6.5 says before it serves.

**The loop.** The launcher is single-threaded. Its signal handlers only
append the signal to a queue and write one byte to a pipe, because a
Ruby handler's work does not end an `IO.select` wait by itself, while a
byte in a pipe the wait watches does (host measurements §10). Each pass:

1. waits in `IO.select` on the control channel, the QMP channel when the
   run has one, the viewer's report pipe while the report is undecided,
   and the signal pipe, for at most 100 ms and no longer than until the
   viewer's next deadline (step 6);
2. reaps every child that has exited, with `Process.waitpid` and
   `Process::WNOHANG`, and records its status;
3. acts on the queued signals (*Signals*, below);
4. reads the control channel once without blocking (`read_nonblock`),
   at most what its 2,048-byte buffer has room for, and acts on each
   whole report the buffer then holds (*Reports*, below), then, for a
   session run, rewrites H once for the last `time` report read, if one
   came since the last rewrite (section 6.7, rule 3); what that read
   left waits in the socket for the next pass, so a machine that writes
   without pause cannot keep a signal waiting;
5. reads the report pipe without blocking, keeping at most 128 bytes,
   and decides the report as `design-panel.md` §6.9 (*Start*) says once
   the pipe has given end of file or bytes that break the report's form,
   or the viewer's 10 s have passed (step 6). An accepted report is
   printed and written to `RUN/panel.url`. A failed one is acted on, the
   viewer killed and the run ended with its message, only once the
   control channel has given `ready` or its end. Waiting for that costs
   nothing, since the machine reads requests only in its session's
   `poll()`, which it enters after `ready` (section 5.9, *Order*), and
   it makes the channel's state final: a channel that ended without
   `ready` means that the machine failed first, and the run takes the
   machine's failure;
6. acts on the viewer's deadline once it has fallen. There is one at a
   time: while the report is undecided, 10 s from the viewer's spawn,
   which fails the report; and once the report has been accepted and
   `cm2-emu` reaped, whichever comes last, the end wait's, which sends
   the viewer SIGTERM 2 s after its start and SIGKILL 2 s later, unless
   the viewer has been reaped (`design-panel.md` §6.9, *End*);
7. then has the QMP client read what its channel holds, without
   blocking, and takes its whole messages one at a time, reading the
   control channel until a read would block before acting on each (the
   drain rule), so every report the machine wrote before QEMU made that
   message is acted on first (`design-snapshot.md` §6.3).

No step waits on anything but the `IO.select` of step 1, which ends no
later than the viewer's next deadline, so each deadline is acted on when
it falls. The 100 ms bound is a safety net for a child's exit, which
raises no event the loop watches once that child holds no channel the
launcher reads. Host time decides only when the launcher notices an
event, and the viewer's deadlines, never what the machine computes.
Writing a paired snapshot's parts runs inside one pass, at about a
second for each 2.8 GiB hashed (host measurements §10), longer when the
disk is slower. It is the loop's one step whose work grows with a file's
size, and it works in bounded pieces: it reads and writes 1 MiB at a
time and stops at a signal that ends the run and at the first byte the
control channel holds (*Before the loop*, below). So the loop acts on a
signal at once, and no report waits behind more than one piece, as the
guest clock's rule 3 needs (section 6.7); the look at the control
channel costs about 1 µs a piece, and the staged file's one durable
flush, when the copy is complete, 6 to 10 ms after 2.8 GiB on the
primary host (host measurements §11; `design-snapshot.md` §6.3).
Stopping costs no snapshot that could be published, since every report
the copy can meet discards the attempt anyway (`design-snapshot.md`
§6.3, *The copy and the loop*).

**Reports.** The report reader decides whether a report is in its place
from the reports before it and the requests the launcher has sent, and
from nothing else: whether an attempt or a joining runs does not enter.
It keeps a few facts: whether the version line, `ready`, `ended` and
`end` have come; which of `pause` and `check` are outstanding, each
from its sending until its answer, `ended` or the channel's end;
whether the launcher has sent `end`; the last `time`; and the warnings
held. A report is in its place when the second column holds:

| Report | In its place | What the launcher does |
|---|---|---|
| `cm2-control V` | as the first line, and nowhere else | V must be 1 (section 5.9, *Versions*) |
| `ready CONFIG T` | once, after the version line | checks that CONFIG is the hash step 1 read, so the machine runs the configuration the launcher derived the guest files and the window from, and, for a restore, that T is the paired snapshot's; then goes on to step 10 |
| `time NS` | after `ready` and before `ended`, NS above the last | keeps NS as the last time; for a session run, the pass then rewrites H by rule 3 of section 6.7, once for its last time (*The loop*, step 4); a rewrite that fails ends the run |
| `paused` | with a `pause` outstanding | begins the attempt (`design-snapshot.md` §6.3) |
| `checked` | with a `check` outstanding | the attempt |
| `ended REASON CODE STORE TEXT` | once, after `ready` | keeps its words for the result file and clears the outstanding requests; a STORE other than `none` whose number of digests is not the configuration's `sequencers` breaks the channel's rules as a malformed report does, with a diagnostic naming both counts, and the result file records none of it; unless REASON is `exit`, `interrupted` or `not-begun`, prints at once that the machine has ended the exchange, with REASON and TEXT, that the FEBI is disconnected and that the guest should be halted (after `not-begun` the launch has failed, and step 12 reports it); passes it to an attempt or a joining in progress (`design-snapshot.md` §§6.3, 6.5) |
| `warning TEXT` | after `ended` and before `end`, at most 64 | holds it, to print it as `cm2-launcher: warning: TEXT`, the text escaped as `\xNN` and unquoted, once every child has been reaped, so it never interleaves with an interactive console |
| `end FINAL CLOCK` | once, after `ended`; FINAL a number when CLOCK is `clean`, since a clean clock is BYE's | keeps its words for the result file; the machine closes the channel and exits next |

Once the launcher has sent `end`, it has abandoned any attempt and ended
any joining (*Ending the run*, below), so the reader checks the place of
a `paused` or a `checked` and then drops it: the machine may have
written it before it read `end`. It still acts on `time`, `ended`,
`warning` and `end`. Before that, a report in its place always finds its
consumer. An attempt begins at `paused`; it sends `check` only as it
enters Resuming, undecided, which it leaves only after `checked`,
`ended` or the channel's end, and it ends only after it has left that
state (`design-snapshot.md` §6.3). The joining sends no request, and an
`ended` or the channel's end reaches it while it runs
(`design-snapshot.md` §6.5). A report that found no consumer would be a
launcher bug, which raises (*An unexpected exception*, below).

The table is data in the launcher's control module
(`tools/frontend/lib/cm2fe/control.rb`), keyed by a report's first word,
and its keys are the report words of the protocol's own list,
`Control::REPORTS`, which the module checks when it loads, as `pair.rb`
checks the attempt's table (`design-snapshot.md` §7.2); the fake machine
of the tests writes from the same list. A malformed report, or one out
of its place, is a `cm2-emu` bug. The report reader closes its end of
the channel before it raises, dropping its buffer, so nothing the
machine wrote after the bad line is acted on, not even reports that
arrived in the same read; a version line from another build closes the
channel the same way. The closed channel is `end` to the machine
(section 5.9). The launcher then sends the machine SIGKILL and calls
`end_run`, which prints the report, escaped, sends no `end` on the
closed channel and sends QEMU SIGTERM (*Ending the run*). The order
keeps the machine from ending on its own first: a machine that reads its
channel's end serves on until QEMU exits, so it is still running when
SIGKILL lands, and QEMU gets SIGTERM only after it. The result's
message names the report and the exit status is 1 (section 5.5); its
`end` comes from section 5.5's table as for any run: an `ended` read
before the bad line is kept, a run without one reads `machine-lost`, and
one before QEMU's spawn `launch-failed`. Every text the launcher prints
from a report, `machine.err`, `qemu.err` or an exception goes through
the one escape of `shown.rb`, which writes the backslash and every byte
outside printable ASCII as `\xNN`; a quoted text also writes its quote
so.

**The control channel's end.** Every request goes to the control channel
through one function of the control module, and every read through
another. A read or a write that fails is the channel's end, as end of
file is (section 5.9), whatever its error: `Errno::EPIPE`, which a write
to a machine that has exited raises (host measurements §10),
`Errno::ECONNRESET`, or any other `SystemCallError`. A read that fails
ends the channel at once. A write that fails ends it after the bytes the
module can read without waiting, which is where end of file would come
once the machine has closed its end, so an `ended` the machine wrote
just before it exited is still read, and no later request is written.
The module closes its end, so the loop no longer watches it, and the end
reaches an attempt or a joining in progress as end of file would
(`design-snapshot.md` §6.3). The loop reaps the machine as always.

**Signals.** The launcher handles SIGINT, SIGTERM, SIGHUP, SIGQUIT and
SIGUSR1 from its start, and resets SIGCHLD to the system default before
it spawns anything: an ignored SIGCHLD inherited from the launcher's own
parent would make `Process.waitpid` fail with `ECHILD` and would pass to
every child (host measurements §10).

- The first SIGINT, SIGTERM, SIGHUP or SIGQUIT ends the run (*Ending the
  run*): `end` to the machine, which ends the run with reason
  INTERRUPTED and answers QEMU's later frames with DISCONNECT, and
  SIGTERM to QEMU once it has been spawned, which stops its CPU and
  exits between frames, sending BYE, so the clock ends cleanly (sections
  5.9, 6.4). QEMU's SIGTERM handling stops the VM without the guest's
  cooperation, so callers halt the guest first when they can (section
  6.11). SIGQUIT counts with the others because the terminal's Ctrl-\
  sends it to the launcher alone in a batch run, whose children have
  process groups of their own, and its default action would kill the
  launcher and leave its children running. The viewer gets no signal
  here: it ends after the machine, as `design-panel.md` §6.9 says.
- A second sends SIGKILL to each child the launcher has not reaped. The
  handlers append to a queue that the loop takes by swapping it for an
  empty one in an assignment that calls no method, and a Ruby handler
  runs only between method calls, so a signal that comes while the loop
  takes the queue lands on the fresh one, for the next pass, and none
  is lost. A
  QEMU inside a frame that the machine never answers cannot act on
  SIGTERM, because that frame holds the BQL (section 6.4), and a machine
  that never returns to its loop cannot act on `end`; SIGKILL ends both.
- SIGUSR1 asks for a paired snapshot in a run started with `-O`; the
  request waits until QMP is idle, and a run without `-O` prints that it
  ignores the signal (`design-snapshot.md` §6.3).

The launcher signals a child only while it has not reaped it, and its
one thread both reaps and signals, so that test is exact when the signal
goes out. A child that has exited keeps its process ID until its parent
reaps it, so no signal from the launcher can reach a process that reused
the ID.

**Before the loop.** Steps 1 to 8, and a restore's copies, run before
the loop, and act on a signal at the next check of the two functions
that do their long work:

- The one function that hashes or copies a file opens it through the
  input funnel (section 10.4), reads it in pieces of 1 MiB and checks
  the signal queue after each. Writing a paired snapshot's staged file,
  it also checks the control channel after each piece, with an
  `IO.select` that does not wait.
- The one function that runs a short-lived child, `cm2-emu config`
  or `qemu-img`, spawns it as the launcher spawns its other children, in
  a process group of its own with an exact descriptor map, and waits for
  it with `IO.select` on its output and the signal pipe, at most 100 ms
  at a time, so a child that hangs cannot hold the launcher, reading at
  most one piece of each output per wait, so a child that writes without
  pause cannot either. At a first SIGINT, SIGTERM, SIGHUP or SIGQUIT it
  sends the child SIGTERM, and at a second SIGKILL. It owns the child:
  whatever ends the wait, an exception included, the child has been
  reaped, killed first if it still ran, by the time the function
  returns or raises.

Either way the run then ends `launch-failed`, naming the signal, as
*Failures before QEMU starts* says; a SIGUSR1 stays queued for the loop.
From step 9 on the loop acts on signals, and the copy function, writing
a paired snapshot's parts, stops at a queued signal that ends the run or
at a byte on the control channel, which makes the attempt discard
(`design-snapshot.md` §6.3).

**Ending the run.** One method of `run.rb`, `end_run(reason)`, ends
every run that the launcher ends itself, whatever the cause: a failure
before QEMU starts, a signal, the attempt's or the joining's *end the
run* (`design-snapshot.md` §§6.3, 6.5), a QMP failure
(`design-snapshot.md` §6.8), a session file that a `time` report cannot
rewrite (section 6.7, rule 3), a malformed report or an unexpected
exception. It is the only code that sends `end`, so the report reader,
which drops what an abandoned attempt or joining would have taken once
`end` has gone out (*Reports*), reads that fact from the control module
itself. Its first call:

1. records the reason for the result's `message` (section 5.5);
2. abandons an attempt in progress, ends a joining in progress and drops
   a pending snapshot request (`design-snapshot.md` §6.3);
3. sends `end` to the machine if it runs and the channel is open, and,
   before QEMU's spawn, closes the launcher's copy of QEMU's end of
   felink, so a machine that never reads `end` still finds end of file
   on felink and ends. After
   a malformed report and after a first line that is not
   `cm2-control 1` the report reader has closed the channel already,
   which every version of the machine reads as `end` (section 5.9,
   *Versions*), so no `end` goes out; for a malformed report the
   launcher has also sent the machine SIGKILL, since a machine that
   breaks the channel's grammar cannot be trusted to act on `end`
   (*Reports*);
4. closes every end of the machine's that the launcher still holds, of
   felink, the control channel and, with `-P`, the panel channel, so a
   launch that failed in any step before the machine's spawn reads end
   of file on the control channel, and the viewer on the panel channel,
   and the run ends at once; step 9 closes them after the spawn, and a
   step added before it needs no closing of its own;
5. sends SIGTERM to QEMU if it has been spawned and not reaped.

A later call changes nothing; the escalations are a second signal
(*Signals*) and a second unexpected exception (*An unexpected
exception*), and both go through one function, which sends SIGKILL to
each child not yet reaped and records the machine's kill only when it
reached a machine not yet reaped, so a machine that had already exited
still reads as lost (section 5.5). From the first call on, the loop
routes nothing to an
attempt or a joining: the report reader drops what it would have passed
them (*Reports*), the loop drops every message the QMP client delivers,
and a QMP failure closes the QMP channel and changes nothing else. The
loop goes on until every child has been reaped, and step 12 ends the
run.

**An unexpected exception.** `run.rb` rescues, in one place around the
steps and the loop, every exception. One raised before QEMU has been
spawned ends the run `launch-failed`, as *Failures before QEMU starts*
says. One raised later calls `end_run` with the exception's class, its
message and the file and line that raised it, escaped, and the loop
goes on: the machine reports `ended`, its warnings and `end`, every
child is reaped, and step 12 writes the result file with that reason
as its `message`; the exit status is 1 (section 5.5), so a run
directory the launcher created is kept. A second exception from then on
sends SIGKILL to each child the launcher has not reaped, reaps them with
a blocking wait, restores the terminal's mode if QEMU had it, and raises
`Abandoned`, which leaves the loop for step 12. Step 12
is the same on every way out, so the result file is written, the session
left as its rules say and its lock closed whether the run ended by
itself, by a signal or by a launcher bug. Only the launcher's own death
leaves QEMU running unseen (*When the launcher dies*).

**When a child dies.** A QEMU that exits, normally or not, closes its end
of felink: the machine ends the session, EXIT after BYE and LOST without
it, reports `ended` if it has not, then `end`, and exits, and the
launcher reaps both. A `cm2-emu` that exits without reporting `end`
leaves QEMU to find end of file at its next frame; vme-remote detaches
and serves the disconnected image, and the guest runs on (invariant
I10). The launcher then prints at once that the machine ended, with its
status, and that the guest should be halted, and it waits for QEMU,
which goes on until the guest powers off or the user ends it; the result
reads `machine-lost`, and the clock ends uncleanly (section 6.7, rule
5). The order in which the two exit changes nothing: the loop reaps what
it finds.

**When the launcher dies.** Its children run on: the machine and the
viewer each in a process group of its own, and QEMU in one of its own
unless the run is interactive. The machine reads end of file on the
control channel, which is `end`: it ends the run with INTERRUPTED and
serves DISCONNECT until QEMU's BYE. The viewer reads end of file on the
panel channel once the machine has exited, and exits
(`design-panel.md` §6.8). QEMU holds the session's lock until it exits (host
measurements §10), so no second run can start a guest on its disk; the
user ends QEMU through its monitor socket or with a signal, and the
machine then ends too. Until then an idle guest's clock can run ahead of
host time (section 10.6). The session's clock stays as last written, and
the next run notes the unclean end (section 6.7, rule 5). A launcher
that dies during an attempt leaves the attempt's staging directory
beside the target, and a VM that the PAUSE or the attempt stopped, which
stays stopped until the user types `cont` or `quit` in QEMU's monitor
(`design-snapshot.md` §10).

**Standard error.** The launcher prints every line through one function,
which ends the line in a carriage return and a line feed while QEMU owns
the terminal. A write that fails, as to a pipe whose reader has gone,
stops the printing and changes nothing else: the run goes on, every
child is reaped, and the result file tells how the run ended.

**Escaping.** QEMU parses `-blockdev`, `-chardev` and `-device` values
as `key=value` lists separated by commas, so a comma in a path would
start a new option; a doubled comma stands for one comma (QEMU
`util/qemu-option.c`; `util/keyval.c`). One function renders every part
of the vector into its argument and doubles each comma in a path;
nothing else formats an argument. How a path is written follows from the
option that takes it, which one table of the vector's options gives, so
no part of the builder chooses an escaping. The identity form (section
7.4) is rendered from the same parts, with each file replaced by its
hash, so escaping never reaches it. `-prom-env` values, `-bios` and
`-pidfile` take their text verbatim (QEMU `system/vl.c`) and are not
escaped. `-D` takes a file name template: QEMU replaces one `%d` with its
process ID and refuses any other `%` (QEMU `util/log.c:211-229, 278`), so
the launcher refuses a run directory holding a `%` (step 5), and the
vector's builder stops on one as on a relative path. Every option that
names a socket uses `-chardev`, the console and the monitor by path and
felink and QMP by descriptor number (`fd=`), so one syntax covers them
all. `cm2-emu` takes its paths as separate arguments,
which no option syntax reparses.

**The session lock.** The lock is an `flock` lock, which belongs to the
open file and lasts while any process holds a descriptor for it. QEMU
inherits the descriptor as descriptor 4 and never touches it, so the
session stays locked while the launcher or QEMU lives: a launcher that
dies leaves the lock to QEMU, and a second run cannot start a guest on a
disk that a running QEMU still writes. On the primary host a lock taken
by a launcher outlives the launcher's SIGKILL while a child holds it as
descriptor 4, and is free once that child has gone (host measurements
§10). `cm2-emu` never receives it.

### 6.9 The image builder

`cm2-mkimage` (section 7.3) builds an image directory from the user's
media. It runs every boot through `cm2-launcher run`, so the image is
built on the machine definition that later runs it. The tool is
`tools/frontend/cm2-mkimage`; the library module
`tools/frontend/lib/cm2fe/media.rb` holds the table of its inputs,
`payload.rb` the recipe's members, pins and tape reader, and
`tools/frontend/guest/setup.sh` is the script it runs in the guest.
`tools/frontend/cm2-fetch` downloads the inputs (*Fetching the media*,
below).

**Inputs.** The builder takes its inputs from a media directory
(`-m`); the launcher configuration is its only other input (`-c`).

| Input | Published as | Pinned size and SHA-256 | Where to get it | What the builder takes |
|---|---|---|---|---|
| SunOS 4.1.4 CD image | `solaris112sparc.iso` | 329,297,920 bytes, `559c8455...`: the Internet Archive dump (research survey §10); the WinWorld image `7b9b092a...` is ignored with a message that names its damage | the Internet Archive, item `solaris112sparc` | the installation |
| ARC61 | `cmss61.zip` | 296,751,809 bytes, `ddf21d8b...` (research survey §11, §41) | Bitsavers, `bits/ThinkingMachines/CM2/` | from tape 1: the 41 base programs and 31 base headers of its runtime file, its `cm-required` tree and its examples; from tape 2: the Lisp bands and the `cm-optional` tree (below) |
| ARC611 | `cmss611.zip` | 60,615,199 bytes, `85ca0e10...` (research survey §11) | Bitsavers, `bits/ThinkingMachines/CM2/` | the runtime tree `cmss611/extracted/cm-runtime-6104/` (research survey §3.2), and from it the driver's `sys/cm_acct.c` and the symbol file `microcode-cm2/paris-ucode.mis`; its `cm-required` and `cm-optional` trees, which update the base release's |
| ARC612 | `cmss612.zip` | 124,283,886 bytes, `bdd2e67f...` (research survey §12) | Bitsavers, `bits/ThinkingMachines/CM2/` | the driver kit in `cmss612/extract/cm-runtime-6104/sys/`: `cm.c`, `cmreg.h`, `cmsoft.h`, `cmioctl.h`, `cmacct.h`, `nexus-code.h`, `attach.h`, `files.cm`, `MAKEDEV.cm`, `sun4-4.1.2/kern_exit.o.sun4m`, and two blocks of `sun4-4.1.2/conf.c` (below) |
| C* 6.0.3 tape | `cstar603.zip` | 2,615,366 bytes, `97de0fa6...` (research survey §66) | Bitsavers' mirror, `https://bitsavers.trailing-edge.com/bits/ThinkingMachines/CM2/` | optional: C* (*The optional packages*, below) |
| CM Graphics 2.0 tape | `graphics20.zip` | 18,754,737 bytes, `5004d063...` (research survey §66) | the same | optional: the CMSR library and the cmdisplay programs (below) |
| Prism 1.2 tape | `prism12.zip` | 7,875,701 bytes, `13e65cfb...` | the same | optional: Prism (below) |
| ANU's C\* exercises | `EX1.CSTAR`, `EX2.CSTAR`, `EX3.CSTAR`, `EX8.CSTAR` | 703, 488, 899 and 1,603 bytes, `8a1f9b56...`, `161aa6af...`, `a0a5ef3e...`, `4e5b29c9...` (research survey §66) | GitHub, repository `autcrock/ConnectionMachine2Exercises` at commit `3894c1a7...` | optional: the third-party programs (below) |
| UIC's prime sieve | `primes.cs`, `primes-cs.out` | 1,994 and 1,714 bytes, `82710249...`, `01eb18ad...` (research survey §66) | its author's course pages, `https://homepages.math.uic.edu/~hanson/` | the same |
| PARAGENESIS | `paragene.tgz` | 76,732 bytes, `a5671aac...` (research survey §66) | CMU's AI repository, `areas/genetic/ga/systems/paragene/` | the same |
| TMC's \*Lisp simulator F19, and the \*Lisp Timesharing User's Guide | `starsim.tgz`, `usrguide.txt` | 343,334 and 9,799 bytes, `0f87d791...`, `77c9cd30...` (research survey §66) | CMU's AI repository, `lang/lisp/impl/starlisp/` | the same |
| ANU's CM-5 \*Lisp tutorial | `tutorial.tgz` | 101,626 bytes, `1233069d...` (research survey §66) | the same, `tutorial/` | the same |
| NESL 3.1 | `nesl.tar.gz` | 623,511 bytes, `713f50c8...` (research survey §66) | CMU's SCANDAL project, `project/scandal/public/code/nesl/` | the same |
| launcher configuration | `-c` | read by the launcher's reader, its machine settings parsed by `cm2-emu config` (sections 5.7, 7.1) | | any launcher configuration whose machine settings the machine accepts and the guest configuration generator can map (below), and whose host name the generated files then hold |

The CD image and the three CMSS archives are required; the three
optional tapes' zips and the third-party programs' files are optional. The table of `media.rb`
marks each medium required or optional and gives the exact https
address it is downloaded from; it is the one list of the media, which
`cm2-mkimage` and `cm2-fetch` both read. The steps read only required media, through one
accessor that refuses any other, so a missing optional medium cannot
break them: an optional medium is installed by a stage of its own that
runs only when the directory holds it, and when it does not, the build's
summary and `build-info` name what was left out. The optional media's
hashes are those of the archive's record of the files it fetched
(`historical/archive/tmc-more/SOURCE.txt`). Bitsavers' own site refuses
automated fetches, so the table gives its mirror at
`bitsavers.trailing-edge.com`, which serves the same files, for the
CMSS archives and the optional tapes alike. The CD's address is that of
the file the Internet Archive's metadata for the item
(`https://archive.org/metadata/solaris112sparc`) lists, which is
published under a longer name than `solaris112sparc.iso`. The third-party
files' hashes are those of the records of `historical/sources/`, one
directory per program, and each site serves those bytes at the address
the table gives (CMU's AI repository is
`https://www.cs.cmu.edu/afs/cs/project/ai-repository/ai/`, its SCANDAL
project `https://www.cs.cmu.edu/afs/cs.cmu.edu/`, ANU's exercises are
served raw from GitHub at the commit).

**Reading the inputs.** The builder knows each medium by its size and
SHA-256, never by its file name. It lists the media directory, follows
symbolic links, and takes as candidates the regular files whose size is
a medium's; every other entry, a file of no medium's size, a
directory, a dangling link, is ignored with one line that says why. No
two media have one size.
If a required medium has no candidate, the build is refused before
anything is copied, with each missing medium's file name, size, SHA-256
and address, and the `cm2-fetch` command that downloads it into the
media directory. Each candidate is then read once: its bytes are
hashed as they are copied into `WORK/inputs/`, under the medium's name,
and every later step reads only the copy, so a file changed or replaced
after its check cannot reach the image. A copy whose hash is not its
medium's is removed and the file ignored, with the reason a known other
copy is refused or with both hashes; a file that cannot be opened is
ignored with the reason; one that changed since the listing, in size or
kind, refuses the build; a second file of a medium already
taken is ignored unread; and a required medium still missing then
refuses the build. Every refusal comes before any step starts, and so
does an output that exists. The recipe is written for these exact
bytes, so no other version of an archive can be built from; this is
stricter than the machine's own input files, which load with a warning
unless the strict switch is on (design §1.3). The copies take about
800 MB of the work directory's file system, and are removed when the
build ends, whether it succeeds or fails. Because the copies are pinned
by hash and size, the host's own `unzip`, `tar` and `gzip` read the
archives, started with an argument vector and never through a shell;
the builder itself reads only the one format no host tool reads, the
SIMH tape image, and checks what it takes against the recipe. QEMU reads
the CD's copy. A symbolic link in the media directory is safe to follow
because only the copy, whose bytes were hashed, is ever used.

**Fetching the media.** `cm2-fetch [-bL] dir` (section 7.3) downloads
the media into a media directory, each under its file name of the
table; `-b` takes the base (required) media alone, and `-L` lists what would
be fetched, with sizes and addresses, and fetches nothing. It checks,
by size and SHA-256, a file already in the directory under a medium's
name: one that is the medium is kept and not fetched again; one that is
not is reported, with the reason a known other copy is refused or with
both hashes, and left alone, never overwritten, since it is the user's
file. A line then gives the total to fetch, and every other medium is
downloaded after a line that gives its file name, size and address. A
download is untrusted data until its bytes are checked. `curl` fetches
it, started through `Child.spawn` with an argument vector; it reads no
`.curlrc` (`-q`), fails on an HTTP error (`--fail`), follows redirects
over https only (`--location`, `--proto =https`, `--proto-redir
=https`), gives up on a stalled connection, and stops at the medium's
size (`--max-filesize`, which an older `curl` than 8.4 applies only to
a size the server announces; the size check below catches the rest).
Its standard output is a new temporary file in the directory, created
by `Files.create_exclusive` under a dot-name. A failed download is
tried again, up to three times in all, each time into the emptied file:
`curl`'s own `--retry` would append the second try to the first, since
it cannot truncate a descriptor it was given. Once `curl` succeeds, the
size and SHA-256 are checked on the same open descriptor, and only a
match is flushed and takes the medium's name, by `link(2)`, which fails
rather than replace a file that took the name meanwhile; on a file
system without hard links the file is renamed once the name is checked
free. The temporary name is removed however the download ends, a Ctrl-C
included, which reaches `curl` through the process group; so no partial
file is ever under a medium's name, and a rerun fetches exactly what is
still missing. The tool exits 1 when a required medium is still missing
at the end, and 0 otherwise: an optional medium that could not be
fetched is reported and does not fail the run, as the build leaves its
package out. The media directory is the user's own; in one other users
can write, a file could be swapped in between its check and its naming,
which `cm2-mkimage` still refuses, since the integrity of what the build
installs never rests on the transport: it hashes every input again as
it copies it. `curl`'s progress and diagnostics reach the terminal as
`curl` writes them, the one output of the front-end tools not escaped
by `Cm2fe.shown`; with `--fail`, `curl` prints no text of the server's.
`curl` is used rather than Ruby's `Net::HTTP`, which follows no
redirect by itself: the Internet Archive answers with a redirect to the
server that holds the item, and `curl` follows redirects under one
protocol rule, with stall detection and a progress bar, without code of
cm2's own.

ARC612 lacks `cm_acct.c`, which its `files.cm` lists. The builder takes
it from ARC611's copy of the same kit, as the kernel of research survey
§10 was built.

**The `conf.c` blocks.** SunOS 4.1.4's `sys/sun/conf.c` needs the
driver's two additions, which the builder takes at build time from the
kit's `sun4-4.1.2/conf.c`: lines 799 to 811, the declarations of the
driver's entry points, from `#include "cm.h"` through the `#endif` that
closes them; and lines 1345 to 1349, the driver's entry in the
character-device table. The recipe records each block's line range and
the SHA-256 of its lines, line feeds included, never the lines
themselves, and the builder refuses a block whose hash differs. The entry
is commented as index 105, which 4.1.4 gives its audio device; the
builder writes the comment as 110, the index the entry takes at the end
of 4.1.4's table (research survey §10).

**The base release's programs and headers.** TMC's installation order
puts CMSS 6.1 on first and the 6.1.1 patch after it (TB92 p. 1; II611
p. 3). *Inference:* a 6.1.1 site therefore kept the 6.1 programs and
headers the patch does not replace. The image holds the same (decision
M11, section 17.2). They exist only in tape 1's runtime file. ARC61
stores that file as a tar archive, inside a SIMH tape image, inside the
zip entry
`cmss61/tape1/cmss61tape1.tap`, the first of the tape's three readings.
That reading's 17 failed reads cost the tar archive 512 bytes each,
counted between any two of its headers, which leaves eight members short
(research survey §41, finding 4). The builder takes the base members, the
programs and headers, in three steps, each checked against the recipe:

1. *The tape image.* `unzip -p` writes `cmss61/tape1/cmss61tape1.tap`
   into the work directory, where it must be 94,537,812 bytes long.
2. *The filled runtime file.* The tape reader takes the image as a
   sequence of 32-bit little-endian words and accepts exactly three items:
   - a data record: the word 512, 512 bytes of data, and the word 512
     again;
   - a tape mark: the word 0, which ends a tape file;
   - a failed read: the word 0x0000FFFF twice, with no data between
     (research survey §11, §41).

   Every record on tape 1 holds 512 bytes, so a failed-read word is never
   a record length. The reader reads from the start of the image to the
   tape mark that ends tape file 2, the third file, and no further.
   Anything else on the way, an image that ends first included, stops it
   with a diagnostic that names the offset. It copies tape file 2: for
   each data record it appends the record's 512 bytes, and for each failed
   read 512 zero bytes in the lost bytes' place. Before each append it
   checks that the file will not pass 91,090,944 bytes, the recipe's
   length for it. The file must then be exactly that long and match the
   recipe's SHA-256 for the filled runtime file,
   `7d5ccd2a6531a0c51a483f630914f77598b5a4512cd92aef00e1551d6f1e11ba`
   (research survey §41).
3. *The members.* With the zero blocks in place, every header sits where
   its predecessor's length puts it, so the walk reaches the archive's end
   (research survey §41, finding 4), and the host's `tar` reads the
   filled file. It extracts the recipe's members by their names in the
   archive, which carry a leading `./`, and the builder checks that each
   is a regular file of the recipe's size and SHA-256. A member that is
   missing, or fails a check, stops the build with a diagnostic that names
   it. The recipe lists none of the eight short members, so no zero block
   reaches the image.

The recipe's base members are the 41 programs of `bin.sun4/` and
`etc.sun4/` that research survey §41 selects (findings 7 to 10):
- ARC611's tree has none of them at its path or under a name TMC's
  installer maps to it;
- reading 1 read every record of each;
- at least two of the tape's three readings hold the same bytes.

| Member | Mode | Bytes | SHA-256 |
|---|---|---:|---|
| `etc.sun4/cmidletime` | 0555 | 327,680 | `5053502681ef4717ebb0b41e7aa40ab0703f9f04ae38e3a9f790e3d3652136c9` |
| `etc.sun4/cmdiag` | 0555 | 5,389 | `2ebfde674da26d2ebf3ba96d32b1412bce688d4a670a1926e3babfcdcabeb393` |
| `etc.sun4/using-cm` | 0555 | 360,448 | `0bcd2e2e4abbaa4da9a15dcbc1bd22006ae5cf2e747b0ddbddefcf01d4588031` |
| `etc.sun4/cmacct` | 0555 | 2,095 | `5129a027fc95c1fdda2041d2f1ee9d35b828ebc47b40bb11737a7e2c0b8c151c` |
| `etc.sun4/thermal` | 0555 | 114,688 | `0fa4ed0b5b6880a327885b26106e2fdde2f7d6532bda72d0561603dbb1997e4d` |
| `etc.sun4/run-ts-daemon` | 0555 | 3,078 | `27db45cee33c620e5a4ed7aaaa77413d8d8b1cb23ec20cc53f73b95187bd3f7e` |
| `etc.sun4/fstest` | 0555 | 1,032,192 | `622be361fabff798b716e9d040e6092d6dffb1ec89cb1d30a9264424232c2ac4` |
| `etc.sun4/cmfsdebug` | 0555 | 548,864 | `a87e3de51f2c9315672869deb56ecb62d75922645ae5662f51496b0b2eb62f32` |
| `etc.sun4/cmfs_geometry` | 0555 | 925,696 | `422337b9b7f870c561f165c602ceb76f0bc4377fd410912de087c3dcdd825393` |
| `etc.sun4/cmmknod` | 0555 | 598,016 | `06980a2b04b35ec1066da7503db87a2e2f3d51be8b9cef26e8576605f0166752` |
| `etc.sun4/CMMAKEDEV` | 0555 | 1,533 | `2a6725cceb53545a75f84c14f416c94d439711609246281f1f6e3111a7727b66` |
| `bin.sun4/restart` | 0555 | 565,248 | `b7d1dd8ebeac61b35bd31940437f1a85feebe20c09b9ca8ecd27bb4dcd12a955` |
| `bin.sun4/cm` | 0755 | 311,296 | `6115d0c4a54145a8cde694a7746cae2036817345e3a6e95265f1b379258c0630` |
| `bin.sun4/cmcoldboot` | 0755 | 335,872 | `c2d91dcb7312f2e373744a6d10a481a19733ee9e9fd3480ac74661a8bcc9b79b` |
| `bin.sun4/cmdetach` | 0755 | 327,680 | `547b938bfd37035f8524879e03ce92b42b8ecd6ce2879e1f6d907b311942df2a` |
| `bin.sun4/cmfinger` | 0755 | 335,872 | `7d5659ddeb4b91a26d498aebfa9f83794135ac5c675a988253a2e5d7ad938968` |
| `bin.sun4/cmps` | 0755 | 565,248 | `90253bd43681b0476e5639878d988671051c14cf2934253080bc35392c131766` |
| `bin.sun4/cmprintshmem` | 0755 | 286,720 | `64dfb7efc3c41f1eb9f60c0ab0bd429a694d25f6757f60efd54e2e96f92c93bb` |
| `bin.sun4/cmsetsafety` | 0755 | 286,720 | `4d92793de3569a41851eb91280e7636453f66ac559d7365ec0680e9cdd876c6d` |
| `bin.sun4/cm-config-lookup` | 0755 | 294,912 | `60e14b81e6d7fa61d4d61cd30c06670f7a55338c187f6fb83050d1b038f5ab3a` |
| `bin.sun4/cmusers` | 0755 | 335,872 | `7d5659ddeb4b91a26d498aebfa9f83794135ac5c675a988253a2e5d7ad938968` |
| `bin.sun4/cmtime` | 0755 | 122,880 | `01b48943be72dc5ae52c60ee7ffb9056fa15dce90c2b91b3bdfdfee9cafa6c61` |
| `bin.sun4/cmnice` | 0755 | 357 | `efdbcc35ef1d3b1dba396fe101f4258cdbadfe62cd16faf18c15d642ce738c3f` |
| `bin.sun4/impass` | 0555 | 229,376 | `2db99ce20f5ab5d5430bf37924bb52c56e645d95ccead89ee9535e0a6be2d43b` |
| `bin.sun4/implib` | 0555 | 32,768 | `3a839be2abb5e81fc8f501586ad760a5870e3d101c0204dc2ed5c8f4f35b5f2b` |
| `bin.sun4/cmdf` | 0555 | 581,632 | `0d3e26983b3368f7a48d121605378440f0acbcaca81600861b9e2f6e875440f8` |
| `bin.sun4/cmdump` | 0555 | 1,204,224 | `2c7e9f78b723b4e2706d7ea4dfc5c527a11cbc7e1503c2ff63a441c7c3891e20` |
| `bin.sun4/cmrestore` | 0555 | 819,200 | `42cd462454bf7aa1b8349dd12ef65802becb467631c2355bcda71466cae75d29` |
| `bin.sun4/cmdu` | 0555 | 933,888 | `8e98621afa3291b149286fda912044e67f9765874f5ca59bf50bfb2d4224e1df` |
| `bin.sun4/cmglob` | 0555 | 909,312 | `b2e0aba2c04195c03cefed6715ffd179822c299b171269bd91811039d889073a` |
| `bin.sun4/cmln` | 0555 | 638,976 | `b26b054fb83a84d78752fdd617a1c2636fa36050aac8d35aa32a21585b6915be` |
| `bin.sun4/cmls` | 0555 | 933,888 | `1a43fe5ef72220c5fff6578f5a053ede8450d9ac6e7fab62a571e5ef8ce59a15` |
| `bin.sun4/cmmkdir` | 0555 | 614,400 | `9b294ef55a3e54fe2a842e0600ac2118d08b7746d04301c236a8cce2a5c1913a` |
| `bin.sun4/cmmv` | 0555 | 1,040,384 | `8d9c9f692ffb637a3c42af65d00a861db83e000fa44be94592768cc1cb53fde4` |
| `bin.sun4/cmrm` | 0555 | 974,848 | `08ffd85f81bb36f162ecf3ab44258a4ac980d68feefedaa72082bb98434e25c0` |
| `bin.sun4/cmrmdir` | 0555 | 614,400 | `dfeba926f68d6d61dd1e7b19e072c1f5fa9b2677f509b916e17bf490e50b20bf` |
| `bin.sun4/cmtruncate` | 0555 | 606,208 | `e5926111e8442dbc604ab7b1e369d89b78fe3d308b6bfd22815a4d37aafca1e6` |
| `bin.sun4/cmchgrp` | 0555 | 974,848 | `03b5e1cc26ecc49ecc9377a9a4ae63849dc9a4197ce45236b59a5cc6292f1bc2` |
| `bin.sun4/cmchown` | 0555 | 974,848 | `d685d54d9243b8067c6797ebdaf6d5e9436db7b6f51508d40297c7604aaec21d` |
| `bin.sun4/cmstat` | 0555 | 622,592 | `a1e53e050c0fa080140c47d46015d6d3d90c17a69b11bb25054111090c3091e4` |
| `bin.sun4/impload` | 0555 | 450,560 | `de24cbe639a9f50c7093dd8d127d7ad5254010c851d9c9a7a60a1655acdb2817` |

The names in the archive carry a leading `./`. Mode is the permission
field of the member's tar header, and setup step 7 installs the program
with it, owned by root.

The recipe's base headers are the 31 headers of the runtime file's
`include/cm/` that ARC611's `include/` lacks. ARC611's 13 headers are
kept: 11 replace the base release's of the same names, and 2,
`ckpt-fort.h` and `cmrt.h`, are new in 6.1.1. TMC's installer put the headers in
`/usr/include/cm` [ARC611 `install/install-cm-bss`]; the image's
`/usr/include/cm` is the runtime tree's `include/` (setup step 6), so
each header goes there under its own name, and `<cm/cmfb.h>`, which
TMC's graphics headers include, resolves. Each header's bytes in
reading 1 are those the merge of the tape's three readings gives it
(research survey §41;
`.research/archive/cmss61-zip/x-runtime/merge/file02-merged.walk.txt`),
so no failed read touched it. Mode is that of the tree's other headers
(*labelled choice*).

| Member | Mode | Bytes | SHA-256 |
|---|---|---:|---|
| `include/cm/attach.h` | 0644 | 6,928 | `f8d4435b101e79b18cd58b5d294dac04abaefc191fa49c8bf6f706f239673869` |
| `include/cm/cm_attrfile.h` | 0644 | 2,864 | `ec5a96817d096ce07b2f2a3a1904b4378a71c1b66309398bfe9ef4fbc2de1cfe` |
| `include/cm/cm_compat.h` | 0644 | 4,664 | `0eb31c52c0526ca275d8a33ce117359df2e8b68289c7caf96032686ebf2e7f61` |
| `include/cm/cm_conf.h` | 0644 | 2,061 | `57b5a456d8dc2d2145af449801ee80dda6e6e5e2e01b372d6d6f0b9423b3def8` |
| `include/cm/cm_config.h` | 0644 | 10,109 | `0396baad17285a36a58687927610f47c8c0381692dfd4e8d8a77cb8480f78dd7` |
| `include/cm/cm_dir.h` | 0644 | 1,915 | `c2da322ee5a2b8f35c83412fd160893a108d3c08dbf2be25ac5dea038df2c2d3` |
| `include/cm/cm_errno.h` | 0644 | 13,502 | `ab7df8052dd080ba46b1b1f9150bd03f97591f1d5e2a7108e16c436ed9acb489` |
| `include/cm/cm_file.h` | 0644 | 4,163 | `ed21b87242087775a867d43f2eeee750036743a762aea3de588e15f8fabeb2c4` |
| `include/cm/cm_fs.h` | 0644 | 1,369 | `b5e37c9c7cc4370bd5b42f2d2e17bf6a3b3ba99786313c3520fd5828e17ca0a1` |
| `include/cm/cm_ioctl.h` | 0644 | 2,055 | `2c6410d258a2bf5b4a12ed7adaf675c3f3e08a8cdeb94b632d40480d0af303f1` |
| `include/cm/cm_log.h` | 0644 | 9,037 | `bcb48d924ee51072066efb1267212adb9ab4d56935dd622aa81900ec6e4666bf` |
| `include/cm/cm_memory.h` | 0644 | 645 | `3ed3c46ae57e7a1cbfefe7351faa83e36433bc8e9ca46426930cac969d9ca7d9` |
| `include/cm/cm_mount.h` | 0644 | 1,551 | `75902fb0a8a41bb6da159090577658c1e3ca2c76ca46b7dee833751b140616e5` |
| `include/cm/cm_mtio.h` | 0644 | 1,365 | `63b09db63ef754dabbbea6b7acd2f76b8801f9ea8813ff1ed1dac590268c5930` |
| `include/cm/cm_param.h` | 0644 | 6,164 | `f7bd35ec9865d0f3152a7e3380d7afddc5c5b65de1150af34611d43b08616f6c` |
| `include/cm/cm_stat.h` | 0644 | 3,682 | `8c9db6cf264be75557f95556d35d408c592e30fdf3a94bf2215f0e3cc710cb46` |
| `include/cm/cm-interface.h` | 0644 | 5,781 | `263b08d3b3476eb75c8b4441177213fb04e23fd3de967d6eb297c5da49ea5bb7` |
| `include/cm/cmfb.h` | 0644 | 13,053 | `ad9e67f421524da922644cef94f321043e01f0cc4ecc25099ab26b467d799fd4` |
| `include/cm/cmfs_in.h` | 0644 | 2,329 | `8550533fde03c4340773fbce521b3b8cb330994c67e760c73b81db77a3d28218` |
| `include/cm/cmfs_socket.h` | 0644 | 2,164 | `e7cc0006a76cb946d882a06790a2db469855cf383a67d7b7fa21968958dd8a0d` |
| `include/cm/cmfs.h` | 0644 | 3,955 | `9d8f47747c4bde91faa49eb5772ebb2dac6c5d6c6631eb07d2bc39bd4f3f1cc9` |
| `include/cm/cmreg.h` | 0644 | 11,703 | `9bd0107abcf4c6ed01df2249dc22a8ec6e765191dd57f61c913421c2e3612af5` |
| `include/cm/cmssl-fort-paris.h` | 0644 | 3,381 | `af24def7c4e4e8a8fd060f15fe841a237aefb8edbb4200d8e5425f58c4751f7f` |
| `include/cm/cmssltypes.h` | 0644 | 2,741 | `0f25cc17b9be5d18138cbc5a6cc16cfc967f81600d474742af446b6ee5dd638d` |
| `include/cm/febi-code.h` | 0644 | 2,092 | `38a22fbcfee8680377a04809fd3c19621deeda4c7dbf9c1eb6b9945bb12a52f9` |
| `include/cm/field-decoding.h` | 0644 | 3,339 | `682cf5de504173168744f166b76329dc5b78211d517d0a06b31ea9b05d6b7a88` |
| `include/cm/hippi_ioctl.h` | 0644 | 4,756 | `6c372beed42a7c9945d35d97eaaf899ebeab7180e3ce1a430632014eab9ef41b` |
| `include/cm/impmacros.h` | 0644 | 27,731 | `a9a7c3119fe257125644987847327b552de1d8dd57999876701cd33405230bb3` |
| `include/cm/nexus-code.h` | 0644 | 5,060 | `75941604b46d88b28da4e85e5eb429f3ec933d717e75239c2fcbc3674fd0b364` |
| `include/cm/paris-configuration-fort.h` | 0644 | 16,325 | `7911c690d1515197dac9894f90ee24de10484056078ef7755a0621e0de75e289` |
| `include/cm/ufb_ioctl.h` | 0644 | 1,096 | `cce5864bc20bff0ed8e0324c668d7e0512f3ddcbfcd6babb2fe3d01d0fc3cc75` |

Left out, with the reasons (research survey §41, §42):
- The eight short members lack records in the first reading, which the
  builder reads. The tape's other two readings lost all but two of those
  records, one of `cmfind`'s and the one `conf.c` lacks, so seven stay
  short in all three (survey §42, finding 7):
  - `lib.sun4/libparis-pg.a`;
  - `lib.sun4/libtoolkit.a`;
  - `lib.sun4/libcmrts-1.1-CM2-6104_p.a`;
  - `etc.sun4/coldboot-paris-6104`;
  - `bin.sun4/cmfind`;
  - `bin.sun4/cmchmod`;
  - `sys/sun4-4.1/conf.c`;
  - `nqsbin.sun4/qdev`.

  Of these, only `cmfind` and `cmchmod` are programs ARC611 lacks.
- `etc.sun4/coldboot-paris-6104` and `etc.sun4/ts-daemon-6104` are the
  programs ARC611 ships as `etc.sun4/coldboot-paris` and
  `etc.sun4/ts-daemon`, the names TMC's installer links to the suffixed
  ones [ARC611 `install/install-cm-bss`].
- ARC611 ships every base library, under the same name or under the
  versioned name the installer gives the base's copy. It also has every
  member of the base's `nqsbin.sun4/` and `nqslib.sun4/`.
- The rest of the runtime file is not program code: the driver kit,
  microcode, headers, manual pages, lint libraries and installer. The
  image takes its driver kit from ARC612, and its microcode and the
  headers the base and ARC611 share from ARC611.

**The other tape files.** The same tape reader, with the same checks,
reads four more tar archives out of ARC61's two tape images, each pinned
by its length and SHA-256 with its failed reads filled. Their roles and
destinations are the tape table's in TMC's installation guide [IG61
p. 42]:

| Tape image | File | Bytes | SHA-256 | Contents | TMC's destination |
|---|---|---:|---|---|---|
| `cmss61/tape1/cmss61tape1.tap`, 94,537,812 bytes | 3 | 1,612,800 | `f3074677331f8e26820da632399e1f8a4cf6ee4f3dcdb7e6327aa5a738ac34c7` | `cm-required`: the Lisp configuration files, the band patches, `dfs` | `/cm` |
| the same | 4 | 193,536 | `3d113510a6ccc72bf9278bc6389fdc95d8eca7a4184c8ecb41c25b486cc95870` | `examples`: the C/Paris programming guide's examples and the `cm-logger` sources | `/usr/cm/examples` |
| `cmss61/tape2/cmss61tape2.tap`, 99,394,992 bytes | 1 | 45,932,544 | `27b9706ba8b6668fd4da0fb060ba4c630e10665d54555b44a2180d4894a0b601` | `bands.sun4`: the four Lisp bands, each a `compress` file | `/usr/cm/bands` |
| the same | 2 | 47,351,808 | `4e4dfc370c64c93456f0ab7e75f0c82b60593e189ac32b2ad6d58dc7f563eaf4` | `cm-optional`: the Lisp sources and compiled files of TMC's Lisp software | `/cm` |

Tape 2 holds only the three items of tape 1 (measured with the builder's
reader). Of these four files only the `cm-optional` one lost a read:
the 512 zero bytes fill the last 72 bytes of
`utilities/f6102/cm-types.sbin4`, the file research survey §17.6 found
damaged from its byte 1,024. The layout leaves that file out, so no zero
block reaches the image. The `cm-optional` archive's tar entries are all
files and directories; so are the others'.

**TMC's `/cm` tree.** The bands read the machine description from
`/cm/configuration` [IG61 p. 8], and TMC's installer puts both
`cm-required` and `cm-optional` in `/cm` [IG61 p. 42]. The two trees
share no path. The payload's `cm/` is tape 1's `cm-required`, then
ARC611's `cmss611/extracted/cm-required/` over it, then tape 2's
`cm-optional`, then ARC611's `cmss611/extracted/cm-optional/` over it:
TMC's order, a release and then its patch (TB92 p. 1; II611 p. 3).
ARC611's `cm-optional` holds the *Lisp examples of 6.1.1, missing from
6.1, in `starlisp/interpreter/f6101/` [ARC611
`extracted/6.1.1-patch-release-notes` §7.1], among them
`cellular-automata-example.lisp`. Each tree is extracted into the work
directory, its directories made 0755 and its files 0644, since TMC's
tapes store every directory read-only and ARC611 every member 0777, and
then merged into `cm/` by renaming: a file over a file of the same path,
a directory into one that exists, and a whole directory where none does;
anything else, or a file and a directory at the same path, stops the
build. TMC's sources hold no program the image runs. The payload's
`cm-examples/` is tape 1's examples, with the same modes.

**The Lisp bands.** Tape 2's first file is a tar archive of four
`compress` files, `./starlisp.Z`, `./starlisp-ts.Z`,
`./starlisp-simulator.Z` and `./lisp-paris.Z` (research survey §17.1).
TMC's installer reads them into the bands directory and leaves the user
to run `uncompress` [IG61 p. 8]. The builder expands them on the host
with `gzip -dc`, which reads that format, into the payload's
`cm-bands/`, and checks each expanded band against the recipe, as it
checks a base program; the image then holds them ready to run. Each is
mode 0755.

| Band | Bytes | SHA-256 | What it holds [IG61 p. 8] |
|---|---:|---|---|
| `starlisp` | 43,835,392 | `2a3a807b1d3a8545f40c06812ad06639f67b7b574b11d31e2be09ab44f9e30a0` | Lucid Common Lisp with all of TMC's Lisp software: Paris, *Lisp, the diagnostics |
| `starlisp-ts` | 27,844,608 | `c7644da1f3b9ef376d8b78263805949c2b4e0929e097ed720d98529744411f6b` | the same without the diagnostics, for time sharing |
| `starlisp-simulator` | 9,297,920 | `8dbcd2e7f0582efd26b97fbce1ea2d497fea7cc6670efd113574c6e526ba9a2d` | the *Lisp simulator, which needs no CM |
| `lisp-paris` | 32,825,344 | `8415911825fe22ca70bfd655f7042249975edd7fdfa19939c403a9881c731941` | Paris and the diagnostics |

`cmdiag` runs the diagnostics in `lisp-paris`, or else `starlisp`, from
the directory the base configuration's `BANDS-DIR` names [tape 1
runtime file, `etc.sun4/cmdiag`].

**The optional packages.** Each optional zip holds Bitsavers' burst of
its tape: every tape file as a plain tar archive, a member of the zip's
`burst/` directory (Graphics: `burst2/`, the burst of the second of its
two reads) named by the file's number, and member `00000` the tape's
file table, which names each file's role and TMC's default destination
(research survey §66). The builder reads the tar archives it needs, each
pinned by its size and SHA-256, with the host's `unzip` and `tar`, and
lays each package out in the payload as the package's own installer
lays it out from its tape; setup step 7 makes the links the installer
makes. TMC's installers are `csh` interpreters of a database of
commands and questions, driven by a script that reads a tape drive, and
are not run, as the runtime's are not (below). Each package goes on
`/home`, the file system with room for it, and the paths the installers
use elsewhere are symbolic links. A stage reads only its own medium, and
the payload holds a package's tree only when its medium was there.

*C\* 6.0.3* goes to `/home/cs` [CS603 = `cstar603.zip`; its file table and
database `6.0.3`]:

| Tape file | Bytes | SHA-256 | What it holds | In the image |
|---:|---:|---|---|---|
| 1 | 129,024 | `e881a26ea1ca2b33b6683136e3dc0574bfb51ba978525da412a08b9722703c9c` | the installer, its database, the driver's template `cs-template`, the release's bug update and notes | the driver `bin/cs`, made from the template; the notes in `doc/`, linked from `/usr/cm/doc` |
| 2 | 1,290,240 | `f014726cdfea65fb7d5d01b28515d58c7128359cb64437fffde3717961ce0614` | the compiler, `cstar-6.0.3` | `bin/` |
| 3 | 129,024 | `21bf7e44d40c7c0a2a751e8b808357c66cd02a368abfc3c2eb300d81bd4999c2` | the headers, `cs/6.0.3/` | `include/` |
| 4 | 1,096,704 | `d74661b21a4bc06bb81513c40f68c90d9ca1cf159d1f55211fae330bbdbe90b3` | the run-time libraries `libcsrt-6_0_3.a`, `libcsrt-pg-6_0_3.a`, `libcsrt-cmpg-6_0_3.a` | `lib/` |
| 5 | 64,512 | `f9b58e01f037d9c99fa4937747def8d17fde94aaf00a20318e759bc38e41deda` | the manual pages, `cs.l` and the headers' | `man/`, each linked into `/usr/local/man/manl` |
| 6 | 64,512 | `9c4e6e89950a47e9676988f326daa40e7b5b54db941e51b36249fa8583b31e03` | the examples, `maze.cs` and `julia.cs` among them | `examples/` |
| 7 | 2,128,896 | `d66d966659b203db60c533e85980384621b5ff280753fb0a1b8dc000eb51d0d6` | the contributed software, the simulator's Paris library `libparis2sim.a` among it | `contrib/` |

- The driver. The database replaces each of the template's symbols, a
  literal `$NAME_SYM`, with an answer: the compiler's path less its
  version, `/home/cs/bin/cstar`; the run-time library's directory,
  `/home/cs/lib`; the Paris and Prism libraries' directory,
  `/usr/local/lib`, where the runtime's and Prism's links are; the
  libraries' base names, `csrt` and `paris`; the headers' directory,
  `/home/cs/include/cs`; the CM headers' parent, `/usr/include`, whose
  `cm/` is the runtime's `include/`; the architecture, `sun4`; and the
  default release, `6.0.3`. The builder pins the template by its SHA-256,
  fills it the same way, and refuses a template that lacks a symbol.
- The libraries' unversioned names are linked to the versioned ones,
  and `ranlib` rebuilds each library's table, as the database does; the
  contributed libraries get the same, for the reason of setup step 6.
- The header file holds five symbolic links: `math.h.orig`,
  `memory.h.orig`, `string.h.orig` and `stdlib.h.orig` to SunOS's
  headers in `/usr/include`, and `strings.h` to `string.h`. The payload
  holds files and directories only, so the extraction leaves them out
  and setup makes them; `stdlib.h.orig` is an empty file when
  `/usr/include/stdlib.h` does not exist, the database's conditional
  link.
- `/usr/local/bin/cs` links to the driver (*labelled choice:* the
  installer leaves the driver beside the compiler; the link puts `cs`
  on the path beside the runtime's programs, so a user needs no `PATH`
  change). `/usr/local/lib/libparis2sim.a` links to the simulator's
  library, which `cs -sim` links from the Paris libraries' directory
  [CS603 `cs-template`] (*labelled choice:* the release notes leave the
  simulator's installation to the site, §3.1).
- The first CM program of an installation prints that it updates the
  compiled CM configuration database, so the verify step runs a C\*
  program (step 4).
- C\* 6.0.2's tape, which `cs -release 6.0.2` would use beside 6.0.3, is
  not an input.

*CM Graphics 2.0's runtime*, tape file 2, `cm-viz-rts-2005`, goes to
`/home/cm-viz-rts-2005`, linked from `/usr/cm/cm-viz-rts-2005`, the
installer's default [G20 = `graphics20.zip`, `burst2/00002`, 10,632,704
bytes, SHA-256
`3b0a79c22303182ba585650931f0b6c9a2048e042a5bcc8b1a5ff2de9a32be9d`;
its installer `install-cmsr-rts`]. The file's tar archive is whole up to
byte 6,964,224, where the header of `bin.sun4/cmdisplay2tiff` starts:
that program is cut short on the recovered tape and what follows it is
not a tar archive. The builder copies the whole part, ends it with the
two zero records that end a tar archive, so that any `tar` reads it
without error, and extracts from it an explicit list of members: the
libraries `libcmsr.a`, `libcmsr-cs.a`, `libX11.a` (TMC's static X11R4
Xlib) and `libtiff.a`; the 20 CMSR headers of `include/cm/`; the TIFF
library's 8 headers and Xlib's 3; the programs `cmdisplay-grid`,
`cmdisplay-cbars` and `mouse-pan-and-zoom`; and their three manual
pages. Left out:

- `cmdisplay2tiff`, cut short, and its manual page;
- the manual page of `tiff2cmdisplay`, a program the tape does not hold;
- tape file 3, `cm-viz-opt-2005`, the profiling libraries, of which the
  recovered tape holds only a `libcmsr-cs-pg.a` cut short;
- tape file 4, the examples, empty on the recovered tape;
- the `cmsr-fort.h` the installer writes for Fortran programs, which no
  recovered compiler builds.

The installer copies the CMSR headers into the `cm/` directory of the
headers' directory it is given, by default the base configuration's
`INCLUDE-DIR`, "where the compilers will look for them"; in the image
that `cm/` is `/usr/include/cm`, the runtime tree's `include/`, so the
builder moves them there and refuses one the tree already holds. It
puts the X and TIFF headers in `X11/` and `tiff/` beside it, here
`/usr/include/X11` and `/usr/include/tiff`, links into the tree. It
links the libraries into the library directory under versioned names,
`libcmsr-2005.a` and `libcmsr-cs-2005.a`, with `libcmsr.a` and
`libcmsr-cs.a` linked to those, `libX11.a`, and `libtiff-2.4.a` with
`libtiff.a`, and runs `ranlib -t` on each; and it links the programs
into the programs' directory. In the image those are `/usr/local/lib`
and `/usr/local/bin`, where the runtime's are; the manual pages are
linked into `/usr/local/man/manl`. Thus `cs -o julia julia.cs -lcmsr-cs
-lX11`, the command `julia.cs` gives, builds with no `-I` or `-L`.
TMC's `libX11.a` is installed because the CMSR library needs Xlib and
the image's only other one, OpenWindows', is in `/usr/openwin/lib`,
which `cs` does not search; the installer offers it for that case.

*Prism 1.2* goes to `/home/prism` [P12 = `prism12.zip`; its file table
and database `1.2`]:

| Tape file | Bytes | SHA-256 | What it holds | In the image |
|---:|---:|---|---|---|
| 1 | 129,024 | `11062ffbc75178d98b7deb49d77765f8bf8d3a6e0b6a85faa6694e50f07f434b` | the installer, its database, the installation guide, the release's bug update and notes | the notes in `doc/`, linked from `/usr/cm/doc` |
| 2 | 64,512 | `8907cd28b7f742a6e42b02b3241de51b5fc7931e2cf2dc428384b53a280bc608` | the driver's template, `prism` | `bin/prism`, made from it, linked from `/usr/local/bin` |
| 3 | 8,128,512 | `f2f25c51b9d01210a1034cccc752e80ac12445af150323c03947e37cecaf2a4d` | the support directory `prism_dir1.2/`: `prism.exe`, `XKeysymDB`, the resources, help, on-line documents and utilities | `prism_dir1.2/` |
| 4 | 193,536 | `78a4f0622009fa8f257536ac7da9d9439ca4182dd2ca78bfbdc27c2212da978c` | `libprism2-1_2.a`, `libprism_sim-1_2.a` | `lib/`, linked from `/usr/local/lib` |
| 5 | 64,512 | `115c564b43b9040b10ff0b977f165c1b85754a439a8d9688a252be773fbd42e9` | the manual page `prism.1` | `man/`, linked from `/usr/local/man/man1` |
| 6 | 64,512 | `e79a7b58c536a42c54d24157323604dfe43a7f6bdd36cc47a82d893d088ddfd9` | the example `prism/primes.fcm` | `/usr/cm/examples/prism/` |

- The driver. The database replaces the template's three symbols: the
  default release, `1.2`; the support directory's path less its
  release, `/home/prism/prism_dir`; and the X library directory, which
  the driver adds to the resource files' search path. The builder pins
  and fills the template as C\*'s.
- `XKeysymDB`. The installer appends the shipped file, Motif's `osf`
  keysyms, to the X library directory's `XKeysymDB`, unless that one
  already holds them, so that the Motif interface built into `prism.exe`
  finds its keys. `prism.exe` links its X library statically, and that
  library reads `/usr/local/lib/X11R4/XKeysymDB`, the only keysym
  database it names, with no environment variable for another
  (*inference*, from the program's strings). The image's X library
  directory is therefore `/usr/local/lib/X11R4`, and the shipped file is
  linked there.
- The libraries' unversioned names are linked to the versioned ones,
  which `ranlib -t` touches, and the installer's "soft links" choice
  links the driver, `libprism2.a`, `libprism_sim.a` and the manual page
  into `/usr/local`; `cs -g` links `-lprism2` from `/usr/local/lib`
  [CS603 `cs-template`]. The manual page is linked into
  `/usr/local/man/man1` (*labelled choice:* the installer's default,
  `/usr/local/man/CMOST/man1`, is the runtime tree's own manual
  directory in the image).
- The installer builds `util/verify` with `cc -Bstatic` from the
  shipped `util/verify.o` and the Paris library, a program whose `main`
  calls `CM_attach_validate`; `prism.exe` names it as `util/verify` of
  its directory (*inference*, from the programs' strings). No recovered
  Paris library defines `CM_attach_validate` (measured: the 6.1.1
  runtime's libraries and every archive of `historical/` lack the name;
  the link fails), so the image has no `util/verify`.
- The help directory. The shipped resource file,
  `app-defaults/Prism`, sets `Prism.helpDir` to TMC's own
  `/proj/sde/doc/help`, and Prism reports at every start that it
  cannot read its help database, `helpfile.sde`, there (measured). The
  installer replaces that resource's line with one naming `help/` of
  the installed support directory [P12 database `1.2`, "customize the
  Prism app-defaults file"]; the builder makes the same edit on the
  host, to `Prism.helpDir: /home/prism/prism_dir1.2/help`, after
  checking the file's size and SHA-256 (5,894 bytes, `6e12a574...`)
  and that one line sets the resource.
- Not done: the installer's other edits of the resources (the
  document and source directories, and the address the `email` command
  sends bug reports to), and its index of the on-line documents, which
  it builds with the shipped `waisindex`. Those resources stay as
  shipped, naming TMC's own directories, so Prism's on-line documents
  do not find their files; `prism -C`, its command-line mode, and
  debugging do not use them.

**The third-party programs.** cm2 does not redistribute anyone's
files: as with Thinking Machines' tapes, the user downloads each program
from its author's public site, and the builder installs the copy it
finds by its pinned size and SHA-256. A program is offered when a stable
public address serves it; its licence is not the criterion, since the
user, not cm2, makes the copy. Each file goes, as published, into its
program's directory under `/home/examples`: a file under its published
name, mode 0644; a tar archive compressed with gzip extracted on the
host, its programs keeping their executable bit. The builder refuses
anything in an archive but files and directories, and any file or
entry whose path the program's directory already holds, so no file
shadows another. Nothing is built (*labelled choice*): each program that builds
needs a choice made at the time, PARAGENESIS a function and its setup
answers, UIC's sieve a changed include, ANU's exercises 2 and 3 a
stand-in for a lost header, so the image leaves the build to its user;
README gives the commands. setup step 7 moves the payload's
`examples/` into place.

| Program | Files | In `/home/examples` | What research survey §66 found |
|---|---|---|---|
| ANU's C\* exercises, a 1991 course's | `EX1.CSTAR`, `EX2.CSTAR`, `EX3.CSTAR`, `EX8.CSTAR` | `anu-cstar/` | exercise 1 builds and runs as published; 2 and 3 include ANU's `frandom.h`, which did not survive, and ran with a stand-in of ours; 8 includes three lost ANU headers and was not run |
| UIC's C\* prime sieve, from a course on the CM-5 | `primes.cs` and its output on a CM-5, `primes-cs.out` | `uic-primes/` | builds with its `cm/timers.h` include changed to C\* 6.0.3's `cstimer.h`, and prints the CM-5's 38 primes |
| PARAGENESIS, a parallel version of Grefenstette's GENESIS genetic algorithm in C\* | `paragene.tgz`, the tree `PARAGENESIS/` | `paragenesis/` | builds with its makefile; its README's sample run gives the README's table |
| TMC's \*Lisp simulator F19, CMU's copy, and TMC's \*Lisp Timesharing User's Guide | `starsim.tgz`, the tree `starsim/`; `usrguide.txt` | `starsim/` | its examples ran in the image's bands; the copy holds files the tape's `/cm/starlisp/simulator/f19` lacks, among them the examples' driver, tests and a getting-started guide |
| ANU's CM-5 \*Lisp tutorial | `tutorial.tgz`: `tutorial.ez`, `tutorial.ps` | `starlisp-tutorial/` | its Laplace iteration runs in CM-2 \*Lisp once `defpvar`, a CM-5 form, is defined |
| NESL 3.1 with CVL, its vector library, CMU's SCANDAL project | `nesl.tar.gz`, the tree `nesl/` | `nesl/` | not run there; on this image (measured) CVL for the CM-2 builds as published, and VCODE's interpreter, built with `const` and `__const` defined empty for SunOS's `cc`, attaches the machine and passes its test file's primitive tests until it runs out of vector memory; the front end calls `ignore-errors`, which the Lucid bands lack, and with a stand-in for it its VCODE runs fail (`TODO.md`) |

Each site serves the bytes the table pins, so no program of the
inventory is left out for want of a public source. Left out:

- CMU's copy of Getting Started in \*Lisp's cellular automaton,
  `ca_exmpl.cl`: byte for byte TMC's `cellular-automata-example.lisp`,
  which the image's `/cm` tree holds.
- The repositories' description files (`0.doc`, `paragene.ltv`) and
  SCANDAL's `README` beside the NESL archive, which is the archive's
  own `nesl/README`.
- UIC's CM Fortran programs and job files: no CM Fortran compiler was
  recovered (research survey §66).
- SCANDAL's NESL algorithm library, one file per algorithm, which needs
  NESL.

**The CM configuration files.** The guest-configuration generator writes
the files the runtime reads to learn its machine: the base system
configuration and the machine description, `configuration.lisp`, that
`cm-update-config` compiles. Manual §16.6 gives both formats as the
6.1.04 programs read them (research survey §35), and the generator
follows it. They describe the whole machine: S sequencers on
Nexus ports 0 to S − 1 with P/S processors each, which of them have
FPUs, the rev 3 Nexus, and, for each unit u, the guest's host name at
position u of the host list, which is host port u, with u as the FEBI
number (`design-partitions.md` §7.7). Three rules of the runtime fix the
form:
- A host entry must give its FEBI number: the 6.1 runtime never
  matches a bare host name to an attach. In exclusive mode the runtime
  also checks that the entry's position equals the host port the Nexus
  reports.
- Without the rev 3 Nexus property the runtime decodes Nexus R0's port
  fields in another layout.
- The base system configuration needs both of its names: programs that
  know no microcode version, among them `cmattach`, `cmlist` and
  `cm-update-config`, look for `cm-base-system-config`, while
  `coldboot-paris`, and a program run under an attachment, look only
  for `cm-base-system-config-6104` unless `cmattach` passes the path in
  the environment. The generator therefore writes it as TMC's installer
  does: `/etc/cm-base-system-config-6104`, with
  `/etc/cm-base-system-config` a symbolic link to it.

Every value is written without blanks, and the microcode directories end
in `/` (manual §16.6). The kernel's `device cm` lines name the
configured FEBI units, which are numbered from 0 without a gap
(`design-partitions.md` §6.13), and unit u's host entry sits at
position u of the host list (above), so the units, the kernel entries
and the host list's slots all run from 0 without a gap. TMC's 6.1.2
restrictions report that UNIX crashes when a FEBI position is empty,
and the manual lists those three as the meanings "position" may have
(manual §16.2).

**The generator** is a module of the launcher's library
(`tools/frontend/lib/cm2fe/guest_config.rb`). It reads the configuration
as `cm2-emu config` prints it, one canonical line per key, and the
launcher configuration's host name (section 5.7), and it works in two
stages: the first translates the configuration into the values the
guest's software reads (a clock keyword, a memory size in K bits, a VME
space name), and is the only stage that looks at the configuration or
can refuse it; the second formats each file from those values alone, so
a value that several files show has one translation. The first stage
walks one table with an entry for every configuration key, and each
entry either translates its key or states why the guest cannot see it.
The stage refuses, naming the key and its value, or the host name:
- a key the table lacks;
- a value an entry cannot map, and a pair of values that only together
  give guest values, the processors and sequencers or the units and
  their base, that cannot be mapped together;
- settings that lack a key of the table or give one twice, which only a
  `cm2-emu` of another build could print;
- a host name the launcher configuration would refuse (section 5.7),
  which keeps out `nil`, `t`, `host`, `localhost` and `loghost`.

The table:

| Key | In the guest's files |
|---|---|
| `model` | `cm-2`: `IMPASS-MACHINE-TYPE = CM2`, as TMC's installer writes it for a CM-2 [ARC611 `install/install-cm-bss`], and the properties `:cm2 t`, as the sample marks a CM-2, and `:ucc-cs-size 65536` (manual §16.6) |
| `clock-hz` | 7000000: `:clock-speed :7-mhz` [RN611 p. 12; manual §16.6] |
| `processors`, `sequencers` | `:uccs` S, which is 1, 2 or 4; `:sizes` with P/S at positions 0 to S − 1 and `nil` after, P/S being one of the sizes a position takes, 512, 4,096, 8,192 or 16,384; `:fpu-uccs` listing sequencers 0 to S − 1 (manual §16.6). The 6.1 runtime takes the sequencer count from `:sizes` alone and never reads `:uccs`, so the 65,536-processor machine is four `:sizes` entries of 16,384 (research survey §52, findings 7 and 13) |
| `memory-bits` | `:cm-memory-size-k`, the bits divided by 1,024, one of the values it takes, 64, 256 or 1,024 (manual §16.6) |
| `fpu` | `none`, `wtl3132`, `wtl3164`: `:fpu-configuration` `:sprint`, `:wtl3132`, `:wtl3164` (manual §16.6) |
| `microcontroller` | `rev-4`: `:ucc-version 4`. *Inference:* 4 is the sample's value (manual §16.6), the number of the rev 4 microcontroller; nothing known reads it (manual §22, question 29) |
| `nexus` | `rev-3`: `:rev-3-nexus t`, without which the runtime decodes Nexus R0 in another layout (manual §16.6) |
| `febi` | `sun-vme-rev-2`: the driver kit of ARC612 and its kernel entry; nothing in the files names the board's revision |
| `febi-units` | 1 to 4, the host list's four positions: the host list's entries, the `device cm` lines and the units |
| `febi-vme-base` | each unit's `csr`, the base plus 65,536 × u, every unit's block inside A24 space; 0 is refused, because whether SunOS's kernel configuration takes `csr 0x0` as an address is unverified |
| `febi-vme-am` | 61: `vme24d32`, the bus name the driver's own entry uses [ARC611 `sys/cm.config.sun4`] |
| `io` | `none`: no `:io-list` property; `framebuffer:B:I`: `:io-list (:framebuffer (:backplane B :io-board I :location "cm2emu" :monitor-id :sony))`, after the keys above it, in the sample's order (manual §16.6; `design-framebuffer.md` §7.8) |
| `chip` | not shown: neither file has a key for the processor chips' kind (manual §16.6) |
| `sprint` | not shown: neither file has a key for the SPRINT version, which cold boot records from the machine (design §9.4) |

The table is the generator's whole knowledge of the configuration, so a
key the machine's configuration gains is refused until an entry is
written for it, with a translation or a reason; nothing ignores a key by
omission (invariant I7).

The generated files, which the builder installs and the hash covers:

| File | Installed as | Content |
|---|---|---|
| `cm-base-system-config-6104` | `/etc/cm-base-system-config-6104`, with `/etc/cm-base-system-config` a symbolic link to it | the C-shell header that hands its argument to `cm-config-lookup` and exits with its status, as TMC's installer writes it [ARC611 `install/install-cm-bss`], then one line per entry, `UCODE=6104` first and every other as `KEY = value`, as the installer writes them: the directories, `COLDBOOT-PROGRAM` (the cold-boot program by the name ARC611 ships it under, `coldboot-paris`), `CONFIG-FILE-COMPILER`, `CM-CONFIGURATION-FILE`, the timesharing daemon's and NQS's entries, `BANDS-DIR`, `IMPASS-MACHINE-TYPE` and `ONLINE-MANPAGE-DIRS` (manual §16.6; *The base configuration's entries*, below) |
| `configuration.lisp` | `/cm/configuration/configuration.lisp`, which `cm-update-config` compiles | one machine, named `cm2emu`, in the shape of TMC's sample, with its keys in the sample's order: the keys of the table above, `:host-list` with the host name at each unit's position and `nil` elsewhere, and `:clock-delay :none` (manual §16.6). The sample's `:pretty-name`, `:physical-size` and `:location` are left out (*labelled choice:* no setting fixes them) |
| `hostname` | the host name `suninstall` is given, and `/etc/hostname.le0` (setup step 9) | the launcher configuration's host name and a line feed |
| `netmasks` | `/etc/netmasks` (setup step 9) | `10.0.0.0`, a tab, `255.255.255.0` and a line feed: network 10's mask, so that `le0` is on slirp's 10.0.2.0/24 [SUNOS414-CD `netmasks(5)`] (section 6.14) |
| `hosts` | `/etc/hosts` (setup step 9) | three lines, each an address, a tab, names and a line feed: `127.0.0.1` with `localhost loghost`, Sun's own line [SUNOS414-CD `etc/hosts`]; `10.0.2.15`, the guest's address on the guest network, with the host name; and `10.0.2.2`, the host's, with `host` (section 6.14) |
| `kernel-config` | the `device cm` lines of kernel configuration `CMFE` | for each unit U, the line `device cmU at vme24d32 ? csr ADDRESS priority 3 vector cmintr VECTOR`, ADDRESS being the unit's base and VECTOR 0x83 for unit 0 and two more for each further unit, in the form of the driver's own entry [ARC611 `sys/cm.config.sun4`] |
| `units` | the units `MAKEDEV.cm` makes nodes for (setup step 5) | the line `cmU` for each unit U |

Every file holds only what its format needs: no comment, so no wording
can change the hash, and the base configuration keeps the interpreter
line `#! /bin/csh -f`, which the script header needs. The hash covers
every byte, and every file is installed in the image or decides what is,
so the host name and the units belong in it like the machine
description. A golden test pins each file's bytes for each test
configuration (section 11.2), so a change of the generator's output is
deliberate, and it makes every image sealed before it fail invariant I7
until the image is rebuilt.

*The base configuration's entries* are the installer's for a CM-2
installation whose parts all stay in the runtime tree, which setup
step 6 installs as `/home/cm-runtime-6104` (*labelled choice:* the name
the tree has in ARC611) [ARC611 `install/install-cm-bss`; manual §16.6]:
`CM2-UCODE-DIR`, `BIN-DIR`, `ETC-DIR`, `INCLUDE-DIR` and `LIBRARY-DIR`,
the tree's `microcode-cm2/`, `bin.sun4/`, `etc.sun4/`, `include/` and
`lib.sun4/`; `COLDBOOT-PROGRAM` and `CONFIG-FILE-COMPILER`, its
`etc.sun4/coldboot-paris` and `etc.sun4/cm-update-config`;
`CM-CONFIGURATION-FILE`, the machine description's path;
`TS-DAEMON-NOTIFY-USER` and `TS-DAEMON`, its `etc.sun4/notify-user.sh`
and `etc.sun4/ts-daemon`; `NQS-LIB-DIR`, `NQS-QMGR-HELPFILE` and
`NQS-USR-DIR`, its `nqslib.sun4/`, `nqslib.sun4/qmgr.hlp` and
`nqsbin.sun4/`; `BANDS-DIR`, `/home/cm-bands/`, where setup step 6
installs the Lisp bands (*labelled choice:* TMC's installer offers
`/usr/cm/bands` [IG61 p. 42], and `/usr` has no room for them);
`IMPASS-MACHINE-TYPE` (the table above); and `ONLINE-MANPAGE-DIRS`, its
`man/CMFS`, `man/CMOST` and `man/PARIS` joined by `:`, as the installer
lists the tree's manual directories. The installer's other entry,
`CM200-UCODE-DIR`, for which a CM-2 installation gets a placeholder, is
left out, since it would name nothing the image holds.

The hash is the SHA-256 over, for each file in name order, its name, a
NUL byte, its length in decimal, a NUL byte and its contents.

**The payload** is what the guest needs from the host, laid out in the
work directory and packed whole, as `cm2-payload/`, on an exchange disk
with `cm2-xchg pack` (section 10.2):

| Path | Content |
|---|---|
| `setup.sh` | the guest-side script (below) |
| `kit/` | the driver kit's files of the inputs table, with ARC611's `cm_acct.c` |
| `conf-declarations`, `conf-cdevsw-entry` | the two `conf.c` blocks, the entry commented as index 110 |
| `config/` | the generated guest files, under their names (above) |
| `base-modes` | one line per base member: its mode in octal, a space, and its path in the runtime tree |
| `cm-runtime-6104/` | ARC611's runtime tree, with the base programs in its `bin.sun4/` and `etc.sun4/`, the base headers in its `include/`, and the CMSR headers there too when Graphics is installed |
| `cm/` | TMC's `/cm` tree (above) |
| `cm-examples/` | tape 1's examples, and Prism's `prism/` when Prism is installed |
| `cm-bands/` | the four Lisp bands, expanded |
| `cs/`, `cs-header-links` | with C\*: its tree, and its header file's links, one line each, the link's path under `include/`, a space and its target (above) |
| `cm-viz-rts-2005/` | with CM Graphics: its runtime's tree, less the CMSR headers |
| `prism/` | with Prism: its tree |
| `examples/` | with any third-party program's file: one directory per program (below) |
| `package-dirs` | one line: where C\*, CM Graphics and Prism go and Prism's X library directory, the paths the drivers are filled with, which setup reads so that the two cannot differ, and where the third-party programs go |

TMC's order is followed: the base members first, then ARC611's tree
over them (TB92 p. 1; II611 p. 3). The base list shares no path with
ARC611's tree (research survey §41), and the builder refuses a base
member whose path the tree holds, so neither overwrites the other. An
exchange disk gives a file mode 0755 when it is executable on the host
and 0644 otherwise (section 10.2). ARC611 stores every member with mode
0777, so its modes say nothing: the builder makes the files of the
tree's program directories, `bin.sun4/`, `etc.sun4/`, `nqsbin.sun4/`,
`nqslib.sun4/` and `install/`, executable and every other file not
(*labelled choice*). The optional tapes mark their programs executable,
so in the tape files that hold programs (C\*'s compiler, Graphics'
runtime and Prism's support directory) a file keeps its owner's
executable bit from the tape, mode 0755, and every other file of the
optional packages gets 0644.

**Steps.** The builder works in `OUTPUT.work.XXXXXX`, a new directory of
mode 0700 beside the output, so the final rename is atomic. It reaches
the work directory's files by path, so the directory is private only if
no other user can rename it or replace a directory or link on its path:
the builder names the output by its directory's real path, and refuses
the build, before it makes anything, unless that directory and every one
above it is owned by the user or root and writable by no other user, or
sticky as `/tmp` is. The check reads the mode bits only: an access
control list that lets another user write a directory is not seen, and
a group-writable directory is refused even when the group is the user's
own. It runs five steps in order; each guest step is one `cm2-launcher run` on
the session `WORK/session`, driven over the console (section 6.10), and
has a bound in host time.

1. **Prepare** (on the host). Generate the guest files from the
   configuration's machine settings, as `cm2-emu config` prints them, and
   its host name. Unzip ARC611's runtime tree and copy its symbol file
   into the work directory as `paris-ucode.mis`; unzip the driver kit and
   take the `conf.c` blocks; read the tape files out of ARC61, add the
   base members to the tree, lay out the `/cm` tree and the examples,
   and expand the Lisp bands; lay out each optional package whose
   medium the directory held; write the payload to the exchange disk,
   about 260 MB without the optional packages, then remove the
   payload's directory.
2. **Install.** Boot the CD on a blank 2 GiB session disk and stop at
   the firmware prompt
   (`cm2-launcher run -f -B 2048 -C CD -c CONFIG -S WORK/session`). The
   console script is research-methods §6.1's, with the 600MP's differences
   (research survey §12): `boot cdrom:d`, because OpenBIOS needs the
   partition named; after the miniroot is copied, `boot disk:b -sw` at
   the firmware prompt; after the extraction, `boot disk`. Both use the
   firmware's `disk` alias (section 6.13). The host name is the launcher
   configuration's (section 5.7), the time zone is GMT, and the date is
   never changed (section 6.7). It ends with `sync; sync; halt`.
3. **Customize.** Boot the installed system multi-user with the exchange
   disk attached (`-x`), log in as root, `exec /bin/sh`, and extract the
   payload with `tar xmf /dev/rsd1a` in `/home` (research survey §12,
   *Moving files*): `/` has about 22 MB free after the installation and
   `/home` about 1.4 GB, where the runtime tree is installed. Run
   `sh setup.sh /home/cm-runtime-6104 /home/cm-bands
   /var/adm/cm2-setup.log` (below): the builder gives it the runtime
   tree's and the bands' paths, the generator's, and the log's, so each
   is written in one place. It logs to the log and runs
   `sync` after each of its steps. Whether it exits 0 or not, write the
   log back with `tar cf /dev/rsd1a cm2-setup.log`, then
   `sync; sync; halt`; the builder unpacks it with `cm2-xchg unpack` into
   the logs. A script that does not exit within the step's bound is not
   asked for its log, which then stays on the session's disk in the
   failed directory. In multi-user mode SunOS's `update` daemon also
   flushes the buffer cache periodically. A failure at any point
   therefore leaves the disk consistent; in single-user mode an unclean
   stop once lost about thirty installed files (research survey §11).
4. **Verify.** Boot the built kernel multi-user, which probes cm2's FEBI
   (the stock kernel of the earlier steps has no driver and never touches
   it). The kernel's last boot, after its last banner, must print exactly
   one attach line per configured unit, `cmN at vme24d32 ADDR vec VEC`
   (research survey §10), with the address and the vector of that unit's
   generated `device cm` line; a boot whose `fsck` repairs a mounted file
   system reboots and prints its messages again. Log in;
   `ls -l /dev/cm*` must list exactly `/dev/cm`, `/dev/cm00` and each
   unit's `cmiN` and `cmxN`, all character devices of major 110;
   `/usr/local/bin/cmlist` must list the configured machine, `CM2EMU`
   (research survey §11); with C\* installed, a C\* program typed with
   `echo`, compiled with `/usr/local/bin/cs` and run, which attaches
   the machine itself and sums the coordinates of a shape of 65,536
   positions, a power-of-two multiple of every machine size, must exit
   0 and print 2147450880; it is removed; `sync; sync; halt`. The run
   must end with result `exit` and QEMU status 0.
5. **Seal** (on the host). `qemu-img convert -O qcow2`, the cm2-qemu
   installation's, makes the session disk a standalone, compacted
   `image.qcow2`, mode 0444; `cm2-launcher image-seal -S WORK/session -c
   CONFIG WORK` hashes it, checks its header, takes `guest-clock-end` from the
   session's high-water mark and writes the manifest (section 5.4).
   `paris-ucode.mis` is the member `microcode-cm2/paris-ucode.mis` of
   ARC611's runtime tree, which lies beside the `paris-ucode.cs` the guest
   loads, as step 1 unzipped it. The builder checks nothing more of it:
   it comes from the archive's bytes, whose SHA-256 the recipe pins, and
   `cm2-emu` identifies it against the known-file table whenever it reads
   it (`design-panel-page.md` §6.6). The launcher passes the symbol file to
   the machine for the front panel's names (`design-panel.md` §7.4). Write
   `build-info`: the builder's cm2 revision as `git describe --dirty`
   names it (any text but letters, digits, `.`, `_` and `-` is recorded
   as `unknown`), the cm2-qemu revision as the installation's `REVISION` gives
   it (one line of at most 25 lowercase letters, digits and hyphens, as
   cm2-qemu's build script writes it, read within 64 bytes; anything else
   is recorded as `unknown`, with a warning), the
   SHA-256s of the QEMU binary and the firmware, the host name, the
   machine settings, the units, the guest-configuration hash, each
   input's name, SHA-256 and published file name, each optional input
   the media directory lacked, and the symbol file's SHA-256, and no host
   path. Remove the runs' directories, the session, the exchange
   disk, the inputs' and the configuration's copies, and every log but
   those the image keeps (below), and make every file read-only. Rename
   the work directory to the output.

The builder copies the launcher configuration into the work directory
before the first step, and every step, the guest files and the seal read
that copy, so the image, its manifest and its guest files describe one
configuration even if the user's file changes during the build.

The logs, in `logs/` of the work directory: for each guest step
`STEP.console.log`, the console's transcript, `STEP.launcher.log`, the
launcher's output, and the run directory `run-STEP` with its result
file; `prepare.log`, `customize.log` and `seal.log`, the diagnostics of
the host tools each step ran; and `setup.log`, the guest's setup log. A
failed directory keeps them all. An image keeps the console transcripts
and the setup log (section 5.4), which name no host path; the launcher's
messages, which name the run directory, do not reach it.

**`setup.sh`,** run in the guest from the payload's directory. It is a
Bourne shell script, as SunOS 4.1.4's `/bin/sh` runs it. Each step checks
its result and stops the script with status 1 and a message, on the
console and in the log, on failure:

1. Check that `/sys/sun/conf.c`, `/sys/conf.common/files.cmn`,
   `/sys/sun4m/OBJ/kern_exit.o` and `/sys/sun4m/conf/GENERIC` have the
   `sum` values the recipe records for SunOS 4.1.4, and that none of
   `/vmunix.generic`, the runtime tree, `/home/cm`, `/home/cm-examples`,
   the bands' directory, `/cm`, `/usr/cm`, the optional packages'
   trees, `/usr/local/lib/X11R4`, `/usr/include/X11` and
   `/usr/include/tiff` exists. The CD's hash
   already pins the files; this catches a wrong disk.
2. Install the driver source and headers in `/sys/suncm`, linked as
   `/usr/include/suncm`; append `files.cm`'s lines for the Sun, run
   through `cc -E`, to `files.cmn`, and check its `sum`; keep `conf.c` as
   `conf.c.stock`, and add the two blocks with `ed`: the declarations and
   two empty lines before the `extern int seltrue();` that precedes the
   character-device table, the entry before the table's closing `};`, at
   index 110 (research survey §10). The result's `sum` must be that of
   the merged `conf.c` the research kernel was built from, which the
   edit reproduces byte for byte, and the entry commented `/*110*/` must
   follow the one commented `/*109*/`, 4.1.4's last. Keep `kern_exit.o` as
   `kern_exit.o.stock` and install the kit's sun4m one.
3. Write kernel configuration `CMFE` from `GENERIC` with `ident "CMFE"`,
   the System V IPC options the driver kit's installer adds when they are
   missing (`IPCSHMEM`, `IPCSEMAPHORE`, `IPCMESSAGE`) [ARC611
   `install/install-sun4-driver`], which `GENERIC` already has, and the
   generated `device cm` lines; run `config CMFE` and `make`
   (research-methods §6.2).
4. Keep the stock kernel as `/vmunix.generic` and install the built one as
   `/vmunix`.
5. Install `MAKEDEV.cm` as `/dev/MAKEDEV.cm` with major 110 and run it for
   each configured unit.
6. Move the runtime tree into place as `/home/cm-runtime-6104`, the path
   the generated base configuration names, on the one file system with
   room for its 78 MB and the base programs' 21 MB (`/usr` has about
   21 MB free after installation, research survey §12); it is on the same
   file system as the payload, so nothing is copied. The base programs
   are in the same tree's `bin.sun4/` and `etc.sun4/` (*labelled choice:*
   one tree, so the runtime's own paths and the links find both sets
   alike).
   - Touch the table of contents of every library archive with
     `ranlib -t`, as TMC's installer does after it copies one [ARC611
     `install/install-cm-bss`]: the extraction dates each archive later
     than its table, and with such a table `ld` warns that it is out of
     date and leaves `libparis.a`'s symbols undefined (measured with this
     tool).
   - Make the layout TMC's runtime installer gives a CM-2 front end with
     its "link" choice, as symbolic links into the tree [ARC611
     `install/install-cm-bss`]: every program of `bin.sun4/` in
     `/usr/local/bin` and of `etc.sun4/` in `/usr/local/etc`; every
     library of `lib.sun4/` in `/usr/local/lib`, with the installer's
     other name for each, versioned or not, linked to it (`libparis.a`
     and `libparis2.a` to `libparis2-6104.a`, `libckpt-6104.a` to
     `libckpt.a`, and so on); the headers as `/usr/include/cm`; and the
     manual pages under `/usr/local/man`. NQS, which the image does not
     run, is left out.
   - Move TMC's `/cm` tree into place as `/home/cm`, with `/cm` a
     symbolic link to it, and the examples as `/home/cm-examples`, with
     `/usr/cm/examples` a link to it: the paths TMC's installer gives
     them [IG61 p. 42], on the file system with room for them. Move the
     Lisp bands into place as `/home/cm-bands`, the base configuration's
     `BANDS-DIR`, and link each into `/usr/local/bin` under its own name,
     beside the runtime's programs (*labelled choice:* TMC's installer
     leaves the bands in their directory), so that `starlisp-ts` starts
     *Lisp.
   - Install the generated base configuration as
     `/etc/cm-base-system-config-6104`, mode 0755, with
     `/etc/cm-base-system-config` a symbolic link to it, and the machine
     description as `/cm/configuration/configuration.lisp`, beside the
     sample of `cm-required`.
   - Compile the machine description with the runtime's own
     `cm-update-config`, so the compiled format stays Thinking Machines'
     (research survey §11), and check that
     `/usr/spool/cm/configuration.bin` exists.
7. Install each optional package the payload holds (*The optional
   packages*, above): move its tree into place on `/home`, run
   `ranlib` on its libraries and make its links; `/usr/cm/doc` is
   made for the notes of C\* and
   Prism, and `/usr/local/man/manl` if it is missing. The third-party
   programs' `examples/` becomes `/home/examples`, with no links.
8. Give the runtime tree, `/home/cm`, the examples, the bands and the
   optional packages' trees and `/home/examples` to
   root; give each of their directories mode 0755, since SunOS's `tar`
   gives every directory it extracts mode 2777 whatever the archive says
   (research survey §12); and give each base member the mode of the
   tables above. Every other file keeps the mode the exchange disk gave
   it: 0755 for the runtime's programs and the bands, 0644 for the rest.
9. Configure the Ethernet interface for the guest network (section
   6.14): remove every `/etc/hostname.*` file, install the generated
   `hostname` as `/etc/hostname.le0`, `hosts` as `/etc/hosts` and
   `netmasks` as `/etc/netmasks`, each owned by root with mode 0644,
   and check that `/etc/hostname.le0` is the only file
   `ls /etc/hostname.*` lists.
10. Put `/usr/local/bin`, where the CM programs are linked, on the
    search path: in the `set path` line of root's `/.cshrc` and the
    `PATH` line of its `/.profile` it goes before the current directory
    `.`, and in that of `/usr/lib/Cshrc`, SunOS's sample `.cshrc` for
    new accounts, after `/usr/local` [SUNOS414-CD `.cshrc`, `.profile`,
    `usr/lib/Cshrc`]. The CD has no sample `.profile`, and its other
    samples, `/usr/lib/Login` and `/usr/lib/Logout`, set no path. Each
    edit replaces the stock line, which must be the only such line of
    its file, and checks the result, so the step fails on a file that
    is not the stock one, as it is on a second run. (*Labelled
    choice:* SunOS's files do not search `/usr/local/bin`, and TMC's
    installers leave the path to the site; the image adds it so that
    `cs`, `prism`, the bands and the runtime's programs start by name.)
11. Remove the payload and sync.

The steps reimplement the documented procedure (research-methods §6.2;
research survey §10, §11) in our own words. Thinking Machines' installer
scripts are not run: they are incomplete for runtime 6104 (research survey
§11), and their prompts would make the build depend on typing answers to
a script cm2 does not control.

**What the image holds.** A full SunOS 4.1.4 installation; the built
kernel as `/vmunix` and the stock one as `/vmunix.generic`; the `/dev/cm`
nodes; the 6.1.1 runtime with the 6.1 programs and headers it does not
replace, its links under `/usr/local` and `/usr/include/cm`, and its
configuration, so that `cc -Bstatic -o prog prog.c -L/usr/local/lib
-lparis -lm` builds a Paris program and `/usr/local/bin/cmattach` runs
it; the four Lisp bands in `/home/cm-bands`, linked into
`/usr/local/bin`, so that `starlisp-ts` starts *Lisp on the machine;
`/usr/local/bin` on root's search path and that of SunOS's sample
`.cshrc` (setup step 10); TMC's `/cm` tree, with the Lisp sources and
the 6.1.1 *Lisp examples in `/cm/starlisp/interpreter/f6101/`, and the
C/Paris examples in `/usr/cm/examples`; with their media, C\* 6.0.3 in `/home/cs`, so
that `cs -o prog prog.cs` builds a C\* program and `cs -sim` one for
the simulator; CM Graphics' runtime in `/home/cm-viz-rts-2005`, so
that `cs -o julia julia.cs -lcmsr-cs -lX11` builds a CMSR program and
`cmdisplay-cbars` runs; and Prism 1.2 in `/home/prism`, so that `cs
-g` links Prism's library and `prism` starts and finds its help; the
third-party programs' files, as published, in `/home/examples`; root
with an empty password, as the measured installation sets it (decision Q5, section
17.2); the configured host name; `le0` configured at 10.0.2.15/24 on
every boot, which only a run with the guest network connects to anything
(section 6.14); and the setup log, `/var/adm/cm2-setup.log`. Nothing runs
a test at boot, and no CM daemon starts (section 2.3).

**Reproducibility.** Two builds from the same inputs make equivalent
images, not identical ones: file times follow the build's clock, and
allocation and swap contents differ. An image is identified by its own
hash, and `build-info` names everything it was built from.

**Failure.** Each guest step has a bound in host time: 30 minutes for the
install, 60 for customizing and 15 for verifying (*labelled choice:*
several times the expected durations, section 12), and each wait on the
console has its own timeout. The host steps run tools that end by
themselves. A step fails when a check fails, a wait times out, a host
tool exits non-zero or a run does not end cleanly. The builder then stops
the launcher if it still runs (a SIGTERM, which ends the run as a signal
to `cm2-launcher run` does, a second one after 30 seconds, and SIGKILL after
another 30), removes the inputs' copies, renames the work directory to
`OUTPUT.failed.XXXXXX` with every log and the session, prints the step
that failed and why, and exits 1. When `setup.sh` exits with a failure,
the customize step still writes its log back and halts the guest before
it fails, and the message gives the script's last line. It never leaves a partial output directory, and it
does not resume: a rerun starts over.

### 6.10 The console driver

The Ruby library `tools/frontend/lib/cm2fe/console.rb` talks to a guest
console through the run directory's socket.

- It logs every byte it reads to a transcript, at most 64 MiB per run
  (*labelled choice:* far more than any scenario prints); past that it
  writes one line saying so, logs nothing more, and the scenario fails.
  It keeps the last 1 MiB for matching.
- Before matching, it strips ANSI control sequences (SunOS's vt100 setup
  emits them, research survey §12) and carriage returns. Every expectation
  is a pattern with a host-time timeout.
- It types a line in chunks of 16 characters, waiting for each chunk's
  echo before sending the next (*labelled choice:* small enough for any
  input buffer of the firmware or a tty), then sends the terminator. It
  discards unmatched output before typing, so an echo can match only what
  the guest prints after the line is typed. Lines are at most 79 characters at the firmware prompt,
  which cuts lines at about 80, and at most 200 in SunOS, whose tty takes
  256 (research survey §10). The terminator is a carriage return at the
  firmware and in SunOS until `suninstall` exits, and a line feed after
  that, when the tty no longer maps one to the other (research-methods
  §6.1).
- It runs a shell command by sending it followed by
  `; echo @@cm2:""N:$?`. The empty quotes keep the echoed command line
  from matching, so the line `@@cm2:N:STATUS` can come only from the
  command's end; the driver returns the output before it and the status
  (research survey §12). The first command of a session is
  `exec /bin/sh`, because root's shell is `csh` (research-methods §6.4).
- It types a shell command only at a prompt it has seen. The tty echoes
  typed text at once, but the shell prints its prompt only when it is
  ready for the next line, so on a loaded host a line typed after the
  previous command's end can have the prompt printed into the middle of
  its echo. The driver therefore remembers whether it has seen the
  shell's prompt and sent nothing since, refuses a command without that,
  and ends every command, and `exec /bin/sh`, by waiting for the prompt
  that follows; a caller that types a line itself waits for the prompt
  before its next command. Every send discards the output received
  before it, so a prompt printed before a send cannot stand for the next
  one. After a line the driver typed, the first `# ` at the start of a
  line is the prompt, even with a console message after it in the same
  read; a caller that waits with nothing typed, as at the end of a boot,
  needs `# ` to be the last thing printed.

The recipe's console scripts are data for this library: sequences of
patterns to expect and lines to type.

### 6.11 Tests through the console

`cm2-guest` (section 7.3) runs one test scenario: it starts `cm2-launcher
run` on a fresh overlay with a recording and a run directory of its own
(`-w`), so the result file outlives a passing run, drives the console with
the library, moves files with the exchange disk, halts the guest, waits
for the launcher, reads the result file, replays the recording with
`cm2-launcher replay`, and reports. A scenario is a Ruby file in
`tests/frontend/`. The image runs nothing by itself, so every test is a
scenario that types at the console (section 11.4).

The harness owns the host-time timeouts that neither the launcher nor
the machine has. When a step times out it halts the guest over the
console if it can, and otherwise sends SIGTERM to the launcher, which
sends `end` to the machine and SIGTERM to QEMU (section 6.8). After a
grace period it sends the launcher a second SIGTERM, on which the
launcher sends SIGKILL to QEMU and to `cm2-emu`: the launcher is
their parent and has not reaped them, so the signals cannot reach a
process that reused a process ID, as a signal sent by the number in
`qemu.pid` could. The launcher then reaps both and writes the result
file. Only if the launcher has not exited after a further grace period
does the harness send it SIGKILL, and then sends `quit` to QEMU's
monitor socket, which QEMU answers between frames (section 6.4); the
machine reads end of file on its control channel, ends the run and
exits after QEMU's BYE (section 6.8), so no guest is left running with
nobody to stop it.

### 6.12 Interactive sessions

`cm2-launcher run -i -c CONFIG -S DIR` runs a session with the console on the
terminal; the first use names the image with `-g`, which creates the
session (an overlay on the image, with H set to the image's
`guest-clock-end`). Creating a session prints that the overlay belongs to
the user, so changes made inside the guest, to the CM configuration files
for instance, are not checked against the launcher configuration
(invariant I7).

QEMU puts the terminal in raw mode. Ctrl-C reaches the guest, the monitor
is one keystroke away (Ctrl-A c), and `halt` in the guest ends the session.
Ctrl-A x quits QEMU at once, which loses the guest's unsynced writes like
pulling a plug; QEMU still sends BYE, so the clock ends cleanly
(section 6.7). `-1` boots single-user and `-f` stops at the firmware
prompt.

Files move with an exchange disk: `cm2-xchg pack` writes one from host
files, `-x` attaches it as `sd1`, the guest reads it with
`tar xmf /dev/rsd1a` and writes results with `tar cf /dev/rsd1a ...`, and
`cm2-xchg unpack` extracts them on the host. With `-N`, graphical
programs draw on an X server on the host (section 6.14).

### 6.13 Firmware

**Two configurations.** The launcher boots one of two firmware images
and treats them alike: the firmware's entry in its table of known
firmware says whether it has the 600MP's `vme` node, and the launcher
passes the NVRAM script exactly when it does not (invariant I11). The
patched OpenBIOS, which has the node and a fixed SCSI probe, is the
primary configuration. QEMU's bundled OpenBIOS with the script is the
backup, supported with tests of its own, and the research tools use the
script too (decision M8, section 17.2). A cm2-qemu installation holds
one of the two (section 7.4).

**The backup: the bundled OpenBIOS with the NVRAM script.** The bundled
firmware is the `openbios-sparc32` that the pinned QEMU release carries,
unmodified: OpenBIOS 1.1, 382,048 bytes in QEMU 11.1.2 (research survey
§12). It is the firmware under which SunOS 4.1.4 was measured, and it needs
no cross toolchain. The launcher's table of known firmware holds its
SHA-256 with a flag
saying that it lacks the 600MP's `vme` node. For such a firmware the
launcher puts two NVRAM variables in the machine list: `use-nvramrc?=true`,
and `nvramrc` holding the NVRAM script, one line of Forth that the firmware
runs at power-on. The script is a constant of the launcher with the text of
`research/qemu/nvramrc-600mp.sh`, under which SunOS 4.1.4 was measured to
install, boot and attach the FEBI (research survey §10 to §12). It
supplies two things the firmware lacks:

1. **The `vme` node** under `/iommu`, with a name and two register sets
   (section 7.5). SunOS records the PROM node named `vme` during
   autoconfiguration, and configuring any VME device dereferences that
   record (research survey §10).
2. **A `disk` alias** for the disk at SCSI target 3, set as a property of
   `/aliases`. OpenBIOS's SCSI probe counts absent targets as disks, so
   its own aliases name the boot disk `disk2` or `disk3` and no `disk`
   alias exists (research survey §12).

The script is part of the machine list and so of the identity
(section 7.4). It runs on every boot.

**Booting.** The launcher sets `boot-device` to `sd(0,3,0)`, OpenBIOS's
per-target alias, which does not depend on counting disks; an exchange
disk at target 1 would otherwise be the first disk. Single-user runs set
`boot-command` to `boot sd(0,3,0) -s`. Both were measured with the bundled
firmware (research survey §12). The script cannot start a boot itself: a
boot begun from `nvramrc` runs before the firmware is ready and crashes
(`research/qemu/nvramrc-600mp.sh`), so booting is left to `boot-device`
and `boot-command`.

**The primary: the patched OpenBIOS.** The OpenBIOS source of the same
release with two patches has what the script supplies, so it runs with no
script; its entry in the launcher's table says that it has the node. The
patches:

1. **SCSI probe.** In `drivers/esp.c`, `do_command` waits for the
   bus-service, function-done or disconnect interrupt after selecting a
   target but never checks which one arrived. A selection timeout ends in
   a disconnect, so absent targets are probed as present: they get device
   nodes and `UNKNOWN` aliases, and they take the disk counter's first
   slots (research survey §12). The patch fails the command when the
   disconnect interrupt arrives. It is generic, and the `disk` alias then
   names target 3 when that is the only disk.
2. **The 600MP's `vme` node,** with every property the real 600MP PROM
   shows [VMEIG pp. 32-33], listed in section 7.5. The firmware creates it
   only when fw_cfg carries the VME interface's item, `FW_CFG_ARCH_LOCAL +
   3` (0x8003), a 16-bit value of 1, which a machine adds exactly when it
   creates the interface, as the SS-600MP machine does (invariant I11).

**Building the patched firmware.** The build compiles OpenBIOS from
`roms/openbios` of the pinned QEMU release, with the two patches, in
OpenBIOS's sparc32 configuration, which compiles with `-m32`; it needs a
sparc64 cross compiler (no C library: OpenBIOS carries its own,
`roms/openbios/libc`), `toke` from fcode-utils, and `xsltproc`. These
come from OpenBIOS's builder container (decision M17, section 17.2),
`ghcr.io/openbios/openbios-builder:master`, pinned by digest. Its
definition, `roms/openbios/docker/Dockerfile.builder`, installs the
`gcc-multilib-sparc64-linux-gnu` package and `xsltproc` on the image
`ghcr.io/openbios/fcode-utils:master`, and OpenBIOS's own CI builds
sparc32 in it (`roms/openbios/.github/workflows/main.yml`, lines 13-27).
cm2-qemu's build script runs the firmware build in it under docker, with
colima providing docker's virtual machine on macOS. *Inference:* the
image is built for x86-64 only (the same definition installs the 32-bit
x86 C library), so on Apple Silicon it needs a colima profile with
Rosetta emulation; the first build on the primary host settles it.

OpenBIOS embeds the time of its build, to the minute, in its version
string [QEMU, `roms/openbios/Makefile.target`], so two builds from the
same inputs differ in those bytes. Nothing depends on identical rebuilds:
the launcher identifies a firmware by its hash, and cm2-qemu records the
source revision and patches a binary was built from. Users never build
firmware.

### 6.14 The guest network

`cm2-launcher run -N` connects the guest's Ethernet interface to QEMU's
user-mode network, so that programs in the guest can open connections to
the host. It exists for X. Thinking Machines' graphical programs ask for an X
display: C*'s programs built with the CMSR library, such as `julia.cs`
and `life.cs`, and *Lisp's graphics demos. With the network they draw on
an X server on the user's host, such as XQuartz; without it they attach,
cold boot and stop at the display prompt (run record
`historical/qemu/runs/starlisp-1/README.md`, run `r4e`). The CM-2's
framebuffer (manual §11.3) is the other way to draw, with no network: a
machine configured with `io framebuffer:B:I` lists the board in the
display menu of each gang that finds it, and the picture reaches `-G`
and the front panel's page (`design-framebuffer.md` §§6.3, 7.5, 7.6).

The option is off by default. The guest's Ethernet controller exists in
every run, and `-N` only gives it a backend; nothing reaches `cm2-emu`
(invariant I16). What the guest reaches is wide: every service on the
host's loopback interface, the front-panel viewer's port among them,
behind its token (`design-panel.md` §10); slirp's name server at
10.0.2.3, on the guest's own network, which answers lookups through the
host's resolvers with no route [QEMU `qemu-options.hx`, `-netdev user`,
`dns`]; and, once someone in the guest adds a default route through
10.0.2.2, everything the host reaches, its local network and the
Internet. The project owner accepted that reach (decision M23; section
10.6).

An X client's connection takes this path. The client connects to the
guest's name for the host, `host` (10.0.2.2), port 6000 + D for display
D. Its frames leave the guest through `le0`. slirp, inside QEMU, ends
the guest's TCP connection and opens a host socket to 127.0.0.1, port
6000 + D, which the X server accepts. Replies come back the same way,
from the host socket through slirp to frames that `le0` receives.

**The interface.** QEMU's sun4m machines, the SS-600MP among them, all
create the on-board LANCE Ethernet controller behind its DMA channel
(`ledma`), at physical address 0xE_F006_0000 on the SS-600MP (QEMU
`hw/sparc/sun4m.c:293-339`, `:1201`). No cm2-qemu commit touches it or
its DMA channel [CM2-QEMU]. SunOS 4.1.4 attaches it as `le0` ("le0 at
SBus slot f 0x60000 pri 6 (onboard)", Ethernet address
52:54:0:12:34:56, in every boot of the run record's console logs).

Without `-N` the controller has no host backend, since `-nodefaults`
creates none (QEMU `system/vl.c:1362-1366`). Its frames go nowhere,
QEMU warns once that `lance.0` has no peer, and the guest sees a Sun
whose Ethernet port has no cable. With `-N`, QEMU's `-nic` option makes
an on-board NIC entry, and the controller takes it: the machine asks
for the first entry whose model is `lance` or unnamed (QEMU
`net/net.c:1151-1174, 1823-1900`; `hw/sparc/sun4m.c:303, 317-323`). The
Ethernet address stays the same, since QEMU assigns it by one rule with
an entry or without one (QEMU `net/net.c:209-230`; *inference* from the
code, which scenario `network` checks).

**The other end.** QEMU's `user` backend is libslirp, a TCP/IP stack
inside the QEMU process that runs with the user's rights. Each TCP
connection the guest opens becomes a socket that QEMU opens on the
host. One to slirp's host address, 10.0.2.2, goes to the host's
127.0.0.1 [LIBSLIRP `sotranslate_out4`], since QEMU never sets
libslirp's option that forbids it. No host port is forwarded into the
guest, so nothing on the host opens a TCP connection to it.

UDP is looser. slirp's host socket for a guest's UDP port is connected
to no peer, and slirp passes every datagram it receives there to that
guest port, whoever sent it [LIBSLIRP `udp_input`, `sorecvfrom`]. Once
the guest sends a datagram from a port, its receiver knows the host
socket's port, and anyone who can reach that port can send datagrams to
the guest program that owns it, which may be a daemon such as
`in.routed`. slirp closes the socket four minutes after its last
datagram in either direction [LIBSLIRP `SO_EXPIRE`], so traffic keeps
it open. This is part of the accepted reach (section 10.6).

**QEMU's arguments.** The network is one part of the run list, present
with `-N` and absent without it (section 7.4):

```text
-nic user,model=lance,net=10.0.2.0/24,host=10.0.2.2,ipv6=off
```

| Option | Why |
|---|---|
| `user` | the backend: libslirp, which cm2-qemu's build requires (section 7.4) |
| `model=lance` | the NIC entry the machine's LANCE takes |
| `net=10.0.2.0/24`, `host=10.0.2.2` | QEMU's defaults [QEMU `qemu-options.hx`, `-netdev user`], written out so that the part states the addresses the image's files assume; one launcher test checks that the two agree (*Addresses*, below) |
| `ipv6=off` | SunOS 4.1.4 has no IPv6. With IPv6 on, slirp sends router advertisements unasked, at random intervals of 200 to 600 seconds from its start [LIBSLIRP `icmp6_post_init`, `ra_timer_handler`, `NDP_MaxRtrAdvInterval`]: frames the guest can only drop, at times that differ from run to run |

Left out: `hostfwd`, since nothing on the host connects into the guest;
`guestfwd`, `smb`, `tftp` and `bootfile`, since the guest boots from its
disk and reaches the host by address, and `smb` would start a Samba
server; and `restrict=on`, which cuts the guest off from the host
itself [QEMU `qemu-options.hx`, `restrict`], so that X could pass only
through a `guestfwd` rule. A rule's target is one character device that
every connection shares, or a command started for each connection
(QEMU `net/slirp.c:1118-1200`); neither carries X's separate
connections without a process the vector would start (section 10.5).

**Addresses.**

| Address | What it is |
|---|---|
| 10.0.2.0/24 | slirp's network, and `le0`'s |
| 10.0.2.2 | the host as the guest sees it: slirp's host address, whose connections go to the host's 127.0.0.1; the image's `/etc/hosts` names it `host` |
| 10.0.2.3 | slirp's name server [QEMU `qemu-options.hx`, `-netdev user`, `dns`], which the image does not configure |
| 10.0.2.15 | the guest's `le0`: the address slirp's DHCP server hands out first [QEMU `qemu-options.hx`, `hostfwd`]. SunOS 4.1.4 has no DHCP client, so the image sets it in its own files |

SunOS's boot scripts set each interface's mask with `netmask +`, which
looks the network up in `/etc/netmasks` [SUNOS414-CD `etc/rc.boot`,
`etc/rc.local`, `ifconfig(8C)`]. The image's `netmasks` gives network
10 the mask 255.255.255.0 [SUNOS414-CD `netmasks(5)`], so `le0` is on
10.0.2.0/24, slirp's own network, and every other address, inside
10.0.0.0/8 or not, goes through a route. The guest has no default
route: the address it uses, 10.0.2.2, is on its own network.

The addresses are literals in two places: slirp's network and host
address in the vector's `-nic` part, and the guest's and the host's
addresses in the generator's `hosts` formatter (section 6.9). One
launcher test ties them (section 11.2). It reads `net=` and `host=`
from the `-nic` part, and checks that the generated `/etc/hosts` gives
the guest's name an address inside `net` other than the host's and the
name server's (the network's .2 and .3), and gives `host` the address
`host=` names. The guest-configuration hash covers the files like
every generated file (invariant I7), so an image that a generator with
other addresses built is refused instead of booting with files that do
not match the network.

**Selecting it.** `-N` is a flag of `cm2-launcher run` and `cm2-launcher
restore` (section 7.1), not a key of the launcher configuration (decision
M23: a configuration says what the machine and the front end are, and a run's
attachments are flags, as the exchange disk and the CD are; the network
changes neither, section 5.7). It composes with the other flags as
follows:

- **Paired snapshots.**
  - *The rule.* `-O` with `-N` is a usage error, refused when the
    arguments are checked, before anything starts, as `-O` with `-C` is
    (`design-snapshot.md` §6.3; decision M23).
  - *Why.* First, slirp saves none of the connections the guest opened,
    only those of `guestfwd` rules [LIBSLIRP `slirp_state_save`], so a
    restored X client would have lost its server. Second, the snapshot's
    migration stream would hold slirp's section, and QEMU refuses a
    stream with a section it does not know (QEMU `net/slirp.c:677-679`;
    `migration/savevm.c:2703-2711`), so every restore of it would need
    `-N`.
  - *What a restore may do.* No paired snapshot holds network state, so
    `cm2-launcher restore` may attach the network to any paired snapshot, or
    not: `cm2-launcher restore -N` starts slirp fresh, as a cable plugged
    into a running machine. A snapshot taken after a cold boot without the
    network is restored with it, so the refusal costs little.
  - *Inference and its check.* QEMU loads a stream that lacks the
    section of a backend it has (*inference* from `qemu_loadvm_state`,
    which acts on the sections the stream holds); scenario `network`
    checks it (section 11.4).
- **Recordings.** `-o` works as in any run. The network acts on the
  guest, upstream of the access stream: it changes which accesses the
  guest makes, so a run with it records other accesses than one
  without, but never what the machine does with an access; a network
  run's recording replays bit for bit like any other (invariant I5).
- **Everything else.** Sessions, batch runs, `-1`, `-i`, `-x` and `-P`
  compose with `-N` with no rule of their own. The image builder never
  passes `-N`.

**Determinism.** A QEMU run is already outside the deterministic
boundary: its host I/O completes at varying virtual times, and the
comparison boundary is the replay of its recording (design §10.3,
§11.1). The network adds host I/O of the same kind, so invariant I12's
premise excludes a run with `-N`, as it excludes console input. What
holds is narrower:

- slirp's work and a frame never overlap, since both run under the BQL
  (*Cost and the exchange*, below);
- Xlib waits for a reply with no timeout of its own;
- the guest's TCP timers, for connection setup and retransmission, run
  on the guest's clock, and under instruction counting with `sleep=off`
  an idle guest's clock jumps to its next timer. While the host is slow
  to answer, those timers can run out in little host time, and a
  connection can then fail although the X server is up.

The last is an accepted limitation: the user starts the program again.
How often it happens is unmeasured; scenario `network` delays its
answer to cover the common case, a guest that waits idle for data
(section 11.4). Two things make a network run explicit: the result
file's `network` line, `user` for a run with `-N` and `none` otherwise
(section 5.5), and the notice the launcher prints when it spawns QEMU
for such a run, through its one printing function (section 6.8): "cm2-launcher:
guest network attached: the guest reaches this host's loopback
interface at 10.0.2.2".

**The guest's files.** SunOS's `/etc/rc.boot` runs on every boot,
single-user included: its own single-user branch checks the file
systems, and single-user boots print its messages (run record, every
`-1` run). It does three things with the network files
[SUNOS414-CD `etc/rc.boot`, SCCS 1.44]:

- it sets the host name from the files that `/etc/hostname.??0`
  matches;
- it configures each interface that a file `/etc/hostname.IF` names,
  with `ifconfig IF NAME netmask + -trailers up`, NAME being the file's
  contents, which `ifconfig` looks up in `/etc/hosts`;
- it asks RARP for the address of every interface still down.

The installation that research-methods §6.1 measured, which the image
builder repeats (section 6.9), answers that the host is not on a
network, and its disks have no file for `le0`. Every boot prints "le0:
RARP timed out", and the host name comes from another file of the
pattern, by inference `/etc/hostname.xx0`, `xx0` being the one name
rc.boot does not configure as an interface.

The image builder therefore installs three generated files in every
image (section 6.9; decision M23):

- `/etc/hostname.le0`, holding the host name, after removing every other
  `/etc/hostname.*` file, so that rc.boot's pattern finds one name;
- `/etc/hosts`, with three lines: Sun's loopback line, `127.0.0.1
  localhost loghost` [SUNOS414-CD `etc/hosts`]; `10.0.2.15 HOSTNAME`;
  and `10.0.2.2 host`. The last is a *labelled choice*: it names the
  host, so that a display is named `host:0` and no X client needs to
  take a numeric display name, which Thinking Machines' copy of
  `libX11.a` might not (section 17.1);
- `/etc/netmasks`, the one line `10.0.0.0 255.255.255.0`, in place of
  Sun's sample entries, which name networks `le0` is never on.

The host name is none of `host`, `localhost` and `loghost` (section
5.7), and the whole of `/etc/hosts` is written, so each name in it has
one address whatever the installation put there. Every boot of the
image then brings `le0` up at 10.0.2.15, with or without `-N`, and no
boot waits for RARP. One image serves both kinds of run, and the
guest-configuration hash covers the three files (invariant I7).

The user sets the display in the shell that starts a program,
`DISPLAY=host:0; export DISPLAY`, since nothing sets it in the
single-user shell, whose environment does not even set `HOME` (run
record, run `r1`). Or the user types `host:0` at the prompt that
*Lisp's graphics code and the CMSR programs print when `DISPLAY` is
unset
(`historical/archive/cmss61-zip/x-optional/starlisp/graphics/f6101/cmvu-ll-lucid.lisp`,
`default-lucid-x-host`; run `r4e`). The launcher sets nothing in the
guest: the image boots like an original front end and has no autotest
hook (section 6.9).

Disks the builder did not make, such as a session imported with
`cm2-launcher session-import` or one installed by hand on a blank disk, have
none of these files. The user-facing documentation gives the same
configuration as commands, run as root in the Bourne shell: a
single-user boot's shell is `sh`, and after a multi-user login as root,
whose shell is `csh`, the user types `exec /bin/sh` first, since under
`csh` the first line fails and the rest would leave the guest without a
host name. They keep the host name the disk already has, which must be
none of `host`, `localhost` and `loghost`, as for an image:

```sh
h=`hostname`
rm -f /etc/hostname.*
echo $h > /etc/hostname.le0
cat > /etc/hosts <<EOF
127.0.0.1	localhost loghost
10.0.2.15	$h
10.0.2.2	host
EOF
echo '10.0.0.0	255.255.255.0' > /etc/netmasks
```

They take effect at the next boot; `ifconfig le0 10.0.2.15 netmask
255.255.255.0 up` brings the interface up in the running one.

**The host's side.** The X server must listen on TCP port 6000 + D and
admit connections from 127.0.0.1, where slirp's connections come from.
It admits them by address, `xhost +127.0.0.1`, rather than by an
`xauth` cookie, which would have to be copied into the guest after
every start of the server (*labelled choice*). The user-facing
documentation gives the steps for XQuartz and X.Org, and what they
expose (section 10.6).

**Cost and the exchange.** Without `-N` nothing changes. With it, slirp
runs in QEMU's main loop under the BQL, and vme-remote holds the BQL
from a frame's stamp to its reply (section 6.4), so the two are
serialized: slirp never runs during a frame, and a guest access that
starts a frame waits for the BQL while the main loop finishes its slirp
work. slirp adds no thread. The network has no budget of its own;
nothing in the machine waits on it.

**Failures.**

| Failure | What happens | What the user sees |
|---|---|---|
| no X server listening on the port | the host refuses slirp's connection, and slirp refuses the guest's | the program's own message that it cannot open the display; the run goes on |
| the X server refuses the client | the server closes the connection | the program's message, with the server's reason |
| a disk without the guest's files | `le0` stays down, and `host` is unknown | the program's message that it cannot open the display |
| a run without `-N` | `le0` is up, but its ARP requests get no answer | the program's message once the guest's connect times out, which instruction counting makes quick in host time while the guest idles (*estimate*) |
| the X server ends while a program draws | the connection is reset, and Xlib's I/O error ends the program | the program's message; the run, and the machine, go on |

None of these reaches `cm2-emu`, which never learns that a network
exists.

## 7. Interfaces

### 7.1 Commands

The user runs the launcher, `cm2-launcher`. `cm2-emu` is the emulator's
program, which the launcher runs and which any other front end can run
(design D30). A letter means the same in both, as in every front-end
command (section 7.3), with one difference of form: `-c` names the
launcher configuration for the launcher and a cm2 configuration for
`cm2-emu`, and `-P` names a port for the launcher and an inherited
descriptor for `cm2-emu`.

**The launcher, `cm2-launcher`.**

```text
cm2-launcher run [-1FINRfil] [-B size] [-C cdrom] [-G picture]
        [-M resource=limit] [-O snapshot] [-P port] [-S sessiondir] -c config [-g imagedir]
        [-n fastpath] [-o recording] [-q qemudir] [-w rundir] [-x exchange]
        [-y symbols]
```

Runs the configured machine with the full-system front end. A run is a
*batch run*, on a fresh overlay of the image that is discarded afterwards
(`-g` without `-S`), or a *session run* (`-S`). A session that does not
exist is created by its first run, from `-g` (an overlay on that image) or
from `-B` (a blank disk); naming `-g` or `-B` for a session that exists is
an error. The machine is built with the empty-log FEBI EEPROM input, and
its initial digest, with the configuration and the cost model, names the
machine in the recording's header (section 5.3).

| Flag | Meaning |
|---|---|
| `-1` | boot single-user (section 6.13, *Booting*; decision M16) |
| `-B size` | create the session's disk blank, `size` MiB (64 to 4,096), with its clock at the front-end epoch (section 6.7); needs `-S` naming a directory that does not exist; used by the image builder |
| `-C cdrom` | attach a raw CD image, read-only, at SCSI target 6 |
| `-F` | run the machine with no fast paths, as `cm2-emu serve -F` |
| `-G picture` | write the framebuffer's picture to this file when the run ends, as `cm2-emu serve -G`; the launcher passes the path made absolute, and a machine without a framebuffer refuses the flag (`design-framebuffer.md` §7.6) |
| `-I` | the strict switch (design D7), as `cm2-emu serve -I` |
| `-M resource=limit` | a budget limit, as `cm2-emu serve -M`; may repeat |
| `-N` | attach the guest network: QEMU's user-mode network on the on-board Ethernet, through which guest programs reach the host's loopback interface at 10.0.2.2, for an X server there (section 6.14); refused with `-O` |
| `-O snapshot` | take a paired snapshot into this file when the launcher receives SIGUSR1, once per run (`design-snapshot.md` §6.3); the file must not exist and its directory must, which the launcher checks at launch and `File.link` checks again when it publishes; the per-user key is checked, and created if missing, before anything starts; refused with `-C` or `-N` |
| `-P port` | show the front panel: the launcher starts the front-panel viewer, which listens on 127.0.0.1 at this port, 0 for any free one, and the launcher prints the page's URL (`design-panel.md` §§6.9, 7.4) |
| `-R` | pace modeled time to host time (`design-panel.md` §6.6) |
| `-S sessiondir` | run on this session, creating it when it does not exist |
| `-c config` | the launcher configuration (section 5.7): a path, or the bare name of a shipped one, such as `cm2-8k` (section 7.7) |
| `-f` | stop at the firmware prompt instead of booting |
| `-g imagedir` | the image: for a batch run, the base of a fresh overlay; when creating a session, the session's image |
| `-i` | console and monitor on the terminal |
| `-l` | log the guest's errors to `qemu.log` in the run directory (QEMU's `-d guest_errors`); for debugging, because a guest can make that log grow without bound (section 5.5) |
| `-n fastpath` | disable one fast path by name, as `cm2-emu serve -n`; may repeat |
| `-o recording` | have the machine write the recording to this file, which must not exist |
| `-q qemudir` | the cm2-qemu installation (section 7.4); default from the environment variable `CM2_QEMU` |
| `-w rundir` | use this run directory, created by the caller: owned by the user, mode 0700, empty; the launcher leaves it in place |
| `-x exchange` | attach this exchange disk, read-write, at SCSI target 1 |
| `-y symbols` | the symbol file from which the front panel's page names routines and macroinstructions, passed to `cm2-emu serve -y`; needs `-P`; `design-panel.md` §7.4 gives its default |

The launcher runs the `cm2-emu` that the environment variable
`CM2_EMU` names, or else the first on `PATH`, or else the one beside the
tools (section 7.7), resolved to an absolute path without symbolic
links (section 6.8).

*Exit status:* 0 when the result file reads `end exit`, `qemu-status exit
0` and `machine-status exit 0` and the launcher did not kill the machine
for a malformed report or one out of its place; 1 otherwise. The result
file (section
5.5) says why. It is written into the run directory unless that
directory could not be made, and a run directory that the launcher
created is removed, result file included, when the exit status is 0
and the result's `panel` is neither `lost` nor `killed`; `-w` keeps it
(section 5.5).

```text
cm2-launcher restore [-FNRil] [-G picture] [-M resource=limit] [-O snapshot]
        [-P port] [-S sessiondir] -c config [-g imagedir] [-n fastpath]
        [-o recording] [-q qemudir] [-w rundir] [-x exchange] [-y symbols]
        snapshot
```

Restores a paired snapshot (`design-snapshot.md` §6.4): without `-S` as
a batch run, and with `-S` into a session it creates, whose directory
must not exist. `-g` names the snapshot's image exactly when it has one,
and `-x` an exchange disk of the size the snapshot records exactly when
it records one. The launcher configuration must describe the machine and
the front end the snapshot was taken from: the machine checks the
machine settings against the configuration its snapshot carries
(`design-snapshot.md` §6.2), the launcher checks the identity hash,
which QEMU's machine and memory enter, against the snapshot's
(`design-snapshot.md` §6.4), and an image's manifest checks the guest
files, which the host name enters, as for any run (invariant I7). The
time-report interval may differ, since nothing records it (section 5.7).
The other flags mean what they mean for `cm2-launcher run`, `-O` included,
except that a restore never creates the key; `-N` attaches the guest network
to the restored guest, whose run had none, since a run with the network
takes no paired snapshot (invariant I16). A restore has no `-1`, `-B`,
`-C` or `-f`, which describe a boot, and no `-I`, since the snapshot
names the strict switch. A machine snapshot, which has no front end, is
refused, naming its magic. Exit statuses are `cm2-launcher run`'s.

```text
cm2-launcher replay [-Rv] [-G picture] [-P port] [-c config] [-y symbols]
        recording [snapshot]
```

Replays a recording with `cm2-emu replay`, which it runs with `-R` and
`-v` as given, `-G` and `-y` with their paths made absolute, `-P 5` with
`-P`, one `-s KEY=VALUE` for each `machine.`
line of the launcher configuration with `-c`, then `--` and the
operands, so an operand that begins with `-` stays an operand, and whose
exit status it returns. Without `-c` the machine is built from the
configuration the recording carries (section 5.3); with it, the
recording's configuration must equal the launcher configuration's
machine settings, and the launcher configuration's `frontend.` keys are
checked but used for nothing, since a replay runs no front end. A
snapshot operand whose first eight bytes are a paired snapshot's magic
is checked first, and its machine half, copied into a private temporary
directory, takes its place (`design-snapshot.md` §6.7). The check is
against damage, not against forgery: the header's structure and the
machine half's hash, and not the tag, so a replay needs no per-user key
and replays a snapshot that another user took; the launcher prints that
the snapshot's tag was not checked (decision 7 of `design-snapshot.md`
§16). Any other operand is passed on as it is, for `cm2-emu replay` to
check. The launcher runs `cm2-emu replay` in a process group of its own
and waits for it as for any short-lived child (section 6.8, *Before the
loop*): the first SIGINT, SIGTERM, SIGHUP or SIGQUIT sends it SIGTERM,
and a second SIGKILL. With `-P` it starts the viewer first, as a run
does (`design-panel.md` §6.9, *Start*), with the launcher's standard
error as the viewer's, since a replay has no run directory; then it
spawns `cm2-emu replay` and runs a loop of its own until both children
have been reaped. Each pass:

1. waits in `IO.select` on the report pipe until the report has been
   decided, and on the signal pipe, for at most 100 ms and no longer than
   until the viewer's next deadline;
2. reaps every child that has exited and records its status;
3. acts on the queued signals: the first SIGINT, SIGTERM, SIGHUP or
   SIGQUIT sends `cm2-emu replay` SIGTERM unless it has been reaped, and
   a second sends SIGKILL to each child not yet reaped;
4. reads the report pipe as step 5 of section 6.8's loop does, and acts
   on the report at once, since a replay has no control channel: an
   accepted report is printed, and a failed one sends the viewer SIGKILL
   and `cm2-emu replay` SIGTERM, each unless it has been reaped, prints
   why, and makes the exit status 1;
5. acts on the viewer's deadline as step 6 of section 6.8's loop does:
   10 s from its spawn while the report is undecided, then the end wait,
   from when the report has been accepted and `cm2-emu replay` reaped,
   whichever comes last.

A replay that ends before the viewer has reported therefore takes
nothing from the viewer's time to start (`design-panel.md` §6.9). The
command exits with `cm2-emu replay`'s status, or 1 after a failed
report. The temporary copy of a paired snapshot's machine half holds the
machine's memories, the control store included, so it can hold Thinking
Machines microcode (`design-snapshot.md` §10); the launcher removes the
directory on every way out of the command, a signal's included, and only
the launcher's own death leaves it in `TMPDIR`, private to the user. An
interrupted replay exits 1.

```text
cm2-launcher session-import [-q qemudir] -S sessiondir disk clock
```

Makes a session (section 5.5) whose disk is a standalone copy of a qcow2
disk the user already has, such as a SunOS installation made before the
launcher existed, with `clock`, decimal seconds since 1970, as its first
high-water mark. `sessiondir` must not exist; `-q` is `cm2-launcher
run`'s. The source may be an overlay with a backing chain, whose files are
copied into one standalone disk. Every file of the chain is untrusted input,
and `qemu-img` reads only the files the launcher resolved and checked,
through descriptors it inherits, and opens no name a header holds,
unless the same user rewrites a file of the chain while the import runs
(section 10.6):

1. It walks the backing chain from `disk`, level 0, without `qemu-img`.
   It resolves each level's name to a real path with `File.realpath`,
   which follows symbolic links; refuses a path that `lstat` does not
   find a regular file, before it opens it, so a backing name cannot
   make the walk open a device; opens the path through the input funnel
   (section 10.4) with `O_NOFOLLOW`, so a link that appears at the
   resolved path after the resolution is refused, and the funnel checks
   the open file again; and keeps it open until the copy ends. It reads
   the first cluster, up to 2 MiB, and leaves the file's offset at 0.
   The layer check (`Image.check_layer`) then requires:
   * the magic `QFI\xfb`, version 2 or 3, and a virtual size below 2^63,
     as section 5.4; for version 3, a header length of at least 104
     bytes, while a version 2 header is the 72 bytes before version 3's
     fields; the header within the file and within the first cluster;
   * cluster bits of 9 to 21;
   * for version 3, no external data file (incompatible bit 2) and no
     incompatible feature bit that QEMU 11.1.2 does not know (it knows 0
     to 4); version 2 has no feature bits, and its extensions begin at
     byte 72 (section 5.4);
   * a backing name, when the header holds one, of 1 to 1,023 bytes
     without a NUL, inside the first cluster and the file;
   * header extensions that fit their area, and a backing-format
     extension, when there is one, of at most 15 bytes.

   These are the bounds `qemu-img` itself applies (`block/qcow2.c`,
   `qcow2_do_open` and `qcow2_read_extensions`). A backing name is
   followed only when it is a plain local path: one with a colon before
   its first slash, which QEMU reads as a protocol prefix (`block.c`,
   `path_has_protocol`), `json:` among them, is refused. The name is
   resolved as QEMU resolves it: an absolute name stands as it is, and a
   relative one is joined to the text before the last slash of the name
   by which the walk reached the image that holds it, with nothing
   collapsed (`block.c`, `path_combine`). A backing format other than
   `qcow2` is refused, and every level must carry qcow2's magic, so no
   raw file, a private file in particular, joins a chain. A file met
   twice, by device and inode, is a loop, and a chain of more than 16
   images is refused (*labelled choice*: deep enough for any chain of
   overlays a user keeps, small enough that the walk is cheap). A
   refusal names the level, the file and the rule, and comes before
   anything is made. The command then prints every file it will read,
   `cm2-launcher: session-import reads PATH` for the source and `cm2-launcher:   backed by
   PATH` for each backing file, in order.
2. `clock` must be at or after the front-end epoch (section 6.7, rule
   1) and pass rule 6. It must also be later than every time the disk's
   guests wrote, which the launcher cannot check without reading the
   guest's file systems, so the caller names it (*labelled choice*).
3. It makes the session under a temporary name, with its lock first,
   as step 3 of section 6.8 does, and has `qemu-img convert -q -O qcow2
   SOURCE DISK` copy the chain into the session's `disk.qcow2`. SOURCE
   is one name the launcher builds for the whole chain, a qcow2 node per
   level, each with its file and its backing, the last's null:
   `json:{"driver":"qcow2","file":{"driver":"file","filename":"/dev/fd/3"},"backing":{...,"backing":null}}`.
   Level N's file is `/dev/fd/(3 + N)`, the descriptor of the file the
   walk opened and checked, which `qemu-img` inherits at that number
   through the one function that runs a short-lived child (section 6.8,
   *Before the loop*). `qemu-img` then opens no backing name a header
   holds, since a node whose `backing` is null opens none (QEMU
   `block.c:4116-4128, 4202-4203`): with an unreadable file at the
   absolute name the top's header holds, it copies the chain all the
   same, while a convert that takes the top's backing from its header
   fails there. A relative name it would resolve against the
   `/dev/fd/N` name of the image that holds it; in the measured chain
   that gives `/dev/fd/../b/base.qcow2`, which names no file
   (*inference*), so an open of it would have failed the copy too (host
   measurements §13.1). It reads the files behind the descriptors, so a
   chain whose files were moved away after they were opened, with other
   images put at their paths, is copied with the opened files' contents
   (host measurements §13.1). It copies every level's data into one
   image without a backing file (host measurements §13). On macOS
   opening `/dev/fd/N` duplicates the descriptor; on Linux it reopens
   the same file through `/proc` (*inference*: not measured on Linux).
   No host path enters the name, which `JSON.generate` writes. QEMU's
   `key=value` form cannot say "no backing": `backing=null` names a node
   called `null`, and qemu-img 11.1.2 warns that an empty `backing=` is
   deprecated. `qemu-img convert` only reads its source.
4. The copy is made mode 0600, passes section 5.4's header check and is
   flushed through the drive's cache (section 5.5): `qemu-img convert`
   writes its output with the cache mode `unsafe`, which never flushes
   (QEMU `qemu-img.c:2234`), and QEMU's flush is `fdatasync` or `fsync`,
   never `F_FULLFSYNC` (`util/osdep.c:614-621`). The session file is
   written with `image-dir none`, `clock` and `state clean`; and the
   directory takes its name with `File.rename`, which fails if a
   directory that is not empty has appeared in its place, and the
   directory that holds it is flushed.

The session's handle (section 6.8, step 10) makes the session, writes
its file and gives it its name. A failure, or a first SIGINT, SIGTERM,
SIGHUP or SIGQUIT, at any step before the rename has the handle remove
the temporary directory, with the lock held until then, and exits 1, so
nothing is left in the session's place; `qemu-img` runs as any
short-lived child does (section 6.8, *Before the loop*). Every file the
walk opened is closed however the import ends. A line the command
cannot print stops its printing and nothing else. Success exits 0. Runs
on the session then go on as on any session without an image (section
6.7, rule 3).

```text
cm2-launcher image-seal -S sessiondir -c config imagedir
cm2-launcher image-seal -a imagedir
```

The first form writes `imagedir/manifest` (section 5.4) for the
`image.qcow2` in `imagedir`: it hashes the image and checks its header in
the same read, regenerates the guest files from the launcher
configuration, whose machine settings it reads through `cm2-emu config`
as step 1 of section 6.8 does, and hashes them, takes
`guest-clock-end` from the session's clock, read with the session's lock
taken as a run takes it, without waiting, and released once the file has
been read, and tags the result under the per-user key (section 5.4).
The manifest must not exist. The second form
adopts an image made elsewhere (decision M7, section 17.2): it validates
the manifest's syntax, the image's hash and its header, prints that the
image's contents have not been checked, and replaces the tag with one
under this user's key. Both create the key if it does not exist. Both
write the manifest whole or not at all: a signal that ends the command
before the manifest takes its name, one that comes during its durable
flush included, leaves the image directory as it was. Both exit 0 on
success and 1 on failure.

**The emulator, `cm2-emu`.**

```text
cm2-emu boot ...
cm2-emu serve [-FIR] -E bus-timeout [-G picture] [-M resource=limit]
        [-O snapshot] [-P fd] [-U interval] [-c config | -s key=value ...]
        [-n fastpath] [-o recording] [-r snapshot] [-y symbols]
cm2-emu replay [-FRv] [-G picture] [-P fd] [-c config | -s key=value ...]
        [-n fastpath] [-y symbols] recording [snapshot]
cm2-emu config (-c config | -s key=value ...)
```

Every command takes the CM-2's settings from a cm2 configuration file
(`-c`) or from `-s` flags, one per key, and never from both (section
5.7); either form gives the same configuration, with the same canonical
text and hash (invariant I15). `config`, and `serve` without `-r`, need
one of the two. `serve -r` and `replay` build the machine from the
configuration that their snapshot or recording carries, and settings
given to them are a cross-check: they must name that configuration, or
the command refuses before it builds anything, naming both hashes
(section 5.3; `design-snapshot.md` §6.2). `serve -r` reads that
configuration from the snapshot's first row, the identity, and has it
before it builds anything, so it opens the front panel's channel with it
as `serve` does with a given one; the snapshot is still read once, in
order (`design-snapshot.md` §§6.2, 7.2).

`boot` is the native microcode loader (`design-sequencer.md` §7.4).

`serve` builds the machine from the configuration, with the empty-log
FEBI EEPROM input, and serves the FEBI as the server of the vme-remote
protocol over felink on descriptor 3, with the control channel on
descriptor 4 (sections 5.2, 5.9, 6.5) and, with `-P`, the front panel's
channel on the descriptor `-P` names. It refuses to start unless each is
an open stream socket and descriptors 3 and 4 are two sockets, not one,
and it makes felink non-blocking before it writes anything, so that a
front end that stops reading cannot stop the machine inside a send
(section 6.5). It reads nothing on standard input and writes nothing on
standard output; its diagnostics go to standard error. It spawns
nothing, listens on no port and knows nothing about the program at the
other end of any channel. That program must read descriptor 4 until end
of file, past `ended`: the machine sends its reports with blocking
writes and exits only after `end`, and a socket pair that nobody reads
takes 8,192 bytes before a write blocks (host measurements §10), far
less than 64 warnings of up to 2,048 bytes each.

| Flag | Meaning |
|---|---|
| `-E bus-timeout` | the bus timer period the front end must report in HELLO, in nanoseconds, 1 to 1,000,000,000 (section 5.2). It is a cheap cross-check: the program that configured the front end names the timer it gave it, and a front end that reports another is refused with HELLO status 2, naming `bus_timeout_ns` (section 5.2) |
| `-F` | no fast paths, as `cm2-nano -F` (`design-array.md` §7.6) |
| `-G picture` | when the run ends, write the framebuffer's picture to this file as a binary PPM; the file must not exist when serve starts, and serve creates it exclusively after the route has finished, before it reports `end`, and unlinks it if a write or the close fails, so no partial picture is left under the name; a machine without a framebuffer, by the configuration serve builds from (the snapshot's with `-r`), refuses the flag before it builds anything (`design-framebuffer.md` §7.6) |
| `-I` | the strict switch (design D7); refused with `-r`, whose snapshot names it (`design-snapshot.md` §6.2) |
| `-M resource=limit` | the budget's limit of one resource, named by its key (`host-memory`, `microcycles`, `trace-bytes`; `design-snapshot.md` §7.2), in decimal; may repeat; a resource that no `-M` names has no limit (design §2.4) |
| `-O snapshot` | the file into which a `pause` writes the machine's snapshot, which must not exist then (section 5.9; `design-snapshot.md` §6.3); without `-O`, a `pause` is a request the channel does not allow |
| `-P fd` | write the front panel's frames to this inherited descriptor, decimal and 5 or above, an open stream socket whose other end a front-panel viewer reads; the machine writes HELLO to it as soon as it has its configuration, parsed from `-c` or `-s` or, with `-r`, read from the snapshot's identity row, before it builds or restores the machine, and never reads it or waits on it while the route runs (`design-panel.md` §§5.4, 7.3, 7.4; `design-snapshot.md` §6.2) |
| `-R` | pace modeled time to host time (`design-panel.md` §6.6) |
| `-U interval` | report the front end's clock each time it passes a multiple of this many seconds of virtual time, 1 to 86,400 (section 5.9); without `-U`, no time reports |
| `-c config` | the cm2 configuration file (design §9.4) |
| `-s key=value` | one setting of the cm2 configuration: a key of its table and the value its file's line would give; may repeat, once per key (section 5.7) |
| `-n fastpath` | disable one fast path by name, as `cm2-nano -n`; may repeat |
| `-o recording` | write the recording to this file, which must not exist when serve starts, or it refuses before `ready`, nor when the session begins (section 5.5). serve writes the recording under a name of its own beside it, the path and six random characters, which it creates exclusively, and gives it this name with `linkat(2)`, which takes no name that is taken, when the session begins; so a session that never begins, whose file holds no stream, leaves nothing at this path, and serve only ever removes the name it made. A file that another program puts at the path before the session begins stays as it is, and the recording keeps serve's name, which standard error gives; so does a file system without hard links. A serve that is killed leaves its own name behind (section 5.5) |
| `-r snapshot` | restore the machine from this machine snapshot of the full-system route, with the configuration the snapshot carries, and go on from the restored stream at a HELLO that sets RESUME (section 6.5; `design-snapshot.md` §§6.2, 6.5) |
| `-y symbols` | the symbol file from which the front panel's page names routines and macroinstructions; only with `-P` (`design-panel.md` §7.4) |

*Exit status:* 0 when the run ended with EXIT, and 1 otherwise, also
when the machine could not start, which standard error explains.

`replay` reads the recording only from a regular file: it opens the path
without waiting, so a FIFO or a link to one is refused at once rather
than holding it inside the open, and refuses anything else that is not a
regular file before it reads a byte. It checks the recording's header
(format version, the configuration it carries, cost-model version and
initial FEBI EEPROM digest; a mismatch is refused before the first
access, naming both values), builds the machine from the header's
configuration with the empty-log EEPROM input and the header's cost
model and run parameters, the budget limits and the strict switch, and
from nothing given on its command line (section 5.3), starts the stream
from the header's `fe_stream_t`, feeds every record through the funnel,
pause requests included, and compares every reply field. A recording
whose header names a starting snapshot replays from that snapshot, a
machine snapshot given as the second operand, of the route the header
names: its digest and its stream must equal the header's, and the
machine is restored from it in place of a begun stream
(`design-snapshot.md` §6.7); a recording that names none takes no
snapshot. Exits 0 when every reply matched and the END record was
reproduced; otherwise prints the first divergence (record number, field,
recorded and replayed values) or the truncation, and exits 1. `-v`
prints each record as it is replayed, and the digest of the starting
snapshot the header names. `-G`, `-P`, `-R` and `-y` mean what they
mean for `serve`, `-G` checked against the recording's configuration
(no recording holds a symbol file, since names change no reply), and
so do `-F` and `-n`, the one setting `replay` takes that
the header does not hold, except that `fe-posting` changes nothing in
replay, where the recorded stream says whether it posts. They can make
replay refuse a recording, a tight host-memory limit under `-F`, but
never diverge from it, so a replay with fewer fast paths is a direct
differential check (section 5.3). Like `serve`, `replay` catches no
signal: SIGTERM ends it by
the default action, a pacing wait included (section 6.5;
`design-panel.md` §§6.5, 6.6).

`config` parses the configuration and prints, on standard output, what a
program that runs a front end needs to know of the machine, in ASCII
lines:

```text
cm2-config 2
config-sha256 HASH
key NAME VALUE                  (one per key, in the key table's order)
felink-window BASE SIZE AMMASK
quantum-ns QUANTUM
```

HASH is the configuration hash, 64 lowercase hexadecimal digits; the
`key` lines are the configuration's canonical text (`design-snapshot.md`
§5.7), each line led by `key` and a space. BASE and SIZE are the felink
window of the configured units in decimal, BASE being `febi-vme-base`
and SIZE 65,536 × `febi-units`; AMMASK is the mask of accepted address
modifiers, `0x` and 16 lowercase hexadecimal digits; QUANTUM is the
quantum in nanoseconds of the newest cost-model version, the one `serve`
builds a fresh machine with (`design-timing.md` §6.11). Nothing in the
output names an instruction time, which is the front-end machine's
(section 5.7). It exits 0, or 1 with the parser's diagnostic.

**Where each command lives.**

| Command | Program | Language |
|---|---|---|
| `cm2-launcher run`, `cm2-launcher restore`, `cm2-launcher session-import`, `cm2-launcher image-seal` | the launcher | Ruby |
| `cm2-launcher replay` | the launcher, which runs `cm2-emu replay` | Ruby, then C |
| `cm2-emu boot`, `serve`, `replay`, `config` | the emulator | C17 |

The per-user key is created by `cm2-launcher image-seal`, by `cm2-launcher
run -O` or by `cm2-mkimage`'s first step, all through the launcher's
library, and never by a restore. That library also generates the guest
files, so neither the key nor the guest files have a command of their own.

### 7.2 The contract API

The funnel is an opaque `fe_funnel_t`. The machine core creates one over
the machine's front-end port, which joins the FEBI model's accessors, the
timing services' advance and reach, the budget's trace allowance and the
FEBI's end-of-run record of the disconnected image's selection
(`design-febi.md` §7.1, §16.1; section 6.5, *Ending a run*); the port's
header is private to the funnel and the machine code (invariant I4).
Every port operation whose result can rest on an inference, the
interrupt levels among them, can end in a modeled stop, which it hands
the funnel with its code and explanation (design D26). The interrupt
levels have no stamp of their own, so the funnel gives the port's
interrupt-level operation the stamp of the cycle whose reply collects
them: an access's or a yield's stamp, or `start_ns` for the initial
reply of `fe_begin()`. The port's stop holds the stop's status, its
diagnostic and its code, and no stamp: when the operation stops, the
funnel ends the run at the stamp it passed.

```c
/* In the port's header: a modeled stop, as the machine reports it. */
typedef struct fe_stop {
	cm2_error_t	error;		/* the stop's status and diagnostic */
	uint32_t	code;		/* the machine's stop code */
} fe_stop_t;

/*
 * The levels the units request at the machine's current time, for the
 * reply of the cycle at stamp_ns. False, with *stop filled, when strict
 * mode refuses an inference a request rests on (design-febi.md 9.1);
 * the funnel then ends the run at stamp_ns.
 */
bool	(*irq_levels)(void *machine, uint64_t stamp_ns, uint8_t *levels,
	    fe_stop_t *stop);

/*
 * The writes to the posting windows the machine is sure to accept from
 * its current time until the front end's next synchronous access, into
 * *credit (design-febi.md 6.5). False, with *stop filled, only for an
 * internal error; the funnel then ends the run with it.
 */
bool	(*credit)(void *machine, uint32_t *credit, fe_stop_t *stop);
```

The credit models no stop, but computing it can fail: the sequencer's
internal error, a push outcome it cannot have, fails the FEBI's
preparation (`design-febi.md` §6.5). The operation reports that failure
through its stop, and the funnel ends the run with the failure at the
stamp of the reply that collects the credit, as for the interrupt
levels. Reading a failure as zero credit would turn a machine bug into a
slower run that looks correct.

Routes, replay and the native API see only the calls below. Every time is
a nanosecond count of at most 2^63 - 1 (section 5.2).

```c
/*
 * Start the stream: the initial last completion and last reply, and the
 * rules the funnel checks.  Called once, before the first access.  The
 * stream starts at power-up, so the recording's header, if one was
 * started, names no starting snapshot.  Fills
 * *initial with the state at start_ns (FE_OK, the interrupt levels and
 * the credit), or a DISCONNECT if the run ended at once.  Fails, changing
 * nothing, if the stream has begun, its start breaks the time bound,
 * its quantum or bus timeout is above 2^63 - 1, its route is none of
 * fe_route_t's, or a restore has filled f (fe_begin_restored() begins
 * that stream).
 */
cm2_status_t	fe_begin(fe_funnel_t *f, const fe_stream_t *s,
		    fe_reply_t *initial, cm2_error_t *error);

/*
 * Perform one access at its stamp and fill *r.  Returns CM2_OK while the
 * run goes on.  If the run has ended, in this call or before it, returns
 * the error interface's code for the end and fills *r with a DISCONNECT
 * reply at the stamp; nothing is performed or recorded.  The caller owns
 * f, a and r.
 */
cm2_status_t	fe_access(fe_funnel_t *f, const fe_access_t *a,
		    fe_reply_t *r);

/*
 * Deliver a yield at stamp_ns.  pausable says the front end can stop at
 * this delivery point, and pause asks it to; both are recorded, and
 * r->pause is set when both hold.  Returns as fe_access() does.
 */
cm2_status_t	fe_yield(fe_funnel_t *f, uint64_t stamp_ns, bool pausable,
		    bool pause, fe_reply_t *r);

/*
 * End the run for a reason found outside the funnel, at time_ns.  Writes
 * END if the run has not ended, and does nothing otherwise.  The reason
 * is never STOP, and time_ns passes fe_end_time_valid().
 */
void	fe_end(fe_funnel_t *f, fe_end_t why, uint64_t time_ns);

/*
 * Whether a run that goes on may end for why at time_ns: the time each
 * end found outside the funnel has (section 5.3), which replay checks
 * an END against before it applies it.
 */
bool	fe_end_time_valid(const fe_funnel_t *f, fe_end_t why,
	    uint64_t time_ns);

/*
 * The parameters of a run, beside the configuration and the cost model,
 * that can change what it does (section 5.3): the budget limits, which
 * can stop it, and the strict switch, which turns an inference the
 * record lacks into a stop.  The fast paths are not among them: each is
 * equal to the path it replaces.  A recording carries them and a replay
 * builds its machine with the recorded ones alone.
 */
typedef struct fe_run_params {
	cm2_budget_limits_t	limits;	/* -M; CM2_BUDGET_UNLIMITED: none */
	bool			strict;	/* -I */
} fe_run_params_t;

/*
 * What a recording's header names besides the stream and the starting
 * snapshot (section 5.3): the machine, and the felink session that drove
 * it.  It names nothing of the front end's own: no image, guest
 * configuration or clock base.  config_text is the configuration's
 * canonical text (cm2_config_format()), 1 to 1,023 bytes NUL-padded to
 * the header's field, and config_sha256 its hash; the header is refused
 * unless the text parses, renders back to the same bytes and hashes to
 * config_sha256 (section 5.3).  run is the run's parameters, which
 * replay builds its machine with.
 */
typedef struct fe_record_ident {
	uint8_t		config_sha256[32];	/* cm2_config_hash() */
	uint8_t		febi_eeprom_sha256[32];	/* initial EEPROM contents */
	uint32_t	cost_model_version;
	uint16_t	felink_major;		/* zero: no felink session */
	uint16_t	felink_minor;
	uint8_t		version[FE_VERSION_BYTES]; /* HELLO's; NUL-padded */
	fe_run_params_t	run;
	char		config_text[CM2_CONFIG_TEXT_MAX]; /* NUL-padded */
} fe_record_ident_t;

/*
 * A recording's whole header: the caller's identification, the stream,
 * and the digest of the snapshot the stream starts from.  The funnel
 * writes the last two from how the stream begins, never from the caller:
 * zero from fe_begin(), whose stream starts at power-up, and the restored
 * snapshot's digest from fe_begin_restored().  A header read from a file
 * may hold any digest.
 */
typedef struct fe_record_header {
	fe_record_ident_t	ident;
	fe_stream_t		stream;
	uint8_t			start_snapshot[32];	/* zero: power-up */
} fe_record_header_t;

/*
 * Record every access and reply to fd under the identification id;
 * fe_begin() or fe_begin_restored() writes the header with its stream,
 * the route included, and the starting snapshot digest, which the funnel
 * takes from how the stream begins and never from id.
 * Takes ownership of fd, and writes END and closes it when the run ends
 * or the funnel is freed; END follows only a header, so a run that ends
 * before its stream begins leaves the recording empty.  Called before
 * fe_begin() or fe_begin_restored().
 */
cm2_status_t	fe_record_start(fe_funnel_t *f, int fd,
		    const fe_record_ident_t *id, cm2_error_t *error);

/*
 * Replay the recording open on fd into f, whose machine must be freshly
 * built from the recording's configuration, cost model and run
 * parameters, or restored, not begun, from the snapshot the header
 * names.  opts names the configuration hash, cost model, initial FEBI
 * EEPROM digest and run parameters the recording must have been made
 * with, which replay
 * checks before the first access, whether to replay posted writes
 * synchronously (section 5.3). The funnel is the starting point: one a
 * finished restore filled replays from the snapshot whose digest the
 * restore computed, refusing a header that names another digest or
 * whose stream differs from the restored one, and begins with
 * fe_begin_restored() in place of fe_begin(); any other replays from
 * power-up and refuses a header that names a snapshot
 * (design-snapshot.md section 6.7).
 * obs, which may be null, is called around each record whose reply has
 * been computed and once at the end (design-panel.md section 7.2).
 * Returns CM2_OK if every reply matched and the end was reproduced;
 * otherwise fills *d with the first divergence, the truncation point or
 * what is wrong with the recording.
 */
cm2_status_t	fe_replay(fe_funnel_t *f, int fd,
		    const fe_replay_options_t *opts, const fe_observer_t *obs,
		    fe_divergence_t *d);
```

A snapshot saves and restores the funnel's state through the functions
`design-snapshot.md` §7.2 gives: `fe_check_rest()`, which checks that
the stream is at rest on the route the snapshot names, `fe_save()`,
the generated form's bound and layout, `fe_state_digest()`,
`fe_restore_state()`, which parses and checks a saved form into a funnel
whose stream has not begun and gives the stream the route of the
snapshot's header, `fe_restore_finish()`, through which the restore
gives the funnel the digest it computed once the whole snapshot has read
back, and `fe_begin_restored()`, which begins that stream, naming that
digest in a recording's header, without advancing the machine,
collecting a reply or charging the trace allowance. The funnel's state
is a private owner of
`src/frontend/funnel.schema` (`design-snapshot.md` §5.4). The native
API's snapshots, `cm2_machine_save()` and `cm2_machine_restore()`, save
and restore the native stream this way (`design-snapshot.md` §7.1).

`fe_access()` validates its argument again (kind, width, unit, offset
and its alignment to the width, level), so a buggy route ends the run
with a diagnostic instead of
reaching the FEBI with a bad index. The native API's register calls
(design §9.3), `cm2_machine_read()`, `cm2_machine_write()` and
`cm2_machine_issue()`, each take a `unit` argument and wrap `fe_access()`
in one stream for every unit, with no quantum, no bus timer and posting
off (section 5.1), each stamp set to the machine's current time; a unit
at or above
`febi-units` is refused with `CM2_ERR_INVALID` before any access
(`design-sequencer.md` §7.3). Its runs and steps deliver yields through
`fe_yield()` on that stream, at or after the last reply. The session,
replay and tests that begin a stream of their own, such as the posting
pair of `design-sequencer.md` §11.4, build the machine with
`machine_create_unbegun()`, which hands them its funnel before any
stream has begun (`design-sequencer.md` §7.3).

### 7.3 Tools

```text
cm2-fetch [-bL] mediadir
cm2-mkimage [-q qemudir] -c config -m mediadir -o imagedir
cm2-guest [-k] [-o resultdir] [-q qemudir] -c config -g imagedir scenario
cm2-xchg pack [-B size] -o disk file ...
cm2-xchg unpack disk outdir
```

`cm2-fetch` downloads the media into a media directory (section 6.9):
`-L` lists what it would fetch and fetches nothing, and `-b` takes the
required media alone; it exits 1 when a required medium is still
missing at the end.
`cm2-mkimage` builds an image (section 6.9): `-m` names the media
directory, which holds the SunOS CD image and the CMSS archives under
any names, each known by its pinned size and SHA-256; from the runtime's
archive it also copies the runtime's symbol file into the image
directory (section 5.4). `cm2-guest` runs one scenario (section 6.11);
`-k` keeps the run directory of a passing run, and `-o` names where
results and logs go. `cm2-xchg pack` writes an exchange disk holding the
named files (`-B` sets its size in MiB, as `cm2-launcher run -B` sets a
blank disk's; by default the smallest that fits), and `unpack` extracts
one with the strict reader (section 10.2). They exit 0 on success and 1
on failure. A letter means the same in every front-end command,
`cm2-launcher` and `cm2-emu` included, and keeps its project-wide
meaning (`docs/style.md`): `-B` a size in MiB, `-c` the configuration
(the launcher configuration for `cm2-launcher` and these tools, a cm2
configuration for `cm2-emu` and the native tools), `-F` no fast paths,
`-G` the framebuffer's picture to write, `-g` the image, `-I` the strict
switch, `-M` a budget limit, `-m` a media directory, `-n` one fast path
off, `-O` a snapshot to write, `-o` the output, `-P` the front panel (a
port for the launcher, an inherited descriptor for `cm2-emu`), `-R`
pacing, `-q` the cm2-qemu installation, `-r` a snapshot to restore from,
`-y` the symbol file whose names the front panel shows
(`design-panel.md` §7.4), and, in `cm2-fetch`, `-b` the base media alone
and `-L` a listing without fetching. `-E` and `-U` are `cm2-emu serve`'s
own, `-1` is `cm2-launcher run`'s, `-N`, the guest network, is
`cm2-launcher run`'s and `cm2-launcher restore`'s, and no other tool
gives them a meaning. One letter has two meanings. `-s` is one setting
of the cm2 configuration in `cm2-emu` (section 5.7), and a symbol file
in the native tools `cm2-dis` and `cm2-bench`; no command takes both
(decision M16, section 17.2). A symbol file therefore has two letters,
`-y` in `cm2-launcher` and `cm2-emu`, whose `-s` is a setting, and `-s`
in the native tools. The tools are Ruby scripts using only the standard
library, and they load code only from `tools/frontend/lib/`, never from
a data directory. `cm2-fetch` runs `curl`. `cm2-mkimage` and `cm2-guest`
run `cm2-launcher` and `qemu-img` and use the launcher's library,
through which the builder generates the guest files (section 6.9);
`cm2-mkimage` also runs `cm2-xchg`, the host's `unzip`, `tar` and `gzip`
on the pinned archives, `cm2-emu config`, and `git` for its own
revision, and `cm2-launcher image-seal` creates the key.

### 7.4 QEMU devices and the argument vector

**Devices.**

| Device | Parent | Properties |
|---|---|---|
| `sun4m-vme` | system bus; created by the SS-600MP machine; QOM path `/machine/vme` | none; it creates its bus with the 600MP's timer period, 204,800 ns [VMEIG p. 8] |
| `vme-bus` | `sun4m-vme`; named `vme.0` | none |
| `vme-testdev` | `vme-bus` | `slot`, `base`, `size`, `am-mask`, `delay-ns`, `berr-addr`, `irq-level`, `vector`; read-only, for tests: `accesses` (the cycles it has answered), `advances` and `last-advance-ns` (how often the bus called its `advance`, and with what time last), `last-advance-seq` and `last-reset-seq` (the positions of its latest `advance` and `bus_reset` calls in one sequence that every test slave shares) |
| `vme-remote` | `vme-bus`; cm2-qemu commit 7, an upstream candidate (section 15) | `slot`, `chardev`, `base`, `size`, `am-mask`, `quantum-ns`; for test `remote-pause-stop` alone, `x-hold-pause-stop`, settable while QEMU runs (section 6.4) |

The bus timer is a property of the machine, not an option: QEMU's tests
create a bus with another period through the C interface when they need
one. The bus has no hot-plug handler, so no device joins or leaves it
after the machine starts. QEMU's trace events cover each layer
(`vme_bus_access`, `vme_bus_iack`, `sun4m_vme_hold`,
`sun4m_vme_async_error`, `sun4m_vme_refused` with the access's
attributes, `vme_remote_send`, `vme_remote_reply`, `vme_remote_detach`),
and unclaimed or refused cycles are logged under `-d guest_errors`.

**The cm2-qemu installation** is a directory holding
`bin/qemu-system-sparc`, `bin/qemu-img`, `share/cm2-qemu/openbios-sparc32`,
`share/cm2-qemu/REVISION` (the cm2-qemu commit) and
`share/cm2-qemu/vme-remote.rst`, the text of the protocol that the
installation speaks, for a reader, the fork's
`docs/interop/vme-remote.rst` (section 5.2). The fork's build script,
`cm2/build.sh BUILDDIR PREFIX` on branch `master` of the cm2-qemu
repository, builds `qemu-img` from the same tree as `qemu-system-sparc`,
installs that layout with either firmware configuration (section 6.13),
and the tests that cover both run against one installation of each. The
build configures QEMU with `--enable-slirp`, so that a host without
libslirp fails the build instead of making a QEMU without the guest
network (section 6.14), and with `--with-pkgversion="cm2-qemu REVISION"`,
REVISION being the tree's commit hash as `git describe --always --dirty`
gives it, or `unknown` outside a git checkout, so QEMU's full version
reads `VERSION (cm2-qemu REVISION)`, VERSION being the QEMU version of the
fork's base, in `-version`'s output and in HELLO's version string,
`QEMU VERSION (cm2-qemu REVISION)` (section 6.4, *Version string*). No cm2
name enters the device's code.

**The argument vector** is built by one function from two lists of parts.
A part is literal text, a number, an input file (hashed), or a run-local
path. The *machine list* describes the front end and is its identity:

```text
QEMU-BINARY
-machine SS-600MP -cpu TI-SuperSparc-II -accel tcg,thread=single
-nodefaults -no-user-config
-m MEMORY -smp 1
-bios FIRMWARE
-display none
-icount shift=N,sleep=off,align=off
-prom-env use-nvramrc?=true          (when the firmware lacks the node)
-prom-env nvramrc=SCRIPT             (the same; section 6.13)
-blockdev driver=file,node-name=base-file,filename=IMAGE,read-only=on
-blockdev driver=qcow2,node-name=base,file=base-file,read-only=on
-chardev socket,id=felink,fd=3
-device vme-remote,bus=vme.0,slot=2,chardev=felink,base=B,size=S,am-mask=M,quantum-ns=Q
```

MEMORY is the launcher configuration's `frontend.memory-mib`, 64, and
QEMU's name for the machine, its CPU and its instruction time come from
the entry for its `frontend.machine` in the launcher's table of machines
(section 5.7). QEMU takes the CPU model as the text of `-cpu` before
its first comma and the features after it (QEMU
`hw/core/cpu-common.c:204-229`, `parse_cpu_option`), and an entry's CPU
name holds letters, digits and hyphens only, which a launcher test
holds, so the name renders as written and names no feature. The last
two lines open a socket character device on descriptor 3, QEMU's end of
the felink pair, and give it to vme-remote; the character device checks
that the descriptor is a socket (QEMU `util/qemu-sockets.c:1213`), and
research survey §10 records QEMU using an inherited socket pair this way.
In the last line B, S and M are the felink window's base, size and
accepted address modifiers and Q is the quantum in nanoseconds, as
`cm2-emu config` prints them (section 7.1), and N in the `-icount` line is
the base-2 logarithm of the machine entry's instruction time, which the
launcher's table test holds to 2^N with N from 0 to 10, QEMU's range for
the shift (QEMU `accel/tcg/icount-common.c:49, 440`). So QEMU runs with
exactly the window and the quantum the machine checks HELLO against, and
at the rate of its machine entry, which HELLO reports and the
recording's header holds (sections 5.3, 6.6). `sleep=off` is not
optional: under TCG, vme-remote's realize refuses a machine without
instruction counting, and one that counts instructions with `sleep=on`,
QEMU's default (section 6.4).

The *run list* holds what varies from run to run:

```text
-rtc base=YYYY-MM-DDTHH:MM:SS,clock=vm
-prom-env auto-boot?=true             (false with -f)
-prom-env boot-device=sd(0,3,0)
-prom-env boot-command=boot sd(0,3,0) -s    (with -1)
-blockdev driver=file,node-name=sys-file,filename=DISK
-blockdev driver=qcow2,node-name=sys,file=sys-file,backing=base
-device scsi-hd,bus=scsi.0,scsi-id=3,drive=sys
-blockdev ... -device scsi-hd,bus=scsi.0,scsi-id=1,drive=xchg   (with -x, raw)
-blockdev ... -device scsi-cd,bus=scsi.0,scsi-id=6,drive=cd,physical_block_size=512
    (with -C; raw, read-only; SunOS 4.1.4 reads a CD in 512-byte blocks)
-nic user,model=lance,net=10.0.2.0/24,host=10.0.2.2,ipv6=off
    (with -N; section 6.14)
-chardev socket,id=con0,path=RUN/console.sock,server=on,wait=on
-serial chardev:con0
-chardev socket,id=mon0,path=RUN/monitor.sock,server=on,wait=off
-monitor chardev:mon0
    (with -i instead: -chardev stdio,id=con0,mux=on,signal=off
     -serial chardev:con0 -monitor chardev:con0)
-pidfile RUN/qemu.pid
-D RUN/qemu.log -d guest_errors       (with -l)
-chardev socket,id=ctl0,fd=5 -qmp chardev:ctl0
    (with -O, and for cm2-launcher restore; design-snapshot.md §6.8)
-S -incoming defer                    (for cm2-launcher restore)
```

Every file QEMU opens is named here but the vmstate, which QMP names
while a paired snapshot is taken or restored (`design-snapshot.md`
§6.8). The image is opened through the explicit `base` node, and an
overlay, which stores no backing path (section 6.8), reaches the image
only through that node. Neither the `base` node nor a blank session
disk, which has no `base` node, names a backing: `backing=null` would
name a node called `null` in this syntax (research survey §43), and the
image header check, run at every launch on the image and on a session's
disk, keeps a backing file out of their headers (section 5.4).
QEMU accepts this form and names the on-board SCSI bus `scsi.0` (research
survey §12). The vector configures no I/O thread, no QED image and no I/O
throttling, the block-layer features whose timers would change
guest-visible state from QEMU's main loop or without the BQL (invariant
I12). With `wait=on` QEMU waits for the console's client before it
creates the machine and its monitors, and so before it starts the VM
(QEMU `system/vl.c:3794, 3835`; `chardev/char-socket.c:1234-1235`), so
no console output is lost; a run without `-i` therefore
needs a client, normally `cm2-guest`, and the launcher prints the
socket's path (section 6.8). Paths are escaped by the renderer of
section 6.8. The monitor is named with `-monitor chardev:ID`, which QEMU
turns into a readline (HMP) monitor on that character device (QEMU
`system/vl.c`, `monitor_parse`); QEMU 11.1 deprecates the generic `-mon`
option and keeps `-monitor` (QEMU `docs/about/deprecated.rst`).

The *identity form* is the machine list with QEMU-BINARY, FIRMWARE and
IMAGE replaced by `@sha256:` and the file's hash, rendered from the same
parts as the launch form. The identity hash is the SHA-256 of the identity
form's elements, each followed by a NUL byte. The NVRAM script is literal
text in the machine list, so the identity covers it, and so are the
character device that carries felink and the device that uses it, so a
change of transport changes the identity. So are the CPU and the
`-icount` shift: a run on another CPU or at another rate has another
identity, and a paired snapshot restores only on the CPU and at the rate
it was taken (`design-snapshot.md` §6.4). The run list is not
part of the identity; its clock base and whether it attaches the guest
network are recorded in the result file (section 5.5). The network's
part belongs to the run list because it gives a peer to an interface
the machine always has, and changes no device the guest sees
(section 6.14, invariant I16).

### 7.5 The firmware's `vme` node

The NVRAM script's node (section 6.13), under `/iommu`, has two
properties:

| Property | Value |
|---|---|
| `name` | `vme` |
| `reg` | ⟨0xf 0xdf010000 0x10⟩ ⟨0xf 0xd0000000 0x10⟩: the control, fault address and fault status registers, then the interrupt-vector registers, in the order NetBSD reads them [NETBSD-VME `vmeattach_iommu`]. *Inference:* the sizes, which differ from the real PROM's below; SunOS 4.1.4 was measured with these. |

The patched firmware's node, created under `/iommu` when fw_cfg announces
the interface, has the real 600MP PROM's properties [VMEIG pp. 32-33]:

| Property | Value |
|---|---|
| `name` | `vme` |
| `reg` | ⟨0xf 0xdf010000 0xc⟩ ⟨0xf 0xd0000000 0xe⟩ |
| `ranges` | 12 entries, below |
| `#address-cells` | 2 (*inference:* the child addresses in `ranges` have two cells) |
| `#size-cells` | 1 (*inference:* one size cell in `ranges`) |
| `iocache?` | present, as on the real PROM; nothing in the model uses the I/O cache, and no VME master exists that would need it |

The real PROM's second `reg` size, 0xe, ends one byte before level 7's
vector register at offset 0xF (section 6.2). The firmware reproduces the
documented value. It bounds nothing the guest does: the SPARC reference
MMU maps nothing smaller than a 4 KB page [S4MARCH §7.1], so a mapping of
those registers covers offset 0xF as well.

`ranges` maps a child address (address modifier, with 0x40 added for
32-bit data, and an offset of 0) to a parent address (space, physical
address) and a size:

| Child | Parent | Size | | Child | Parent | Size |
|---|---|---|---|---|---|---|
| 0x09 | 0xa 0x00000000 | 0xff000000 | | 0x49 | 0xb 0x00000000 | 0xff000000 |
| 0x0d | 0xc 0x00000000 | 0xff000000 | | 0x4d | 0xd 0x00000000 | 0xff000000 |
| 0x29 | 0xa 0xffff0000 | 0x10000 | | 0x69 | 0xb 0xffff0000 | 0x10000 |
| 0x2d | 0xc 0xffff0000 | 0x10000 | | 0x6d | 0xd 0xffff0000 | 0x10000 |
| 0x39 | 0xa 0xff000000 | 0xff0000 | | 0x79 | 0xb 0xff000000 | 0xff0000 |
| 0x3d | 0xc 0xff000000 | 0xff0000 | | 0x7d | 0xd 0xff000000 | 0xff0000 |

The table agrees with the decode of section 6.2: A24 space stops at
0xFFFF0000, where A16 space begins.

### 7.6 Other subsystems

| Subsystem | What the front end uses or provides |
|---|---|
| febi (`design-febi.md`, `design-partitions.md` §6.13) | register accessors with a deadline and completion times, and what a cycle aborted at its deadline leaves; IACK resolution among units in ascending unit number (`febi-unit-chain`); each unit's interrupt request (level from its CSR, latched conditions and enables); the posting windows and the credit, the least of the units' credits; a bus reset that reaches every unit in one commit; the disconnected image and the end-of-run record of its selection; the initial EEPROM digest; the VME placement keys |
| core (design §3, §11.2; `design-sequencer.md` §6.12, §7.3) | advancing the machine to a time under the access cut, the event queue and its delivery rule, the budget and its microcycle limit, modeled stops, the warning log |
| timing (`design-timing.md`) | the quantum and the reach of the machine's cost-model version, nanosecond conversion, the cost-model version |
| snap, in `cm2-emu` (`design-snapshot.md`) | the machine snapshot of the full-system route, which a `pause` writes and `-r` reads; `fe_save()`, `fe_restore_state()` and `fe_begin_restored()`, going on from a restored stream at a resuming HELLO (section 6.5) and replaying from a snapshot (section 5.3) |
| paired snapshots, in the launcher (`design-snapshot.md`) | when to send `pause`; pairing the machine's snapshot with QEMU's only when QEMU has sent the machine nothing since the PAUSE reply and has not resumed its guest before the launcher has read QEMU's half, and discarding the pair otherwise (section 6.4); the paired file; the QMP client and the migration to and from a file; raising the session clock on restore (section 6.7, rule 7); where the per-user key lives and how it is created, the key that also tags image manifests under a label of their own (section 5.4) |
| trace (design §9.3) | the funnel is a trace point: every access and reply can go to a trace sink without a recording |
| load (design §9.4) | the configuration, from a file or from `-s` flags, which `cm2-emu config` prints for the launcher; its canonical text, which recordings and machine snapshots carry and which the same parser reads back (sections 5.3, 5.7, 7.1) |
| platform (design §2.1) | in `cm2-emu`: SIGPIPE suppression on the felink, control and panel sockets, and the check that an inherited descriptor is a stream socket (section 13); `cm2-emu` spawns nothing and listens on no port |

### 7.7 Installation

`make install` copies cm2 into a prefix, `PREFIX`, an absolute path,
by default `/usr/local`, and writes every file under `DESTDIR`
prepended to its path, as a package build stages it. `PREFIX` and
`DESTDIR` each hold only letters, digits, `.`, `_`, `+`, `-` and `/`,
which the recipes' shell reads as themselves, and no `..` component, so
the staged path stays under `DESTDIR`. It installs the default build,
under umask 022 whatever the installer's, so programs are 0755, other
files 0644 and directories 0755. The layout:

| Path | What it holds |
|---|---|
| `PREFIX/bin` | the native tools the Makefile builds, `cm2-emu`, `cm2-assets`, `cm2-bench`, `cm2-dis` and `cm2-nano`, stripped of the debugging map that names the build's object files (`strip -S`); and relative symbolic links to the user commands in `PREFIX/libexec/cm2`: `cm2-launcher`, `cm2-mkimage`, `cm2-fetch` and `cm2-xchg` |
| `PREFIX/libexec/cm2` | the Ruby tools in the tree's own layout: `tools/frontend/` with the four commands, `lib/cm2fe/` and `guest/`; `tools/panel/` with `cm2-panel`, `lib/cm2panel/` and `web/`; `third_party/threejs/`; and `revision`, the tree's revision as `git describe --always --dirty` printed it at install when the source is a git checkout of its own, else `unknown` |
| `PREFIX/share/cm2/conf` | the shipped launcher configurations, one per machine (section 5.7) |
| `PREFIX/share/doc/cm2` | `README.md`, `LICENSE`, and the notices of the third-party code linked into the native tools: SoftFloat's `COPYING.txt` as `softfloat-COPYING.txt`, and the FreeBSD SHA-256 sources' header notices in `freebsd-sha2-NOTICE.txt` |

`make uninstall` removes the files the Makefile's own lists name, the
lists `make install` writes from, and then the directories of cm2's own
left empty. It reads nothing from the installed copy to decide what to
remove, so no file there can make it remove another, and it removes
what a failed install left. Both refuse to start when a directory of
cm2's own, `libexec/cm2` and those below it, `share/cm2`,
`share/cm2/conf` or `share/doc/cm2`, is a symbolic link, which would
take their writes and removals elsewhere; install replaces the files
it generates, the revision and the SHA-256 notice, rather than writing
through what is there. A file that an earlier install wrote and the
tree no longer has is not removed by either.

Tests, test programs, research tools and the sources are not installed.
Neither is cm2-qemu: it is built and installed from its own repository
by its `cm2/build.sh` (section 7.4), and a run names it with `-q` or
`CM2_QEMU`, as from the tree.

**Why the tree's layout.** Every Ruby tool finds the files it needs
through its own real path, never through an environment variable or a
recorded path: each command its `lib/`; `cm2-mkimage` the launcher,
`cm2-xchg`, `cm2-fetch` and `guest/setup.sh` beside it; the launcher the
front-panel viewer and three.js, from the tree's directory
(`design-panel.md` §7.4). Installing the same layout keeps those paths
as they are, so an installed copy runs the code the tests run, nothing
is rewritten at install, and no installed file names the build tree.
The links in `PREFIX/bin` resolve to the commands' real paths, which
the commands follow to find the rest.

**The tree and an installed copy.** The front end's library knows the
directory of the tree it is part of, four levels above `lib/cm2fe/`, as
a real path (`Cm2fe::Tree`). Only `make install` writes a `revision`
file there, so a directory holding one is an installed copy, of the
prefix two levels above it, whatever the directories are called; any
other is a source tree. Three things a user would otherwise have to name follow
from it, so an installed copy needs no environment variable:

- **`cm2-emu`.** A tool runs the `cm2-emu` that `CM2_EMU` names; else
  the first on `PATH`; else the one beside the tools,
  `PREFIX/bin/cm2-emu` in an installed copy and
  `build/default/bin/cm2-emu` in a source tree. Each is resolved to an
  absolute path without symbolic links and must be an executable file
  (section 6.8, step 1).
- **Configurations.** `-c` takes a path, as given, or a configuration's
  bare name: a word of lowercase letters, digits and hyphens, with no
  slash and no dot, such as `cm2-8k`, which names `NAME.conf` in
  `PREFIX/share/cm2/conf` in an installed copy and in
  `tools/frontend/conf/` in a source tree. The argument's characters
  alone decide, never what the current directory holds, so an image
  directory called `cm2-8k` cannot stand in for the configuration;
  `-c ./name` names a file without a dot in the current directory.
- **The revision.** `cm2-mkimage` records the revision of the tree it
  runs from in the image's `build-info`: in a source tree what `git
  describe` prints there, in an installed copy the `revision` file, so
  a git repository that happens to hold the prefix is never asked.

## 8. Compatibility and migration

### 8.1 Versions

The vme-remote protocol is versioned in HELLO (`vme-remote.rst`
*Versioning*). cm2 speaks major 1, minors 0 and 1, and refuses another
major with status 1, which the session's `ended not-begun` reports with
both versions; a cm2-qemu build and a cm2 build that disagree fail at
startup, before the guest runs. The minor version is the lower of the
two sides' minors, and each side uses only what that minor gives
meaning to: under minor 0 every write waits for its reply, and minor 1
adds posting. If `design-febi.md` finds that the FEBI masters the VME
bus, a further minor adds master cycles in a form that keeps the rule
that the server speaks only when asked: a reply flags pending master
work, and QEMU fetches and performs it before resuming the guest. A
free-running mode, for servers that model no time, would come the same
way, as a minor that defines a HELLO flag (`vme-remote.rst`
*Versioning*); cm2 has no use for one, and neither side implements one.
While neither a cm2 release nor a QEMU release has shipped the
protocol, a change to a frame's layout keeps version 1.1: the
specification, both sides and their tests change together. Once either
ships it, a change takes the next minor or major version.

Recordings, manifests, session files and result files carry a format
version in their first bytes or line; a reader refuses versions it does
not know, with a message that says to re-record, rebuild or recreate.
Every change to the layout of a recording's header or records takes the
next format version, before a release as after, and a build reads only
the format version it writes, so a recording made by another build is
refused by its version and never misread (section 5.3). Format version
3 holds the front end's instruction time at offset 60; a recording of
format version 2, such as those the research records cite, is refused
by its version, and the research record that cites it names the build
that replays it. Which other format versions a build also reads is a
promise only a release makes (decision D28, which also gives the
snapshots' rule, `design-snapshot.md` §8). A recording also
names its cost-model version, which replay builds its machine under and
refuses when this build does not contain it (design §11.3); it names the
initial FEBI EEPROM digest, which replay checks (section 5.3); it
carries the run parameters, budget limits and strict switch, which
replay applies (section 5.3); and it names the vme-remote protocol's
version that its session used. The rule of section 5.3 holds for every
format version: the header holds every parameter that changes behaviour,
and replay takes no flag that could.

The launcher and `cm2-emu` meet at two versioned interfaces: the
control channel, whose first line is `cm2-control 1` (section 5.9), and
the output of `cm2-emu config`, whose first line is `cm2-config 2`
(section 7.1). Each first line has a form no version changes, and the
launcher reads it before anything else of the interface, so a launcher
and a `cm2-emu` from builds that disagree on either fail before
QEMU starts, with a message naming the line read and the version
expected; neither promises to read another build's version (section
2.3). An interface's version changes with its lines: version 2 of
`cm2-config` is version 1 without the instruction time, which the
front-end machine's entry holds (section 5.7).

### 8.2 Existing disks and tools

The launcher boots no image it did not seal. An image without a manifest
written by `cm2-launcher image-seal` is refused with a message that names
`cm2-mkimage`, and a manifest tagged under another user's key is refused
with a message that names `cm2-launcher image-seal -a` (decision M7, section
17.2). Manifests and session files keep their formats, `cm2-image 1` and
`cm2-session 1`, and the key keeps its place and its labels
(`design-snapshot.md` §5.6), so a tag the launcher computes over a
manifest equals one any earlier sealing computed. A cm2 configuration
that holds a `frontend` key is refused by the parser, which knows no
such key (design §9.4), naming it; those values belong to the launcher
configuration's `frontend.` keys (section 5.7). A file that names its
front end with the keys `frontend`, `frontend-machine`,
`frontend-memory` and `frontend-hostname` is such a configuration; it
becomes a launcher configuration when each of its other lines gains the
prefix `machine.` and those lines give way to the four `frontend.`
lines, as the shipped files show. The FEBI tools in `research/qemu/`
speak their
own socket protocol, which only the socket-channel build of cm2-qemu
(commit a69cf87 of the archived patch-set repository, cm2-qemu-patches)
implements (research-methods §6); the devices of the cm2-qemu fork speak the vme-remote protocol only, and nothing in
the product uses the tools.

The guest network (section 6.14) touches four things that exist apart
from it:

- **Images.** The generator writes `hosts` and `netmasks` and installs
  `hostname` as `/etc/hostname.le0` too, so an image whose manifest
  holds the guest-configuration hash of a generator without them is
  refused as built for other guest files (section 9.1), and
  `cm2-mkimage` builds its successor.
- **Sessions made from such an image.** A session pins its image's hash
  (`image-sha256`, section 5.5), and its disk is an overlay that names
  no backing file, so it is refused with its image. Its guest moves to
  a session of its own:
  1. halt the guest cleanly, and let the session's launcher and QEMU
     exit, so that nothing writes its disk;
  2. copy the session's `disk.qcow2`, and name the session's original
     image, by its absolute path, as the copy's backing file:
     `qemu-img rebase -u -F qcow2 -b /ABS/IMAGEDIR/image.qcow2 COPY`;
  3. run `cm2-launcher session-import` on the copy, with the session file's
     `clock` as its clock;
  4. boot the imported session and type section 6.14's commands in the
     guest.

  The original session and its image stay untouched until the imported
  session boots, so the successor image is built in another directory.
- **Paired snapshots.** The machine list holds no `-nic` part, so the
  identity of every front end differs from one rendered with `-nic
  none`, and a paired snapshot whose header pins such an identity is
  refused (`design-snapshot.md` §6.4, step 4). A cm2-qemu installation
  built with libslirp is of another revision, and the identity names
  the QEMU binary's hash, so its identities differ for that reason
  too.
- **Result files.** The format line is `cm2-result 3`, for the
  `network` key (section 5.5); a reader that expects `cm2-result 2`
  refuses the file by its first line.

Files made by runs at 16 ns per guest instruction, the rate of the
research runs, meet the SS-600MP entry's 64 ns (decision M24) as
follows:

- **Recordings** are of format version 2, which holds no instruction
  time, and are refused by their version (section 8.1); the research
  records that cite them name the build that replays them. Their
  cost-model version, 1, keeps its meaning (`design-timing.md` §6.11).
- **Paired snapshots** taken with a vector of `-icount shift=4` and no
  `-cpu` pin an identity that no vector of the SS-600MP entry has, so
  `cm2-launcher restore` refuses them, naming both identity hashes
  (`design-snapshot.md` §6.4, step 4). Their machine halves, like every
  machine snapshot whose funnel row holds no instruction time, have
  another layout digest and are refused for their layout
  (`design-snapshot.md` §8).
- **Images and sessions** name no rate: their manifests, session files
  and disks serve a run at 64 ns as they are, and a session's clock
  lineage goes on (section 6.7).
- **Result files** name the run's identity, so a run at 64 ns reads as
  another front end than a run at 16 ns.

## 9. Failure handling, diagnostics and debuggability

### 9.1 Failures

| Failure | Detected by | State left | Cleanup | What the user sees |
|---|---|---|---|---|
| invalid launcher configuration: its syntax, a missing, repeated or unknown key, a `machine.` key that is not a name, a `frontend.` value that breaks its rule, such as a machine or a memory size the table of machines lacks or a host name outside the pattern | the launcher's reader (section 5.7) | nothing started | none | the file, the line and the rule; exit 1 |
| machine settings the machine refuses | the machine's parser, through `cm2-emu config` with the settings as `-s` flags | nothing started | none | the launcher configuration's path, then the machine's diagnostic, which names the key and the rule; exit 1 |
| a configuration key or value, or a host name, the guest configuration generator cannot map, or settings that lack or repeat a key (section 6.9) | the generator's table (section 6.9) | nothing started | none | the key and its value, both keys and values for a pair mapped together, or the host name, and that the generator has no translation for it |
| unknown firmware, image hash differing from its manifest, unknown builder input | hash check; for a builder archive, its size first | nothing started | none | the file and the expected and actual hash; for an archive of the wrong size, the expected size and the size read, or that the file is larger |
| a builder output whose directory, or one above it, another user owns or can write without the sticky bit (section 6.9) | the builder's check of the output's real path, before it makes anything | nothing started | none | the directory, and its mode or that another user owns it; exit 1 |
| a part of a builder input failing its recipe check: a CRC-32, the filled runtime file's hash, a header that does not checksum, or a listed member missing or with the wrong type, size or hash (section 6.9) | the check | `OUTPUT.failed.XXXXXX` | none | the input, the part, the check and the expected and actual values; exit 1. The archive's hash already pins these bytes, so such a failure means a fault in the builder or the recipe |
| manifest not tagged under this user's key (decision M7) | the tag check | nothing started | none | that the image comes from elsewhere, and `cm2-launcher image-seal -a` |
| per-user key missing at a launch, unreadable, or readable or writable by another user | the key check (section 5.4) | nothing started | none | the key's state and its path; for a missing key at a launch, that images must be sealed or adopted first |
| an input that is not a regular file, such as a FIFO, a device or a directory, or one above its size limit | the input funnel, on the open descriptor and before any byte is read (section 10.4) | nothing started, or for a file read later, the run ended as its step says | none | the path and the rule |
| image or session disk whose qcow2 header names another file, or that is not a version-3 image without incompatible features | the header check (section 5.4) | nothing started | none | the header field and the rule it breaks |
| image built for other guest files | guest-configuration hash (I7) | nothing started | none | both hashes and a suggestion to rebuild the image |
| `-O` with `-N` | the launcher's argument check | nothing started | none | that a run with the guest network takes no paired snapshot (section 6.14); exit 1 |
| session in use | the session's `flock` | nothing started | none | the session's path, and that a QEMU left by a dead launcher may still hold it |
| previous session run ended uncleanly | `state running` with no lock holder | session as left | none | a notice; the run proceeds with the clock as written (section 6.7) |
| socket path too long, run directory unusable | checks before spawning | nothing started | the launcher removes a directory it created | the path and the limit |
| `cm2-emu` fails to start: refused settings, a recording that exists, a panel descriptor that is not a stream socket, a `-r` snapshot it refuses or whose configuration the settings do not name | end of file before `ready`, in the launcher's loop | run directory with `machine.err`; a new session's temporary directory removed; for a restore, its copies and its session directory removed (`design-snapshot.md` §6.4) | kept | result `launch-failed`; the last lines of `machine.err`, escaped |
| `cm2-emu config` from another build | the first line of its output (section 7.1) | nothing started | none | the line read and the version expected; exit 1 |
| `cm2-emu serve` from another build | its first report (section 5.9) | the launcher closes the control channel, and the machine ends and is reaped; QEMU not started | run directory kept | result `launch-failed`; the line read and the version expected |
| the configuration changed between `cm2-emu config` and `serve` | `ready`'s configuration hash | the launcher sends `end`, and the machine ends and is reaped; QEMU not started | run directory kept | result `launch-failed`; both hashes |
| QEMU fails to start or exits before HELLO, such as when its descriptor 3 is not a socket, or when it has no CPU model of the machine entry's name and exits naming it (QEMU `hw/core/cpu-common.c:217-222`) | spawn error, after which the launcher sends `end`; or end of file before HELLO | run directory with `qemu.err` | kept | result `launch-failed`; the last lines of `qemu.err` |
| no console client for a run without `-i` | none: QEMU waits | QEMU waiting before the VM starts | the caller connects or interrupts the launcher | the console socket's path, printed at launch (section 6.8) |
| HELLO refused | the session | QEMU exits from realize; for a restore, QEMU's VM has started with felink closed, and the launcher sends it SIGTERM (`design-snapshot.md` §6.5) | run directory kept | result `launch-failed`; the mismatch, the major version or the field that differs, with both values, in the result's message |
| the front-panel viewer exits, reports a malformed URL line or reports nothing within 10 s of its spawn | the launcher's loop, which acts on a failed report once the control channel has given `ready` or its end (section 6.8, *The loop*; `design-panel.md` §6.9) | the viewer sent SIGKILL if it has not been reaped, and reaped; the machine sent `end` and reaped; QEMU not started | run directory with `panel.log` kept | result `launch-failed`; that the viewer exited or did not report its URL, and `panel.log` |
| the viewer exits during the run | the machine's next frame write fails; the launcher reaps the viewer | the machine writes no more frames and the run goes on (`design-panel.md` §6.4) | none | one line in `machine.err`; after every child has been reaped, `cm2-launcher: panel: viewer exited with status N; see panel.log`, or `killed by signal S` in place of the status; result `panel lost` |
| the viewer does not exit after the machine | the launcher's end wait (`design-panel.md` §6.9) | SIGTERM 2 s into the end wait, which begins when the machine has been reaped and the report accepted, whichever comes last; SIGKILL 2 s later | none | after every child has been reaped, `cm2-launcher: panel: viewer did not exit after the run; see panel.log`; result `panel killed` |
| modeled stop, exhausted budget, recording write error | the funnel | END STOP; DISCONNECT sent; QEMU serves the disconnected image and the guest runs on | the machine waits for BYE, the launcher for both | at once, from `ended`: the stop's diagnostic, and that the guest should be halted; result `stop`; exit 1 |
| contract breach: time order, a bound, posting | the funnel | END PROTOCOL_ERROR; DISCONNECT sent; as above | as above | at once, from `ended`: the frame's sequence number and the rule; result `protocol-error`; exit 1 |
| BYE's clock outside its bounds | the session | END PROTOCOL_ERROR if the run had not ended; the session's H left as written | the launcher waits for both | the clock and the bound; `clock-end unclean` |
| malformed frame | codec or session | END PROTOCOL_ERROR; the machine closes felink; QEMU detaches and serves the image | the launcher waits for QEMU | as above; the clock ends uncleanly |
| QEMU rejects a reply | DETACH | END DETACHED; QEMU serves the image | the machine waits for BYE, the launcher for both | at once, from `ended`: DETACH's reason; result `detached`; exit 1 |
| a snapshot loaded into the running QEMU, through the monitor's `loadvm` | vme-remote's reset hold phase, in the load's reset (section 6.4, *Snapshots and loads*) | QEMU closes felink without a frame and serves the image; END LOST; the guest goes on from the loaded state | the caller halts the guest; the launcher waits for QEMU | QEMU's message that the load ended the exchange; result `lost`; the clock ends uncleanly |
| vme-remote cannot stamp a frame: a stamp of 2^62 ns or later, or a cycle that would start before its last completion, which only a crafted or Xen device-state load brings about | the send function (section 6.4, *One send function*) | as in the row above | as above | QEMU's message naming the stamp; result `lost`; the clock ends uncleanly |
| `cm2-emu` dies | QEMU reads end of file, or fails to write, at its next frame, at most one quantum of virtual time later; the launcher reads end of file on the control channel without `end` | QEMU detached and serving the image; the guest runs; session `state running` | the caller halts the guest; the launcher waits for QEMU | the launcher's notice, at once; QEMU's one-line detach message; result `machine-lost`; the next session run notes the unclean end |
| the launcher dies | the machine reads end of file on the control channel | END INTERRUPTED; the machine serves DISCONNECT until BYE; QEMU runs on, holding the session's lock; no result file | the user ends QEMU through its monitor socket or a signal; the machine then exits | nothing at once; the next session run notes the unclean end, and is refused while that QEMU lives |
| QEMU killed or crashed | end of file without BYE; the launcher's wait | END LOST | run directory kept | result `lost` with the signal; the clock ends uncleanly |
| `cm2-emu` stops answering | the caller's timeout | QEMU waits inside the frame with the BQL held, so the guest, the console and the monitor wait, and `quit` and SIGTERM take effect only after a reply (section 6.4) | a second signal to the launcher, which sends SIGKILL to QEMU and to `cm2-emu`; the harness sends it after its grace period (section 6.11) | the console and the monitor stop answering; the harness reports the timeout and keeps the run's logs; result `interrupted` |
| a malformed control request, or one the channel does not allow then | the machine's parser (section 5.9) | handled as `end` | as for `end` | the request's first 64 bytes, escaped, in `machine.err`; result `interrupted`, or `launch-failed` before the stream began |
| a malformed report, or one out of its place | the launcher's parser (section 5.9) | the machine killed; QEMU sent SIGTERM and detached | the launcher reaps both | the report, escaped, as the result's message; `end` from section 5.5's table (an `ended` read before it kept, else `machine-lost`, or `launch-failed` before QEMU's spawn); exit 1 |
| a malformed QMP message, or a reply that matches no command | the launcher's QMP reader (`design-snapshot.md` §6.8) | the run ended as on the first signal; an attempt's staging removed | the launcher reaps both | the rule broken, with an error class only when it is 1 to 32 ASCII letters; result `interrupted`, or `launch-failed` during a restore's joining |
| a read or write on the control channel fails: `EPIPE`, `ECONNRESET` or any other error | the failing call, in either program (sections 5.9, 6.8) | the channel ended: the machine acts as on `end` and writes no more reports; the launcher closes its end | as for `end`, or as when `cm2-emu` dies | the result from `ended` when it came first, else as section 5.5's table gives: `launch-failed` before `ready`, `machine-lost` after it |
| a launcher bug: an exception that nothing else rescues | the one rescue in `run.rb` (section 6.8, *An unexpected exception*) | before QEMU starts, as any failure then; afterwards, the run ended as on the first signal | the launcher reaps every child; a second exception sends SIGKILL to each and reaps them; step 12 runs either way, each of its parts whatever the others did | the exception's class, message and place, escaped, in the result's `message`; result `launch-failed`, or from `ended`; exit 1 |
| a signal before the loop, while the launcher hashes, copies or waits for `cm2-emu config` or `qemu-img` | the step's next check (section 6.8, *Before the loop*) | the child sent SIGTERM, then SIGKILL at a second signal; what the run made | removed as for any failure before QEMU starts | result `launch-failed`, naming the signal |
| a FEBI access runs past the bus timer | the funnel's deadline | TIMEOUT at the deadline; the FEBI as `design-febi.md` defines an aborted cycle | none | what the guest makes of a bus error, as on a 600MP |
| guest hangs or panics | the caller's timeout | guest stuck | halt over the console, else SIGTERM to the launcher, which sends `end` to the machine and SIGTERM to QEMU | result `interrupted`; logs kept |
| guest reboots | RESET frames | FEBI model reset by the bus reset | none | nothing: the run continues |
| the guest network fails: no X server listening, the X server refusing a client, a disk without the guest's network files, a run without `-N` | the guest program | the run goes on | none | the program's own message that it cannot open its display (section 6.14) |
| recording whose configuration text does not parse, does not re-render to itself or does not have the header's hash; settings given to replay that name another configuration; a cost model version this build lacks, or 0; another initial FEBI EEPROM digest, or another format version | `cm2-emu replay`'s header check, before the machine is built (section 5.3) | nothing replayed | none | the rule, or the field and both values; exit 1 |
| exchange disk read back is malformed or exceeds limits | the strict reader | nothing in the output directory | the reader's temporary directory is removed | the entry and the rule it broke |
| console output beyond the transcript's 64 MiB | the console driver (section 6.10) | the run goes on | the driver logs nothing more | the scenario fails, naming the limit |
| host disk full | QEMU stops the VM on a full disk (its default for writes) | VM paused | the user frees space and types `cont` | QEMU's message; in a run without `-i`, the caller's timeout applies |
| the session file cannot be rewritten at a `time` report | the rewrite's error, at any of its steps (section 5.5) | the run ended as on the first signal; the session file as the rewrite before left it, or with this rewrite's H if only the directory's flush failed | the launcher reaps both; the clock's end of rule 4 is tried once more, and failing again leaves the file as it is (section 6.7) | the step, the path and the error at once; result `interrupted`, with a `message` naming the failed rewrite |
| a flush of the directory, or a removal of the staging directory, fails after a paired snapshot's link | the call's error | the snapshot published and the run marked as having taken it (`design-snapshot.md` §6.3) | the user removes a `.cm2-snapshot.` directory that is left | "snapshot written", then a warning naming the step, the path and the error |
| builder step fails | timeout, unexpected output or a nonzero status | `OUTPUT.failed.XXXXXX` with logs | the guest halted if possible | the step and the log path; exit 1 |

The failures of a paired snapshot's attempt, of a restore and of its
joining, with what each leaves and removes, are in `design-snapshot.md`
§9.

### 9.2 Diagnostics

- The run directory of a failed run keeps QEMU's standard error,
  `cm2-emu`'s (`machine.err`), with `-P` the viewer's (`panel.log`),
  and the result file, which names the
  end, the stop, BYE's clock, how the clock ended, both programs'
  statuses, the control store's hash, the identity, the guest
  configuration and the clock base, and, with `-l`, QEMU's log of guest
  errors (`-d guest_errors`). `cm2-guest` keeps the console transcript
  with its results.
- The funnel is a trace point (design §9.3), so the FEBI traffic of a live
  run can be watched without writing a recording.
- `cm2-launcher replay -v` prints a recording record by record, and its
  divergence report names the record and field.
- The machine's warning log, such as a guest-loaded control store with an
  unknown digest, reaches standard error once every child has exited
  (sections 5.9, 6.8).
- QEMU's monitor socket in the run directory answers `info qtree` and
  `info mtree`. Memory inspection with `x`, `xp` or `pmemsave` cannot
  disturb the FEBI, because only the CPU makes bus cycles (section 6.2).
- QEMU's trace events (section 7.4) show each bus cycle, hold, reply and
  detach, and vme-remote's detach message names its reason.
- The control channel's lines are plain text, so a test harness or a
  person can drive `cm2-emu serve` over a socket pair and read what it
  reports.

## 10. Security

### 10.1 Trust boundaries

| Boundary | Untrusted input | Funnel | Limits |
|---|---|---|---|
| QEMU to `cm2-emu` | the vme-remote protocol's frames on felink | the codec, the session and the contract funnel (sections 5.2, 6.5) | fixed frame sizes; one frame awaiting a reply; window and sequence checks; invariant I1's bounds, and the bounds on DETACH's and BYE's clocks; posted writes within the credit, also after the run has ended; the budget for the session as a whole |
| the server to QEMU | HELLO_REPLY and REPLY frames, from `cm2-emu` or any other server of the vme-remote protocol | vme-remote's send function, which validates every field before it applies any (section 6.4) | fixed frame sizes, read whole into fixed buffers; every field rule of the specification, the completion's bounds included; at most 8 posting windows and 16 image entries; a reply that breaks a rule detaches the device and is never acted on; a server that stops answering stops QEMU, which only SIGKILL then ends (section 6.4) |
| the program that started it to `cm2-emu` | control requests | the machine's one line parser (section 5.9) | lines of at most 2,048 bytes of printable ASCII, validated whole before any is acted on; three requests, each allowed only in its place; a malformed one ends the run; no request names a file, a path or a value the machine computes with |
| `cm2-emu` to the launcher | reports | the launcher's one line reader (section 5.9) | the same line limits; each report allowed only in its place; free text unescaped by one function; a malformed report ends the run with the machine killed. The machine is cm2's own code, but it serves an untrusted guest, so the launcher believes only what a report's grammar allows |
| QEMU to the launcher, QMP | QMP messages, in a run that takes or restores a paired snapshot | one strict JSON reader, which keeps only the fields the launcher reads (`design-snapshot.md` §6.8) | 65,536 bytes per message; at most 64 nested containers that hold a value; strings only compared with fixed names; every reply matched to a command the launcher sent; events other than RESUME and MIGRATION checked and dropped; of QEMU's text only an error's class is shown, when it is 1 to 32 ASCII letters |
| guest to host, console | console bytes | the console library, which only matches patterns; output is never executed, never used as a path, and printed only with non-printable bytes escaped | a 1 MiB match buffer; a 64 MiB transcript; host-time timeouts |
| guest to host, exchange disk | the tar archive a guest wrote | the strict reader (section 10.2) | entries, sizes, names, depth |
| user files and flags to `cm2-emu` | the configuration, from a file or from `-s` flags; recordings and machine snapshots, among them the machine half the launcher extracts from a paired snapshot, and the configuration text each carries | cm2's parsers: one configuration parser for every form, the carried text included, whose canonical text must re-render to the carried bytes and have the stored hash (design §9.4; sections 5.3, 5.7; `design-snapshot.md` §§5.8, 6.2) | sizes, known keys, fixed records; a setting of at most 256 bytes and a carried text of at most 1,023; each has a fuzz target |
| user files to the launcher | the launcher configuration, manifests, session files, paired snapshots' headers, the qcow2 header of an image or a session disk, the key file | the input funnel, which refuses anything but a regular file before a byte is read (section 10.4), then the launcher's strict readers (sections 5.4, 5.5, 5.7; `design-snapshot.md` §5.2) | at most 64 KB of text for the launcher configuration and 4 KB for the others, with known keys, each once, or a fixed binary layout; a tag checked before any other field is believed, except by `cm2-launcher replay`, which checks a paired snapshot's structure and its machine half's hash against damage alone (decision 7 of `design-snapshot.md` §16); each has property tests |
| images to QEMU | `image.qcow2`, which QEMU parses | the manifest's tag (decision M7, section 5.4), the image hash and the header check, all at every launch | only images this user sealed or adopted; no header, the image's or a session disk's, that names another file, which is what keeps a backing file out, since the vector cannot say `backing=null` (research survey §43) |
| snapshots to QEMU | a paired snapshot's vmstate and disk part, which QEMU parses | the snapshot's tag under the per-user key, then each part's hash as it is copied and the header check on the disk part, before QEMU starts (`design-snapshot.md` §§6.4, 10) | only snapshots this user took; QEMU opens only the copies in the restoring run's private directories |
| the per-user key | the key file | the launcher's key check (section 5.4) | owned by the user, readable and writable by no one else; tags compared in constant time; a label per use |
| user media to the builder | the CD and the three archives | known hashes, and for each archive its size, checked before anything else reads them; each archive parsed from the bytes that were hashed; ARC61's runtime file walked only after its filled form matches the recipe's hash | the recipe's tables; each archive read up to its recorded size plus one byte, at most 296,751,810 bytes; inflated members and the filled runtime file held to their expected sizes |
| the front-panel viewer to the launcher | the one line that reports the viewer's URL | the launcher's panel module, which checks the line's fixed form before it prints the line or writes `panel.url` (`design-panel.md` §6.9) | at most 128 bytes, one line, within 10 s; the result's `panel` line comes from the viewer's exit status, never from its output |
| `cm2-emu` and the viewer | panel frames, from `cm2-emu` to the viewer only | the viewer's channel reader (`design-panel.md` §§5.4, 10) | nothing crosses from the viewer to `cm2-emu`, which shuts its end down for reading and never waits on it while the route runs |
| the launcher to QEMU, `cm2-emu` and the viewer | argument vectors and environments | for QEMU, one builder and one escaping renderer; for all three, `Process.spawn` with an argument vector, never a shell | for QEMU and the viewer, a fixed environment; for all three, an exact descriptor map and the default signal state |
| guest to QEMU | everything the guest does | none: hygiene, not isolation (design §10.3) | private run directory, no network unless `-N`, read-only base image |
| guest to host, the guest network (`-N`) | the guest's TCP and UDP traffic, which QEMU's user-mode network turns into the host's sockets | none in cm2: hygiene (section 6.14) | off by default; nothing connects into the guest over TCP, a datagram reaches a guest UDP port only after that port has sent one, and nothing is started; the guest reaches the host's loopback interface, and everything the host reaches through a route it adds itself, which the project owner accepted (decision M23; section 10.6) |

### 10.2 The exchange-disk reader

The reader (`tools/frontend/lib/cm2fe/xchg.rb`, in Ruby by decision M9,
section 17.2) treats everything on an exchange disk as hostile, because
the guest can write any byte to it, label included.

- It locates the archive from the geometry it writes (partition `a` at
  byte 131,072), never from the disk's label, and reads no further than
  the end of the image. The archive ends at the first all-zero header
  block, which must be followed by a second one; an archive that reaches
  the end of the image first is refused.
- Each header must have a valid checksum: the unsigned sum of its 512
  bytes with the checksum field counted as eight spaces. Numeric fields
  hold at least one octal digit, optionally after leading spaces or zeros,
  ended by a space or a NUL, after which the field holds only spaces and
  NULs (SunOS ends some fields with a space and a NUL, the checksum with
  a NUL and a space, research survey §12).
- The type byte is NUL or `0` for a regular file and `5` for a directory.
  An entry of type NUL or `0` whose name ends in `/` is a directory, as
  SunOS's `tar` writes them. A directory's size must be zero. Every other
  type (links, devices, FIFOs, extension headers) is refused. The prefix
  field must be empty; the magic field is not consulted.
- The name must be NUL-terminated within its field and printable ASCII.
  One trailing `/` is removed; what remains must be relative, at most 32
  components deep, with no empty, `.` or `..` component.
- Limits: 10,000 entries, 256 MiB per file, 1 GiB in all. The entry limit
  also bounds the files and directories the reader creates, parent
  directories that no entry names included, so a few deep names cannot
  make it create many directories. The reader checks every header and
  limit before it writes anything.
- It extracts into a temporary directory it creates (mode 0700) beside the
  destination, making every directory itself and opening every file with
  `CREAT | EXCL | WRONLY | NOFOLLOW` and mode 0600, so no guest mode bit
  (set-user-ID, for one) reaches the host. A missing parent directory is
  made first. An entry whose path already exists is refused, unless it is
  a directory entry for a directory the reader made. On success it renames
  the directory to the destination, which must not exist; on any failure
  it removes it. The destination is checked just before the rename, but
  `rename(2)` replaces an empty directory and Ruby has no rename that
  refuses an existing target, so a race remains: a process of the same
  user that creates an empty directory at the destination between the
  check and the rename loses it to the extracted tree.

Because the reader creates every path component itself, in a directory no
one else can write, and creates no links, no entry can land outside the
destination.

### 10.3 felink and the control channel

`cm2-emu` validates every field of every frame before acting on it,
keeps one fixed buffer per frame type, and allocates nothing per frame.
The funnel checks invariant I1's bounds, so no stamp, however large,
makes the model run far ahead, and BYE's bounds keep a bad clock out of
`end`, and so out of the session's high-water mark; the budget
bounds the session as a whole (section 6.5). HELLO's version string is
checked to be printable before it is logged. Diagnostics print frame
fields as numbers. Nothing depends on host time, so a slow or malicious
client can delay a run but not change its result.

On QEMU's side the server is untrusted too, since the vme-remote
protocol admits any server. vme-remote reads each reply whole into a
buffer of the reply's fixed size and validates every field before it
applies any, so a server can end forwarding, which detaches the device,
but cannot make QEMU act on a malformed reply (section 6.4). No reply
field sizes an allocation or a copy: the posting windows and the image
fill fixed arrays of 8 and 16 entries, bounded by `nwindows` and
`nimage`, which the device checks first. The protocol passes no
descriptors, and the device asks its character device for none (section
6.4). A snapshot is QEMU's input, not the server's, and the device needs
no check of it: no snapshot load but `xen-load-devices-state` (section
10.6) reaches a live exchange, a loaded state seeds an exchange only
through a resuming HELLO that the server checks, and the device stamps
no cycle before its last completion and no time outside the
specification's range, so no load, whether it fails, holds no state of
the device's or was crafted, makes the bus abort QEMU (section 6.4,
*Snapshots and loads*). The bus refuses any cycle at or past its time
limit, so no time a crafted clock gives can overflow its arithmetic
(section 6.1, *Time limit*).

The control channel gives the program at its other end three requests
and no more: end the run, pause at a delivery point, and check whether
any felink byte has arrived since (section 5.9). None names a file or
carries a value the machine computes with:
the snapshot file and the recording are named on the command line,
before the machine starts. So whoever holds the channel can end a run
early or make the machine write the one snapshot file its command line
named, and nothing else. Each side reads into one buffer of 2,048 bytes
and acts on a line only after validating it whole, so neither can make
the other's buffer grow; both read the channel in every wait, and a
program that stops reading stalls the machine at its next report, which
corrupts nothing.

### 10.4 Files read

`cm2-emu` reads the configuration, from a file or from `-s` flags, with
design §9.4's parser, which also reads the configuration text that
recordings and machine snapshots carry (section 5.3); recordings,
fixed-size records validated field by field (section 5.3); and machine
snapshots, through the snapshot design's parsers (`design-snapshot.md`
§5.8). It opens each of them with `O_RDONLY | O_NONBLOCK | O_CLOEXEC`,
so `open` cannot wait for a FIFO's writer, and refuses anything but a
regular file by `fstat` on the descriptor before it reads a byte:
`cm2_read_input()` does both for a file it reads whole, and a file it
reads as a stream takes the same open and `cm2_input_file_size()`
(`src/load/file.c:25-75`). It creates the recording and the `-O`
snapshot with `O_CREAT | O_EXCL | O_NOFOLLOW` and mode 0600, so it never
writes through a link or over a file (section 5.5).

**The launcher's input funnel.** The launcher opens every existing file
through one function,
`Cm2fe::Files.open_input(path, max_bytes:, nofollow: false)` in
`files.rb`, the Ruby twin of the machine's: the inputs it hashes (the
QEMU binary, `qemu-img`, the firmware, the image and a session's disk),
the exchange disk, whose size it takes, the launcher configuration, the
manifest, the session file and its lock, the key, a paired snapshot,
each file of the chain `cm2-launcher session-import` copies, the files it
copies out of its run and session directories, and every file `cm2-guest` and
the image builder read. The function:

1. opens with `File::RDONLY | File::NONBLOCK | File::NOCTTY`, adding
   `File::NOFOLLOW` when the caller asks, as the key module does
   (`design-snapshot.md` §6.6), so `open` returns at once for a FIFO
   without a writer and a terminal never becomes the launcher's
   controlling terminal;
2. calls `stat` on the open descriptor and refuses anything but a
   regular file, or a size above `max_bytes`, before it reads a byte;
3. yields the open file and that `stat` to the caller's block, which
   adds its own checks, such as the key's owner and mode, reads, and
   lets the function close the file; without a block it returns both,
   and the caller, which keeps the file open past its check, as
   `cm2-launcher session-import` keeps a chain's files for `qemu-img`,
   closes it.

A refusal raises `Cm2fe::Files::Refused`, whose message names the path,
escaped by `Cm2fe.shown`, and the rule: not a regular file, the size and
the limit, or the error of `open`. Reads of a regular file ignore
`O_NONBLOCK`, so nothing after the check changes. A file can still grow
after its `stat`, so no reader trusts that size: `Files.read_input`
reads at most one byte past the limit and refuses the file if it gets
it, the hash counts the bytes it hashes against the same limit, and a
log's tail is read for its fixed length only.

Every file the launcher creates goes through a second funnel in the same
file. `Files.create_exclusive` opens with `O_CREAT | O_EXCL |
O_NOFOLLOW` and mode 0600 unless its caller gives another, so it never
opens an existing file and never writes through a link: the session's
lock, the run's logs, the exchange disk and the files `cm2-xchg`
extracts. `Files.publish` writes a whole file under a temporary name
that `create_exclusive` makes, flushes it through the drive's cache and
gives it its name, with `rename` over the old file (the session file)
or with `link`, which refuses a name that exists (the result file),
then flushes the directory. Just before the name is given it calls its
caller's interrupt check, so a signal that came during the flush can
still stop the publication. Before the file has its name a failure, or
an interrupt check that raises, removes the temporary file. Each flush
writes Ruby's own buffer before it asks the system for the durable one
(`Host.flush_durable`), since neither `fsync` nor `F_FULLFSYNC` sees
bytes Ruby still holds. A log that several host tools of one step
append to, as the image builder's are, is opened by `Files.open_append`
with `O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY` and mode
0600, which creates it when it is missing, never writes through a link,
fails at once for a FIFO without a reader and refuses on the open
descriptor anything but a regular file.

The library opens no path another way, and starts no process outside
`child.rb`. A test parses every other file of the library with Ripper
(section 11.2). It fails at a call on any constant but the library's
own and the short list of others the library uses, each with the
methods it may call, none of which opens a file outside the funnels
(`File.join`, `File.realpath`, `File.rename`, `FileUtils.rm_r`,
`Digest::SHA256.new`, `Dir.mktmpdir` and the like), so `PTY`,
`Tempfile`, `Logger`, `JSON.load_file` or `Dir.glob` fails it as
`File.read` does; at `open` bare or on `self`; and, outside `child.rb`,
at `system`, `exec`, `spawn`, `fork` or `popen`, bare or on `Kernel`,
`Process`, `IO` or `File`, at any call on `Open3`, and at backticks.
The rules are a tripwire for direct calls, however they are written,
not a proof: a deliberate evasion, such as `method(:open)`,
`const_get`, a local alias of a class or a class held in a variable, is
outside them, and the funnels' own checks stay what makes the rules
hold. `xchg.rb`'s two readers, which apply the funnel's rules
themselves, are the one exemption until they move onto `open_input`
(`TODO.md`). The one function that spawns a child refuses, as a
launcher bug, a redirect to anything but an open IO or `/dev/null`, so
no path reaches a child's descriptors past the funnels.

The launcher reads the launcher configuration, of at most 64 KB, and
manifests and session files, of at most 4 KB, line-oriented, with known
keys only, each exactly once (sections 5.4, 5.5, 5.7); a manifest's tag
is checked before any other key is believed (decision M7). The one
`frontend.` value that is free text, the host name, reaches the
generated files and the installation's console answers only after its
pattern has passed, and the pattern admits no blank, quote, slash,
newline or shell metacharacter and puts a letter first, so the name
never reads as an option (section 5.7). Of a disk image it parses only
the qcow2 header's first 104 bytes, a fixed layout of big-endian fields
read from the bytes it hashes (section 5.4); QEMU parses the rest, and
the launcher hands it only images whose hash, header and tag it has
checked (section 10.6). Of each file of a chain that `cm2-launcher
session-import` copies it parses the header, the backing name and the
header extensions in the first cluster, at most 2 MiB, with QEMU's own
bounds, walking the extensions in steps of at least 8 bytes, and the chain
itself is at most 16 files long (section 7.1). Of a paired snapshot it
parses the fixed header and checks the tag before it believes any other field
(`design-snapshot.md` §5.2), except in `cm2-launcher replay`, which checks the
header's structure and the machine half's hash against damage and prints
that the tag was not checked (section 7.1). The output of
`cm2-emu config` is validated as strictly as a report: known lines, in
order, each by its own rule (section 7.1). No identity, recording or
manifest contains a host path: the identity names input files by hash
and holds no run-local path (section 7.4), and only the session file and
the result file, both local state, name paths.

### 10.5 Subprocesses and the QEMU process

The launcher starts `cm2-emu`, QEMU, `qemu-img` and, with `-P`, the
front-panel viewer, and the Ruby tools start `cm2-launcher` and
`qemu-img`, each through one function of the library (section 3.5) that calls
`Process.spawn` with the pair `[path, argv0]` followed by the arguments.
Ruby hands that form to no shell: its documentation says so of the form
whatever follows it ([RUBY-EXEC]), and a probe with no argument and with
one, holding shell metacharacters, confirms it on the primary host,
where a lone string with the same characters went to a shell (host
measurements §10). The project's rule for subprocesses admits that form
beside `posix_spawn` (`CLAUDE.md`). `cm2-emu` starts no process (design
D30). Every path that QEMU parses inside an option value goes through
the escaping renderer, and `qemu-img` gets absolute paths only (section
6.8), and the backing chain of `cm2-launcher session-import` as one JSON
name in which each level's file is a descriptor of the file the launcher
checked, inherited, each level's backing the next, and the last's null
(section 7.1). QEMU gets a fixed environment, an
empty signal mask with default
dispositions, and descriptors 0 to 3, with 4 for a session's lock and 5
for the QMP channel of a run that takes or restores a paired snapshot;
`cm2-emu` gets descriptors 0 to 4 and, with `-P`, 5 for the panel
channel, and nothing else (section 6.8); the viewer gets 0 to 2, 3 for
the panel channel and 4 for the report pipe, and a fixed environment
(`design-panel.md` §7.5). The felink, control, QMP and panel channels
are socket pairs with no name in the file system, so nothing else can
connect to them; the viewer's HTTP server listens on 127.0.0.1 only,
behind its token (`design-panel.md` §10); the console and monitor
sockets live in the private run directory. QEMU has no gdb stub, and no
network backend unless `-N` gives it the user-mode network, which
forwards no host port into the guest, runs no command and starts no
SMB server, so the vector still configures nothing that starts a
process (section 6.14). It opens the base image read-only, through a
node that opens no backing file, and writes to the run's overlay or the
session's disk, to an exchange disk when one is attached, to its PID
file, with
`-l` to its log of guest errors, and, while a paired snapshot is taken,
to `RUN/vmstate`, which it reads back when one is restored
(`design-snapshot.md` §§6.3, 6.4). The launcher sends QMP only the
commands the snapshot design names, the two of the negotiation and five
that take and restore a snapshot, each path in a structured argument
(`design-snapshot.md` §6.8). The monitor can do anything QEMU can,
including running a host command through a migration URI; only the same
user can reach it, and inspecting memory through it makes no bus cycle
(section 6.2). QEMU marks neither inherited socket, felink's or QMP's,
close-on-exec, because the socket character device takes a descriptor
as it is (QEMU `util/qemu-sockets.c:1196-1219`); the vector configures
nothing that starts a process, so only such a monitor command could
hand them to a child.

### 10.6 Residual risks

- QEMU is not an isolation boundary: a guest that exploits a QEMU bug runs
  code as the user (design §10.3). The guests are historical software the
  user chooses to run.
- Between the launcher's hash check and QEMU's open, the same user could
  replace the binary, the firmware or the image. Other users cannot: the
  files are the user's own, the image and a session's disk are files,
  not symbolic links, of directories no one else can write, and the
  base image is read-only.
- Between `cm2-launcher session-import`'s walk of the chain and `qemu-img`'s
  reads, the same user could rewrite a file of the chain in place.
  `qemu-img` reads the files the walk checked, through their
  descriptors, so a path replaced after the walk changes nothing, and it
  opens no backing name a header holds; but an external data file that a
  rewritten header names would be opened, by its name, and copied, as
  for an image rewritten after its check. QEMU offers no way to forbid a
  data file: a qcow2 node's `data-file` set to null still opens the one
  the header names, and one set for an image without a data file is
  refused (`block/qcow2.c`, `qcow2_do_open`; host measurements §13).
  Private copies of the chain would close the gap at the cost of copying
  disks of gigabytes, so the import makes none: the files are the user's
  own, and other users cannot reach them.
- In an interactive session the guest's console output, terminal control
  sequences included, reaches the user's terminal, as with any terminal
  emulator.
- With the guest network (`-N`), guest programs reach every TCP and UDP
  service on the host's loopback interface, as any local program does,
  among them the front-panel viewer's port, which its token guards
  (`design-panel.md` §10), and slirp's name server at 10.0.2.3, which
  resolves names through the host's resolvers with no route. A guest
  that adds a default route through 10.0.2.2 reaches everything the
  host reaches, its local network and the Internet, through QEMU's
  address translation. The project owner accepted both (decision M23).
  * SunOS's multi-user start runs `in.routed` when no default route
    exists [SUNOS414-CD `etc/rc.local`], and *by inference* it
    broadcasts a request for routes when it starts, which leaves
    through the host's network stack. Whoever receives a datagram from
    the guest learns slirp's host port for it, and while traffic keeps
    that socket open, anyone who can reach the port can send datagrams
    to the guest program that owns it, `in.routed` included (section
    6.14).
  * An X server that accepts TCP, as the guest needs, listens on every
    interface of the host. Whether it refuses other hosts depends on
    its access control: `xhost +127.0.0.1` adds one address and removes
    no wider grant, so a server whose access control is off, or that
    already admits others, is open to the network. While the rule
    holds, any process on the host can use the server.

  The option is off by default, nothing opens a TCP connection into the
  guest, and the guests are historical software the user chooses to run
  (design §10.3).
- A guest that runs on unobserved, after `cm2-emu` dies or after a stop
  or a detach, for longer than the clock's allowance less the report
  interval, one quantum and one instruction (of virtual time, 23 hours
  less one quantum and one instruction at the shipped interval and 12
  hours less one quantum and one instruction at the longest allowed;
  section 6.7, rule 3), and whose QEMU then ends without BYE,
  can see its clock go backwards once (invariant I8).
- A launcher that stalls in one host call, such as a write to a disk
  that has stopped answering, acts on no `time` report while the guest
  runs on. The guest passes the mark only after about 7 to 12 minutes of
  such a stall at the shipped interval, and 3.5 to 6.5 minutes at the
  longest allowed (section 6.7, rule 3), and its clock goes backwards once
  only if the run then ends before the launcher writes the mark again,
  without a clean end that the launcher records (section 6.7, rules 4
  and 5; invariant I8).
- QEMU parses qcow2 images. The launcher boots only images whose manifest
  this user's key tagged (decision M7) and whose header names no other
  file (section 5.4), so an image from someone else reaches QEMU only
  after `cm2-launcher image-seal -a`, which says that its contents are
  unchecked; adopting an image from someone the user does not trust
  exposes QEMU's qcow2 parser to it, though never another of the user's files.
- With `cm2-launcher run -l`, a guest can make QEMU's log of guest errors grow
  until the disk is full; the option is for debugging (section 5.5).
- The launcher checks the run directory and the session directory
  themselves (section 6.8), not the directories above them. Another user
  who can write to one of those ancestors can rename the checked
  directory away and put one of their own in its place after the check,
  and so reach the QEMU monitor's socket or the session's files. On macOS
  an access control list can grant another user rights that the mode
  bits, which are all the check reads, do not show.
- The per-user key's 32 bytes live in a Ruby string while the launcher
  runs, and Ruby cannot reliably erase a string's memory, so they stay
  there until the process exits, as any secret the user's processes read
  does; a core dump of the launcher would hold them. The machine never
  sees the key.
- QEMU's loaders validate little. A crafted snapshot can set QEMU's
  icount shift, instruction count or clock bias so that QEMU's own clock
  arithmetic overflows (QEMU
  `accel/tcg/icount-common.c:123-127, 156-159`), which no device can
  prevent: the fix belongs in QEMU's loader, in the patches of decisions
  M18 and M19; the bus and vme-remote keep their own arithmetic in range
  whatever the clock reads (sections 6.1, 6.4). `cm2-launcher restore`
  loads only a QEMU half that the per-user key vouches for
  (`design-snapshot.md` invariant SN7), so only the user's own monitor can
  load a crafted one. QMP's `xen-load-devices-state` loads device state
  with no reset, under a live exchange: vme-remote ends the exchange if a
  cycle would start before its last completion, and otherwise the exchange
  can go on with a guest that no longer matches the FEBI. The command
  exists only on QMP, which the launcher keeps on a private socket pair,
  so a launcher run never receives it.
- A launcher that dies, which its exception handling cannot prevent
  when the launcher is killed (section 6.8), leaves QEMU running,
  holding the session's lock (host measurements §10), and the machine
  serving DISCONNECT until QEMU ends. The guest runs on, its disk stays
  consistent, and only the user's own processes can reach it. QEMU runs
  with `sleep=off`, under which an idle guest's virtual time jumps to
  each timer deadline at once (QEMU `qemu-options.hx:5335-5340`); so,
  *inference:* such a QEMU keeps a host CPU busy and its idle guest's
  clock runs ahead of host time until the user ends it through its
  monitor socket or with a signal. No `time` report reaches a launcher
  meanwhile, so a guest that runs past the clock's allowance this way
  can see its clock go backwards once (invariant I8).

## 11. Verification and testing

### 11.1 Map of requirements and invariants

| Requirement or invariant | Tests |
|---|---|
| F1, F6 | scenarios `boot`, `devices`, `cmlist` and `base-programs` (section 11.4); the builder's verify step and reader tests (section 11.6) |
| F2, I4, I5 | funnel, session and recording unit tests (section 11.2); every scenario's replay; cm2-qemu tests `remote-pause`, `remote-pause-hold`, `remote-pause-reset`, `remote-pause-stop`, `remote-resume` and `resume-callers` |
| F3 | firmware test `fw-iack` (section 11.3); scenarios `coldboot-download` and `coldboot` |
| F4 | qtests and hold tests (section 11.5); `fw-timeout`, `fw-febi-timeout`, `fw-async` |
| F5, I6 | the launcher's vector, identity and spawning tests (section 11.2); the control-channel tests; vme-remote's refusals at realize, its instruction time and its resuming HELLO (cm2-qemu tests `remote-refusal`, `remote-hello-icount`, `remote-resume`, section 11.5) |
| F7 | scenario `xchg`; reader property tests (section 11.6) |
| F8 | the scenarios themselves |
| F9, F11, I8 | scenarios `clock` and `interactive`; the launcher's lineage and loop tests (section 11.2); cm2-qemu tests `remote-bye-bound` and `remote-loadvm` (section 11.5) |
| F10 | replay unit tests; every scenario |
| F13, I16 | the launcher's guest-network tests (section 11.2); scenarios `network` and, with an X server, `x11` (section 11.4) |
| F14 | the vector, table-of-machines, session, recording and real-machine tests (section 11.2); the joining tests of `design-snapshot.md` §11.4; scenario `coldboot-lisp` (section 11.4) |
| F12, I10 | scenarios `stop` and `detach`; firmware tests `fw-disconnect` and `fw-detach`; session and funnel unit tests, the selection of the disconnected image among them; cm2-qemu tests `remote-disconnect`, `remote-invalid`, `remote-eof` and `remote-loadvm` |
| I1 | funnel unit tests; `vme-order`, `vme-time-limit`, `remote-deadline`, `remote-advance`, `remote-bye-bound`, `remote-loadvm`, `remote-resume`, `remote-time-limit`; vme-remote's qtest at the end of the time range; `fuzz_felink` |
| I2 | `hold-gap`, `hold-cont`, `hold-fault`, `hold-reset`, `resume-callers`, `remote-pause-hold`, `vme-master-fetch` |
| I3 | codec unit tests; recording property test; cm2-qemu test `remote-reset-levels` |
| I7 | the launcher's guest-configuration tests (section 11.2) |
| I9 | `fuzz_felink` under the sanitizers |
| I11 | the launcher's vector test; the patched firmware's tests on SS-600MP and SS-10; scenario `boot` and the firmware-level tests under both firmware configurations (section 11.5) |
| I12 | cm2-qemu tests `remote-reply-delay` and `remote-monitor-ops` (section 11.5) |
| I13 | cm2-qemu tests `vme-master`, `vme-master-fetch` and `vme-master-bypass`; the qtests' qtest rule (section 11.5) |
| I14 | control-channel unit tests and their replays (section 11.2); firmware tests `fw-interrupt` and `fw-replay` (section 11.3); the snapshot scenarios' replays (`design-snapshot.md` §11.5); `fuzz_felink` (section 11.6) |
| I15 | the configuration's property test and `fuzz_config` over both forms and the carried text (section 11.6); the `cm2-emu config` and recording tests, and the launcher configuration's `ready` test (section 11.2) |
| N1 | scenario `repeat`; every scenario's replay; posted versus synchronous differential (section 11.6) |
| N2 | the fuzz targets, and the property tests of the launcher's parsers and of the exchange-disk reader (section 11.6); the image header, key, input funnel and report reader tests (section 11.2); `make check-asan` and `make check-ubsan` |
| N3 | benchmarks `fe-loopback`, `fe-forth-loop` and `fe-coldboot`; plan gate FR, `fe-frame-time` and `fe-monitor-latency` (sections 12.3, 12.4) |
| N4 | the suite on the Linux port, including the launcher's descriptor test |
| N5 | each upstream change passes QEMU's or OpenBIOS's own checks (QEMU's `scripts/checkpatch.pl`, `make check`, the documentation build) in cm2-qemu before it is posted |
| N6 | repository separation; the check for proprietary material before every commit (`CLAUDE.md`) |
| N7 | the readability review before every commit (`CLAUDE.md`) |

### 11.2 Unit tests

In `make check`, with no external input. The C tests cover `cm2-emu`
and the contract; the launcher's tests are Ruby, in
`tests/frontend-tools/`, which `make check-frontend-tools` runs as part
of `make check`, after it has built `cm2-emu`.

**`cm2-emu`, in C.**

- **Codec.** Every frame type round-trips, DETACH and BYE included,
  with the magic `VMER` and the sizes of `vme-remote.rst` *Frame types*.
  Table-driven cases break one field rule at a time, at and beyond each
  boundary, and each must be rejected with that rule named, a window
  whose base plus size passes 2^32 among them; truncated
  frames, trailing bytes and sequence gaps are rejected; POSTED under
  minor 0, PAUSABLE on a frame other than YIELD, and PAUSE on a reply to
  an ACCESS or to a YIELD without PAUSABLE are rejected.
- **Session.** HELLO first and once; a WRITE or a YIELD as the first
  frame after HELLO is served like any later one; another major gets
  status 1; each parameter mismatch gets status 2 with that field's
  offset, the bus timer's against `-E` (40) included, two mismatches
  name the lower offset, and a nonzero flags byte gets field 5; a
  refusal's fields after `field` are zero; an `instruction_ns` of 0, 1,
  16, 64, 1,024, 3 and 2^32 − 1 is accepted, and the stream that
  `fe_begin()` gets, and so the recording's header, holds the value
  HELLO sent; HELLO_REPLY carries the disconnected image the FEBI model
  computes for the configuration; translation at the window's
  first and last byte and at unit boundaries; a modifier outside the
  mask; IACK at levels 0 and 8. A synthetic QEMU side and a synthetic
  control program drive the session through two socket pairs: after a
  modeled stop the first frame awaiting a reply gets DISCONNECT, posted
  writes before it are dropped and unrecorded, `ended stop` comes before
  that DISCONNECT is sent, and BYE then ends the session with `end`'s
  clock `clean`; a malformed frame closes felink at once with no reply;
  DETACH ends the run with END DETACHED and a later BYE still gives
  `clean`; end of file without BYE gives `lost` and `unclean`; a frame
  other than BYE after DISCONNECT closes felink. After a modeled stop,
  posted writes up to the remaining credit are dropped and one more
  closes felink. A BYE stamped one nanosecond past one quantum after the
  last reply while serving gives `unclean` with PROTOCOL_ERROR; after a
  DISCONNECT, a BYE at the floor of `vme-remote.rst` *BYE*, the latest
  completion cm2 has given, gives `clean`, and one a nanosecond below it
  `unclean`; a DETACH outside its bounds likewise; and a BYE at 2^62 is
  malformed and closes felink. cm2-emu applies no 2038 limit, which is
  the launcher's (section 6.7, rule 4). After a DETACH that rejects a
  reply whose completion lies past the DETACH's stamp, a BYE at that
  stamp gives `clean`, since the rejected reply does not count, and one
  a nanosecond earlier does not. A modeled stop while HELLO begins the
  stream is `ended stop` with its code and explanation whether end of
  file or BYE follows, and a breach in a posted write, which gets no
  reply, is named by its frame. The session's tests stand between the
  session and its sockets (`felink_io_t`, section 6.5), so each order
  and each failure below is set or seen at an exact point of the
  session's progress, never by timing: a reply or a refusal that finds
  no room waits and then goes out whole; a wait for room that fails
  loses felink with the wait's error and serves no later frame, and so
  does a send that fails after part of a reply went out; sends cut short
  and interrupted by `EAGAIN` and `EINTR` on felink and on the control
  channel deliver every frame and report whole.
- **Control channel.** `cm2-control 1` is the first line; `ready`
  arrives after the machine is built and before felink is first read,
  with the configuration hash and `none`, or with `-r` the restored
  time. Every free text is cut at 200 characters before escaping, and
  the longest `ended` line fits in 2,048 bytes. `end` while serving ends
  the run as INTERRUPTED after the frame in hand is answered, a frame
  sent after it gets DISCONNECT, and BYE still gives `clean`; end of
  file on the channel does the same, and so does a control program that
  closes its end while the machine sends a report: the send fails with
  `EPIPE`, the process takes no SIGPIPE, and no report follows. `end`
  before HELLO closes felink at once and reports `ended not-begun`. Each
  malformed line (2,049 bytes with its line feed, a byte 0x7F, a tab,
  two spaces, an unknown word, a missing or extra word) and each request
  out of its place (`pause` without `-O`, a second `pause` while one is
  outstanding, `check` before any `paused`) writes its first 64 bytes,
  escaped, to standard error and acts as `end`, while requests after the
  run has ended are not read: a flood of `end` while BYE waits on felink
  is read once, and BYE then ends the session. A program whose bytes are
  ready at every wait, trickling a line toward the limit, cannot hold
  the frames off: felink and the channel take turns. An `end` the
  program sends while a reply waits for room ends the run at that
  frame's completion and leaves the reply whole, with `ended` before the
  next reply, and the waits for room after it leave the channel out. An
  `end` sent while the front end holds a frame half sent ends the run at
  the last completion, and the frame, read whole once it comes, gets
  DISCONNECT. A `time` report that cannot be written ends the run at the
  completion of the frame that made it due, whose reply still goes out
  whole. With `-U 1`, as the synthetic side's yields advance, a `time`
  report comes exactly when the last completion first reaches each
  multiple of 10^9 ns, before that frame's reply begins, and none comes
  without `-U`; a frame that makes a report due and on which an `end`
  ends the run gives the report before its reply and `ended` before the
  next. A `pause` gives `paused saved DIGEST NS` before the reply that
  carries PAUSE, in that order on the two sockets as the synthetic sides
  read them, and at a yield that also reaches a multiple, `time` before
  `paused`; the `-O` file then exists, its digest is DIGEST and its
  stream's last completion is NS. A `pause` whose `-O` file exists gives
  `paused unsaved`, leaves the file as it was, and the reply still
  carries PAUSE. After the PAUSE reply, `check` gives `checked still`
  while felink holds no byte, `checked moved` once one byte of a frame
  has arrived and before the machine reads it, `checked moved` while a
  frame is half read, `checked moved` after a frame has been served, and
  `checked moved` once felink has reached end of file without a byte.
  With `-r`, a HELLO without RESUME, or with a `start_ns` other than the
  restored time, gets status 2 naming field 5 or 56, after
  `ended not-begun`; a HELLO with both begins the stream with
  `fe_begin_restored()`, and the stream's first record follows the
  snapshot's delivery point. Without `-r`, a HELLO with RESUME gets
  status 2 naming field 5. Free text is escaped and unescaped by one
  function in each program, and a stop's explanation of 200 bytes, all
  of them 0x0A, fits one line of 2,048 bytes. Once the session has
  ended, each warning entry becomes one `warning` report before `end`,
  and changes neither the end nor the exit status; a run that draws 66
  warnings gives the 64 kept and one more, `2 more warnings not kept`.
  `serve -o` refuses a path that is taken when it starts, before
  `ready`; nothing is at the path after `ready`; a session that never
  begins leaves the directory as it found it, a file another program put
  at the path included; a begun session leaves only the recording there;
  and a file put at the path before the session begins stays, while the
  recording keeps serve's name and replays. `replay` refuses a FIFO, and
  a link to one, at once.
- **Funnel.** A stamp equal to the last completion is accepted and an
  earlier one ends the run; a stamp one nanosecond past one quantum after
  the last reply ends the run, as does a yield one nanosecond off its
  time; a FEBI stall longer than the bus timeout completes in TIMEOUT at
  exactly the deadline; completions round up to whole nanoseconds; the
  time bound: on a full-system stream and on a native one, a stamp of
  2^63 - 1 minus the larger of the quantum plus the bus timeout, and the
  reach, is accepted and one a nanosecond later ends the run, with quanta
  and bus timeouts that make each side the larger in turn, and an EEPROM
  write at the last accepted stamp queues its completion at 2^63 - 1 or
  before, which every later advance converts without an error; levels are
  those at the completion; a posted write to a register that may not be
  posted, or beyond the credit, ends the run; a posted write that would
  have lost its word ends in the posting stop and leaves the yield time
  unchanged; a pause request at a yield that is not pausable gives a reply
  without PAUSE, and the record holds both inputs; a misaligned access
  ends the run with PROTOCOL_ERROR before the FEBI sees it, on every
  route; a stream begun with posting off reports zero credit whatever the
  FEBI's credit is; an interrupt-level collection that stops in strict
  mode, at an access and at a yield, ends the run with END STOP after the
  request's record; a credit operation that fails, in the stand-in, ends
  the run with that failure and never replies with zero credit; after the
  end every call returns DISCONNECT and records nothing; END is written
  exactly once, whatever ends the run. In a stream with no quantum rule a
  yield at the last reply and one later are accepted, and one before the
  last reply ends the run. The selection of the disconnected image: on a
  full-system stream, a strict-mode stop, a detach and a lost channel each
  record `febi-disconnected-image` once, before END, and keep their
  original end reason, code and time; an EXIT, a native stream and a run
  that ends before its stream begins record nothing; replaying each
  recording leaves the same machine record.
- **Recording and replay.** The recorder writes the golden recording
  byte for byte: a header and records that the test spells out from the
  layout, not from the writer, with format version 3 and an instruction
  time of 64 at offset 60, so a change of layout fails the test, and
  section 8.1 makes such a change the next format version. A recording
  round-trips, its header holding the stream, the protocol version and
  the configuration's canonical text, from which replay builds the
  machine with no settings given; recordings that differ only in the
  instruction time, 0, 16 and 64, replay alike and each header keeps its
  own; truncation is detected; a carried text that does not
  parse, that re-renders to other bytes (a comment, two lines swapped, a
  trailing blank), that fills all 1,024 bytes, that has a nonzero byte
  after its first zero byte, or whose hash is not the one at offset 16
  is refused before a machine is built, naming the rule; settings given
  with `-c` or `-s` that name another configuration are refused, naming
  both hashes, and equal ones are accepted; a header whose cost model
  version this build lacks, or 0, is refused, naming the version, and
  nothing is replayed; one with another initial FEBI EEPROM digest is
  refused before the first access, the message naming both values; a
  header of format version 1, even one shorter than 1,248 bytes, and
  one of format version 2, whose bytes 60 to 63 are zero, are refused
  by their version, and one with a strict byte other than 0 or 1, or a
  nonzero byte at 59, is refused; a recording of a run that
  `-M microcycles=N` stopped, or that `-I` stopped with a strict stop,
  replays through `cm2-emu replay` to the same stop, and a header whose
  limits or strict switch differ from the replaying machine's is
  refused, naming both; a recording that names a starting snapshot
  replays only from that snapshot (`design-snapshot.md` §11.3); changing
  any one field of any one REPLY makes replay report that record and
  field; a pause request replays as recorded; the posted-to-synchronous
  transform of section 5.3 holds on a recorded stream and leaves the
  machine as the posted writes did; replay refuses what the funnel never
  writes (section 5.3, *What replay refuses*).
- **`cm2-emu config`.** For each test configuration
  `tests/data/NAME.conf` the output is a golden file,
  `tests/data/NAME.config-out`, which the launcher's tests read too
  (below); its first line is `cm2-config 2`; the `key` lines are the
  configuration's canonical text; the window, the mask and the quantum
  equal the cost model's and the configuration's, and no line names an
  instruction time; the same configuration given as `-s`
  flags, in the file's order and shuffled, prints the same bytes; `-c`
  with `-s` is a usage error; a malformed setting (no `=`, an empty key
  or value, a blank, a `#` anywhere, 257 bytes) and a repeated one are
  refused, naming the setting's position and key; a configuration the
  parser refuses prints nothing on standard output and exits 1.
- **Configuration syntax.** The parser's syntax layer, which reads a
  file's lines into entries before any key is known, gives every case of
  `tests/data/config-syntax/` the outcome the case names: the entries as
  line number, key and value, or the line and the rule's name. The
  launcher's reader runs the same cases (below), so the two readers of
  the syntax cannot drift apart (section 5.7).
- **Process.** `serve` refuses to start when descriptor 3 or 4, or with
  `-P` the descriptor it names, is closed or is not a stream socket;
  SIGTERM ends it as the signal's default action does; it exits 0 after
  EXIT and 1 otherwise.
- **Include rule** of invariant I4.

**The launcher, in Ruby.** Each test runs the library's functions
directly, or the launcher against a fake `cm2-emu` and a fake QEMU:
small Ruby programs that the tests name through `CM2_EMU` and `-q`,
which speak the vme-remote protocol, the control channel and QMP from a
script.

- **Vector and identity.** The identity form differs from the launch
  form only by substitutions; run options never enter it; every file
  part is hashed, and the path hashed is the absolute, link-free path
  QEMU gets, also when the caller names it through a relative path or a
  symbolic link; a run directory and an image path containing commas
  launch, with the commas doubled, and leave the identity unchanged;
  `qemu-img` gets absolute paths, and an overlay is created with no
  backing path and the size from the image's header, and passes the
  image header check; no node in the vector says `backing=null`, the
  image's node and a blank disk's name no backing and the overlay's
  names the `base` node; a session's `disk.qcow2` whose header names a
  backing file is refused at launch; the vector names no console log,
  and names QEMU's log only with `-l`; the QMP pair, `-S` and
  `-incoming defer` appear exactly as section 7.4 gives them; the NVRAM
  script is in the machine list exactly when the firmware's entry says
  the firmware lacks the node; an unknown firmware is refused, naming
  its hash; over-long socket paths and a run directory holding a `%` are
  refused; QEMU's environment is exactly the fixed one; the machine
  list's `-machine`, `-cpu` and `-m` come from the launcher
  configuration's `frontend.` keys through the table of machines, `-E`
  from the entry's period and the `-icount` shift from its instruction
  time (section 5.7), `-cpu TI-SuperSparc-II` and `shift=6` for
  `ss-600mp`; the shift's function gives 0 and 10 for 1 and 1,024 ns
  and refuses 0, 3 and 2,048 ns, naming the value.
- **The table of machines.** Every entry's instruction time is 2^N ns
  with N from 0 to 10 and its CPU name holds only letters, digits and
  hyphens, so every entry renders a vector QEMU accepts (section 5.7).
- **Launcher configuration.** The reader's syntax layer gives every case
  of the shared corpus `tests/data/config-syntax/` the outcome the case
  names, as the C parser's does (below); the corpus covers each rule of
  the syntax, a comment after a value and a comment line among them, and
  the test fails when a rule has no case. Each `frontend.` key's rule
  holds, with values inside and outside it: a machine and a memory size
  the table of machines lacks are refused, and the two keys accept
  exactly what the table holds; the host names `a`, `cmfe`, `cm-2` and
  one of 63 characters pass, and the empty name, one of 64 characters,
  `2cm`, `cm-`, `-cm`, `CMFE`, `cm.fe` and `cm_fe` are refused, naming
  the rule, and `nil`, `t`, `host`, `localhost` and `loghost` are
  refused as reserved names, while `hosts` and `localhost2` pass; 59,
  60, 43,200 and 43,201 for the time-report interval; a
  `frontend.bus-timer-ns` line is an unknown key. A missing, repeated or
  unknown key and a `machine.` key that is not a name are refused,
  naming the line; the `-s` flags follow the `machine.` lines in the
  file's order; every shipped file passes the reader and
  `cm2-emu config`; and with the real machine (*The real machine*,
  below) the hash in `ready` is the one `cm2-emu config` printed for the
  same flags (invariant I15).
- **Spawning.** A helper program, built with the suite and spawned in
  QEMU's place and then in `cm2-emu`'s, reports its descriptors, its
  signal mask, its dispositions and its process group: in QEMU's place 0
  to 3, 4 for a session and 5 with the QMP pair, and no others; in the
  machine's place 0 to 4, and 5 with `-P`, and no others; in the
  viewer's place 0 to 4 and no others, with an environment of exactly
  `LC_ALL=C`; an empty mask and default dispositions in each, also when
  the launcher itself was started with SIGCHLD ignored or with SIGTERM
  blocked; for a run without `-i` a process group of its own, and for an
  interactive run the launcher's.
- **The loop.** With the fakes: a first SIGINT sends `end` and SIGTERM
  to QEMU, and the run ends `interrupted` with `clock-end clean` once
  the fake QEMU sends BYE; a second SIGINT sends SIGKILL to both fakes
  when they ignore the first; a fake machine that exits without `ended`
  or `end` gives the immediate notice, waits for QEMU, and ends
  `machine-lost`; an `ended stop` while the fake QEMU runs on prints the
  notice at once, and a fake machine that fails before `ready` gives
  `launch-failed` at once, with no QEMU spawned and SIGINT still acted
  on; a fake QEMU that exits before HELLO gives `launch-failed` with the
  last lines of `qemu.err`; a fake machine whose first line is not
  `cm2-control 1`, or that reports another configuration hash than
  `cm2-emu config` printed, ends the run before QEMU starts; each
  malformed report kills the fake machine and ends `machine-lost`, with
  exit status 1 also when the machine reported `ended exit` before the
  bad line; the warnings arrive on standard error after both fakes have
  been reaped, unquoted, and a 65th is out of place; a launcher whose
  standard error is a closed pipe runs to the end and writes its result;
  a fake QEMU that exits before HELLO leaves an existing session's file
  byte for byte as it was and removes a session the run was creating; a
  `time` whose NS is not above the last is
  out of place; the report table's keys equal the protocol's report
  words when the module loads; once a fake is reaped, a signal to the
  launcher sends it nothing; a fake machine that writes `time` reports
  without pause still has a SIGINT acted on at once. A run that ends
  before QEMU's spawn ends `launch-failed` and removes the session it
  was creating, whether a malformed report came in `ready`'s write or a
  `ready` read after a first SIGINT was followed by a second; a `time`
  report in the write of a refused `ready` leaves an existing session's
  file byte for byte as it was. A run directory refused as not empty
  keeps its files and gets no result file; a session `lock` that is a
  symbolic link is refused. A launcher error in every read of the
  reports before QEMU's spawn, a second one while serving, and one
  inside step 12 each still write the result, leave the session as its
  rules say and reap every child, the last exiting 1; a rule-4 rewrite
  whose `rename` fails and a result file that cannot be linked are each
  reported as a launcher error, run every other part of step 12, and
  exit 1; a new session's disk is flushed before its file is written,
  and its parent directory after it takes its name; a lost machine's
  message quotes `machine.err`'s last line exactly, escaped. The time
  reports raise the session's H by rule 3, and a SIGKILL of the launcher
  after a report leaves that H in the session file. Fifty `time` reports
  in one write, which one pass reads, rewrite the session file once, as
  the flush log counts, to the last report's H, and when a second
  launcher error abandons the loop inside that pass, step 12 still
  writes the H of the last report read. A rewrite of the session
  file that fails at a `time` report, made by a stand-in for the rename
  that raises `Errno::ENOSPC`, ends the run as the first signal does:
  the fakes get `end` and SIGTERM, the file holds the H of the rewrite
  before, the result's `message` names the failed rewrite, and no later
  report changes the file. A first SIGINT while the fake machine floods
  the channel with `time` reports is acted on within a pass, and the run
  ends `interrupted`. A `time` report written while the launcher
  copies a paired snapshot's parts raises H within one piece of the copy
  (`design-snapshot.md` §11.4).
- **The viewer.** With stand-in viewers, small Ruby programs named in the
  viewer's place: a valid URL line is printed and written to `panel.url`
  before QEMU is spawned; a malformed line, a second line, more than 128
  bytes, an exit before the line and silence past a shortened limit each
  end the run `launch-failed` before QEMU starts, with the viewer killed
  if it lives and reaped, and the machine sent `end`; a fake machine
  that fails before HELLO, so that the viewer exits 1 for want of it,
  gives the machine's failure as the run's, also when the stand-in's
  exit is reaped before the control channel's end is read; a
  `machine.err` that cannot be opened leaves no viewer behind; a viewer
  that exits during the run gives `panel lost` while the run goes on;
  one that exits 0 gives `panel ok` whether it is reaped before or after
  the machine; one that exits 1 at the end gives `panel lost`; one that
  ignores end of file gets SIGTERM 2 s after the end wait begins and
  SIGKILL 2 s later, and gives `panel killed`; one that reports only
  after the machine has been reaped is not hurried, its end wait
  beginning at the report; a second SIGINT sends it SIGKILL with the
  other children (`design-panel.md` §§6.9, 11.5).
- **Ending the run.** After a first SIGINT, a `paused` and a `checked`
  that the fake machine writes before it reads `end` are dropped: no
  attempt begins, the fake machine is not killed, and the
  result holds its `ended interrupted`, its warnings and `end`'s words.
  SIGQUIT, SIGHUP and SIGTERM each act as SIGINT. A control channel
  whose write fails with `EPIPE` or whose read fails with `ECONNRESET`,
  each made by a stand-in for the socket, ends the channel as end of
  file does. The launcher run in a forked process with one of its
  methods made to raise: before QEMU's spawn, the run ends
  `launch-failed` with the exception in the result's `message`; after
  it, the fakes get `end` and SIGTERM and the run ends from `ended`,
  with the exception in `message`; a second raise sends SIGKILL to both
  fakes, reaps them and exits 1.
- **Before the loop.** A fake `qemu-img` that hangs: SIGINT sends it
  SIGTERM and ends the run `launch-failed` at once, naming the signal,
  and a second SIGINT sends SIGKILL to one that ignores SIGTERM; a
  SIGINT while the launcher hashes a large image ends the run within one
  piece of the hash. A QEMU binary that cannot be executed: a session
  the run created is removed, and an existing session's file is byte for
  byte as before. A failed batch run leaves its run directory with its
  logs and its result file and without `overlay.qcow2`. The function
  that runs a short-lived child kills and reaps it when reading its
  output raises; the signal queue loses no signal that comes while the
  loop takes it, which a hook standing for the handler shows; and the
  one spawn function refuses a redirect to a path other than
  `/dev/null`.
- **The real machine.** The launcher runs the `cm2-emu` the suite
  built, named through `CM2_EMU`, with the fake QEMU, on a test
  configuration: a run that the fake QEMU ends with BYE ends `exit` with
  `clock-end clean`, the result's `final-ns` being the clock of the
  fake's BYE and its `control-store` the same in two such runs; a run
  interrupted by SIGINT ends `interrupted`; and a run with `-O` takes a
  paired snapshot at SIGUSR1, the fake QEMU stopping at the PAUSE and
  answering QMP, whose machine half has the digest the real machine
  reported. This test pins the control channel from both ends; the fake
  QEMU's HELLO reports the rate of the vector's `-icount` shift, and the
  run's recording header holds it, 64.
- **Session lock.** A second run on a locked session is refused; the lock
  survives the death of the launcher while a child holding descriptor 4
  lives, and is free once both are gone, as host measurements §10 found
  on the primary host; the helper spawned in the machine's place
  (*Spawning*) never holds it.
- **`cm2-emu config`'s output.** The launcher's parser reads every
  golden file of the C test, `tests/data/NAME.config-out`, and gives the
  window, the mask, the quantum and the key lines that file holds, so
  the two programs cannot drift apart; a file with a line out of order,
  an unknown line, such as version 1's `instruction-ns`, or another
  version is refused.
- **Guest configuration.** Golden files for each test configuration,
  `tests/data/guest-config/NAME/`, the first target machine's among them
  (they contain only facts written by cm2), generated from the parsed
  `NAME.config-out` files; the hash changes with every key the files
  depend on and with the host name, and not with a key they do not
  depend on; every key that
  `cm2-emu config` prints for the test configurations has a table
  entry, and a key name the table lacks is refused, naming it;
  `febi-vme-base 0` is refused; the files hold no comment line but the
  base configuration's interpreter line.
- **Manifest and session parsers,** valid and invalid cases, with
  property tests over random and mutated files (section 11.6); a
  manifest whose tag does not verify is refused before any other key is
  used; a tag computed without the label, or over a snapshot's label,
  does not verify.
- **Input funnel.** `Files.open_input` refuses a FIFO with no writer at
  once, without blocking, and refuses a directory, `/dev/null`, a file
  one byte over `max_bytes` and, with `nofollow: true`, a symbolic link,
  each naming the path and the rule before any byte is read; a regular
  file within the limit is yielded with its `stat`, and closed after the
  block, also when the block raises. `Files.create_exclusive` refuses a
  file that exists and a symbolic link; `Files.publish` refuses, at
  `link`, a name that exists when it may not replace it, leaves the
  target when its `rename` fails, and leaves no temporary file either
  way; the durable flush has written Ruby's buffer by the time it
  returns. The source tests find every form of an open and of a
  subprocess they must refuse, with and without parentheses or a block,
  `self.open`, `File.copy_stream`, `Digest::SHA256.file`, `FileUtils.cp`,
  `Pathname`, `PTY.spawn`, `Tempfile.new`, `JSON.load_file` and
  `Dir.glob` among them, and pass the library's own calls and the
  methods on the lists. A FIFO
  in place of the manifest, the session file, the image and a paired
  snapshot refuses the launch at once. The source tests of section 10.4
  find no other file of the library that opens a path, and none but
  `child.rb` that starts a process. Opening a busy session leaves no
  descriptor open; undoing a created session that has taken its name
  removes it under a fresh temporary name with its lock held, which
  release closes last; an undo whose rename fails raises and leaves the
  session whole under its name, and one whose removal fails raises.
  `run_short` refuses a caller's descriptor 0 to 2, and leaves no
  descriptor open when its second pipe cannot be made.
- **Report reader.** Every report's grammar, valid and invalid cases;
  `\x6eone` reads as the text `none` and `none` as no value; a backslash
  not followed by `x` and two lowercase hexadecimal digits is refused.
  Each place rule of section 6.8, from report and request sequences
  alone: `paused` with no `pause` outstanding, `checked` with no `check`
  outstanding and anything but `warning` and `end` after `ended` are out
  of place, as are a second `end`, a `warning` after `end` and an `end`
  whose clock is `clean` without BYE's time; after `end` has been sent,
  a `paused` or `checked` in its place is dropped and one out of its
  place is still refused. A malformed line followed, in the same
  write, by `ended exit` and a clean `end` leaves neither taken, and a
  closed channel reads nothing more. A burst of reports longer than the
  buffer is read through the one 2,048-byte buffer, one read per call,
  each report whole. Each grammar case comes where its word is in its
  place, so the refusal is the grammar's.
- **Session import.** A three-level chain with an absolute and a
  relative backing name is copied, the command prints every file of it
  first, and each keeps its contents and modification time; the source's
  mode is as before. A relative name is resolved against the directory
  of the name the walk reached its image by, a symbolic link's rather
  than its target's, and a colon after a slash is part of a plain path.
  Refused before any copy, each naming its level and leaving nothing in
  the session's place: an external data file in the source and two
  levels down, a raw file as a backing file, a backing format other than
  qcow2, a `json:` name and a protocol name, a loop, also through a hard
  link and an image that backs itself, 17 images where 16 pass, a missing
  file, a FIFO, and a device node, which is never opened. The layer check
  refuses each bound it applies: the version, cluster bits, a header
  longer than its cluster, the backing name's offset, size, end and NUL,
  unknown incompatible bits, an oversized extension or backing format,
  and an extension cut by the backing name; it accepts a version 2 layer,
  whose extensions from byte 72 it reads as extensions, not feature
  bits, and the header check of a disk QEMU is given still refuses
  version 2. The copy is flushed before the session file is written, and
  the parent directory after the rename; an unexpected error is one
  escaped launcher-error line and exit status 1. `qemu-img` is given the
  chain only as nested qcow2 nodes ending in backing null, each file a
  `/dev/fd/N` the walk keeps open at offset 0 and closes afterwards,
  also after a refusal, and the chain must end where the headers do (a
  stand-in `qemu-img` refuses any other form and logs every run, so a
  refused chain shows it never ran); a SIGINT during the copy ends
  `qemu-img` and the import and leaves nothing behind. With the real
  `qemu-img` of a cm2-qemu installation, a chain whose three levels each
  hold only their own data, the lower two qcow2 version 2, is copied
  into a disk holding all of it; the session has the clock given,
  `image-dir none`, and a run on it starts at that clock; a clock before
  the front-end epoch, a session that exists and a failed copy are
  refused, the last removing the temporary directory.
- **`cm2-launcher replay`.** `cm2-emu replay`'s arguments end with `--` and
  the operands, so a recording whose name begins with `-` stays an
  operand; without `-c` they hold no `-s` flag, and with it one per
  `machine.` line; SIGINT sends the child SIGTERM and a second SIGKILL;
  a paired operand tagged under another user's key, or with its tag
  bytes zeroed, replays when its header's structure and its machine
  half's hash check, with the notice that the tag was not checked,
  while a header that breaks a field's rule and a machine half whose
  hash differs are refused; the temporary copy of a paired operand's
  machine half is gone after a normal exit, a refused hash and an
  interrupt; with `-P` the stand-in viewer's URL is printed and the
  viewer is reaped after the replay exits.
- **Image header.** A header written by `qemu-img create -f qcow2` and by
  `qemu-img convert -O qcow2` passes; each rule refuses its own case: a
  wrong magic, version 2, a header shorter than 104 bytes or a file
  shorter than its header, a backing-file offset or size other than zero,
  and each incompatible feature bit, bit 2 included; an image created
  with an external data file is refused. The headers are fixtures written
  once with `qemu-img` and committed, so the test needs no QEMU.
- **Key.** `cm2-launcher image-seal`, a run with `-O` and the builder's
  first step create a missing key; a launch with no key, and any use of a
  key that another user can read or write, fails with the diagnostic of
  section 9.1; under the key bytes 0x00 to 0x1f, the tags of `abc` under each
  label equal the vectors that `design-snapshot.md` §11.2 records from
  OpenSSL's command (reproduced in Ruby, host measurements §10), and a tag
  that differs in its last byte is refused.
- **Clock lineage.** Rules 1 to 7 of section 6.7 with the worked example's
  numbers; a clean end only with a clean clock in `end`; the
  blank-disk epoch; the rendering of B as an ISO date, at the epoch and
  near 2038; H capped at 2^31 − 1 and a run refused at the limit; a
  clean `end` whose clock would take H to 2^31 − 1 ends the clock
  uncleanly, with the diagnostic naming the limit, and one a second
  earlier does not (rule 4).
- **Result file.** Each row of section 5.5's table for `end`, with and
  without `ended` and `end`, gives the values of section 5.5; free text
  is escaped; the exit status follows from the three values; `network`
  reads `user` with `-N` and `none` without.
- **Guest network.** None of these needs an X server or QEMU. With `-N`
  the run list holds the one `-nic user,...` part of section 6.14, and
  without it no `-nic` part; the machine list holds none either way;
  the identity forms with and without `-N` are equal; the generated
  `/etc/hosts` gives the guest's name an address inside the `-nic`
  part's `net=`, other than the network's .2 and .3, and gives `host`
  the part's `host=` address; `-O` with `-N` is refused, by
  `cm2-launcher run` and by `cm2-launcher restore`, before anything is
  spawned, while `cm2-launcher restore -N` without `-O` is accepted; the
  launcher prints the notice of section 6.14 exactly when `-N` is given.
  The guest configuration's golden files hold `hostname`, `hosts` and
  `netmasks`, and their hash is the same for a run with `-N` and one without
  (invariant I16).
- **Paired snapshots.** The attempt's table, the drain rule and the
  joining, against the fakes (`design-snapshot.md` §11.4).
- **Installation.** `make install` into a staging `DESTDIR`, under umask
  077, writes exactly the layout of section 7.7, with its modes, its
  directories 0755 and its relative links, refuses a relative `PREFIX`
  and a build other than the default, and installs again over itself. No
  installed file names the build tree, and every one but the native
  tools, Markdown and three.js is ASCII. The installed commands, run
  with none of cm2's variables set, print their usage, `cm2-fetch -L`
  lists the media, `cm2-xchg` packs and unpacks a file, and
  `cm2-launcher run -c cm2-8k` and `cm2-mkimage -c cm2-8k` read the
  shipped configuration and find the installed `cm2-emu`, from `PATH`
  and, with the installed `bin` off it, beside the tools. `make
  uninstall` removes everything of cm2's and keeps another program's
  file in `bin`. The library's own rules, the installed copy told by its
  revision file, a bare name told from a path by its characters, and the
  order of `cm2-emu`'s lookup, are tested directly.

### 11.3 Firmware-level end-to-end tests

`make check-frontend-fw` needs cm2-qemu but no proprietary input, and is
skipped with a message when `CM2_QEMU` is unset. Each test runs
`cm2-launcher run -f -B 64 -c CONFIG -S DIR` on a fresh session directory,
so QEMU starts from the launcher's vector with a blank disk and stops at
the OpenBIOS prompt; it maps VME space from Forth (`ff800000 d fe000000 1000
map-pages`, as measured in research survey §12), and exercises cm2's
FEBI model, with a test configuration, through the whole path
(interface, bus, vme-remote, felink, session, funnel) and the launcher:

- `fw-read`: register reads return the FEBI model's values, and
  consecutive reads are spaced by the Forth loop's instruction time.
- `fw-stall`: with HBUS enabled, time-limit code 0 (CSR bits 3:0) and
  the bus-error-on-timeout bit (CSR bit 16) set, a D32 read of the HBUS
  no-op register (offset 0x2C00) ends in BERR at H = T + 12,800 ns and
  delays the CPU by exactly that stall (`design-febi.md` §6.3, §11.4;
  `design-timing.md` §6.10).
- `fw-timeout`: a read outside every window faults after the bus timer's
  204.8 us of virtual time.
- `fw-febi-timeout`: with HBUS enabled and time-limit code 15, whose
  limit equals the bus timer's deadline (H = D), a D32 read of the HBUS
  no-op register ends in TIMEOUT exactly 204,800 ns after its stamp, and
  the CPU takes a data fault. It runs with CSR bit 16 clear and set, and
  the master's expiry wins both (`design-febi.md` §6.1, §6.3, §11.4;
  `design-timing.md` §6.10).
- `fw-async`: a write outside every window sets VFSR's TO and ERR bits,
  VFAR, and the V bit of the system interrupt pending register; writing
  VFSR clears them.
- `fw-iack`: with a FEBI interrupt requested, the interrupt pending
  register shows VME level 3, and a read of the vector register for level
  3 returns the unit's vector.
- `fw-disconnect`: a trace allowance, set with `-M trace-bytes=N`, that
  runs out at a chosen access forces a modeled stop there; from then on
  reads return the disconnected image's values (section 5.2), writes
  complete, no VME level is asserted, and `quit` at the monitor makes
  QEMU send BYE; the result file reads `end stop` and `clock-end clean`.
- `fw-detach`: `cm2-emu` is sent SIGKILL at the prompt; QEMU logs one
  detach message, reads return the same image values, the firmware keeps
  running, and after `quit` the result file reads `end machine-lost`.
- `fw-interrupt`: SIGTERM to the launcher at the prompt sends `end` to the
  machine and SIGTERM to QEMU; the result file reads `end interrupted` and
  `clock-end clean`, and the recording ends with END INTERRUPTED.
- `fw-replay`: each test's recording replays without divergence, but
  `fw-detach`'s, which ends without END and is reported truncated. These
  recordings hold no Thinking Machines data and are committed as fixtures.

### 11.4 Guest scenarios

`make check-frontend` needs the user's media and an image built from them,
and is skipped with a message when they are absent; its results go to a
gitignored output directory (design §2.3). Every scenario records its run and
replays the recording.

| Scenario | Checks |
|---|---|
| `boot` | multi-user boot; one attach line per unit; login; halt; the result file reads `end exit`, `qemu-status exit 0` and `machine-status exit 0` |
| `devices` | `/dev/cm` nodes with major 110 and the minors `MAKEDEV.cm` assigns (research survey §10) |
| `cmlist` | the configured machine is listed |
| `base-programs` | each of the recipe's base programs (section 6.9) is in the runtime tree with the recipe's size and mode, and the tree's links reach it; `cm-config-lookup`, given each key of the generated base configuration, prints its value byte for byte, the longest, `ONLINE-MANPAGE-DIRS`, included, because the program's line buffer has a size no source states (*inference* from its strings, manual §16.6, which this checks) |
| `coldboot-download` | `cmattach` cold boots the configured machine, and the control store that `coldboot-paris` downloads equals what `cm2-emu boot` loads for the same FPU configuration: each digest of the result file's `control-store`, one per sequencer, equals the hash of `cm2-emu boot -D 15`'s load when cold boot completes, since its last step rewrites address 13 to enter the dispatch cycle at 15 (manual §16.4), and of plain `cm2-emu boot`'s load when it stops before that step (plan gate G2a). The scenario checks the download alone, so it passes whether cold boot then completes or ends in a modeled stop; it fails on a protocol error, a lost channel, a timeout report, or a stop before the download is complete, which leaves another hash |
| `coldboot` | `cmattach` cold boots the configured machine: `coldboot-paris` finishes with no modeled stop and no timeout report and reports the configured SPRINT revision and FPUs, the control store passes `coldboot-download`'s check, and `cmattach` then runs a statically linked program from the runtime to completion (plan gate G2b) |
| `coldboot-64k` | on the machine of 65,536 processors, four sequencers and one FEBI unit, whose generated files give four `:sizes` entries of 16,384 (section 6.9), `cmattach -p64k` attaches all four sequencers and cold boots them, as `coldboot` requires, and prints "Attached to 65536 CM2 processors on sequencers 0-3, microcode version 6104", a line without a final period. A plain `cmattach` would attach sequencer 3 alone, 16,384 processors, so the scenario names the size (`design-partitions.md` §6.14, §7.7; research survey §52, findings 7 to 9) |
| `coldboot-lisp` | with the user's `starlisp` band on an exchange disk, in a single-user run on the machine of 8,192 processors: `(*lisp)`, `(cm:attach)` and `(*cold-boot)`, then, with no second call of ROUTER-INIT-CODE, the reversal of the processor address through `*pset :no-collisions` into a pvar `r` gives 8191, 8190, 8091 and 0 at processors 0, 1, 100 and 8,191, a `*sum` of `r` of 33550336, and no processor whose `r` differs from 8,191 minus its address, the results of research survey §63's runs W8 and N6. At 16 ns the send never returns (run B there), so the scenario pins the front end's rate against TMC's Lisp cold boot (section 5.7; decision M24) |
| `xchg` | a tree of directories and files goes in with `tar xmf` and comes back out, written by SunOS's `tar`, with the same paths and contents; every file's time inside the guest is its time of extraction |
| `repeat` | two runs of `boot` make the same accesses in the same order with the same values, time stamps aside (research survey §10) |
| `stop` | below |
| `detach` | below |
| `clock` | a session's second run sees a later date than any file of its first; after an unclean end, the third still does; after the image build, the guest's date lies between B and the build's final clock |
| `interactive` | `cm2-launcher run -i -S` driven through a pseudo-terminal (Ruby's `PTY`): the session is created from the image, the console reaches the terminal, Ctrl-C reaches the guest, and `halt` ends the run with result `exit` |
| `network` | in a single-user run with `-N`: `ifconfig le0` shows 10.0.2.15, and the kernel prints the Ethernet address it prints without `-N`; the harness listens on a free TCP port P of 127.0.0.1 and, 10 s of host time after the one client connects (*labelled choice*: the guest waits idle for data while its clock runs, section 6.14, *Determinism*), sends it a line of random text, and SunOS's `telnet host P` prints that line; the result file reads `network user`. In a run without `-N` the harness keeps a listener open on a free port Q with a fresh line: `telnet host Q < /dev/null` fails, printing `telnet: connect:` and a reason, the listener accepts no connection, and `telnet` returns to the shell within 120 s of host time (*labelled choice*), where `echo` prints a fresh token, so the shell answers. Its input is /dev/null because SunOS's telnet, once its connection has failed, reads commands at its own prompt (`telnet>`, shown as the path it was invoked by) until end of file (`historical/qemu/runs/network-1`). A paired snapshot that a run without `-N` took, restored with `cm2-launcher restore -N`, makes the same connection (invariant I16) |
| `x11` | only when `CM2_TEST_X11_DISPLAY` names the display number D of an X server on the host that listens on TCP and admits 127.0.0.1 (section 6.14), and skipped with a message otherwise: in a single-user run with `-N`, OpenWindows 3's `xdpyinfo -display host:D`, run with `LD_LIBRARY_PATH=/usr/openwin/lib`, exits 0 and prints its `vendor string:` line |

**`network` and `x11`** need no Thinking Machines program and no cold
boot. `network` needs nothing beyond the image, and its own listener
stands in for an X server. `x11` uses the X client that SunOS's full
installation brings: the CD's OpenWindows user archive holds
`openwin/bin/xdpyinfo` [SUNOS414-CD], and a disk installed by
research-methods §6.1 holds OpenWindows's `/usr/openwin/lib/libX11`
(run record, run `r4d`), so *by inference* the image builder's
installation, the same one, holds both. It settles the host settings
that section 6.14 asks of the X server, but not that the server offers
the visual a program needs. The acceptance check for the programs the
guest network exists for is manual: `julia.cs` and one of *Lisp's
graphics demos draw their pictures on XQuartz set up as the user-facing
documentation says.

**`stop` and `detach`** confirm that the guest survives the end of the
exchange (invariant I10), which until they pass is an inference that
nothing may rely on. Both run on a session while `cmattach` holds the
machine and `coldboot-paris` is downloading, so they need no more of the
machine model than `coldboot-download` does:

1. Log in, `exec /bin/sh`, write a marker file and `sync`.
2. Start `cmattach` with a cold boot in the background, its output going
   to a file, and wait until the recording shows the download's UCCSA
   writes.
3. End the exchange. In `stop`, the run's `-M trace-bytes=N` sets a
   trace allowance that the download's records exhaust, so the funnel
   ends the run with a modeled stop and the machine replies DISCONNECT;
   the sequencer is halted during the download, so a microcycle limit
   would not do. In `detach`, the harness sends SIGKILL to the process
   that `RUN/machine.pid` names, while the launcher, its parent, has not
   reaped it (section 5.5).
4. For at least 10 s of host time and two of the driver's 1.28 s
   background periods of virtual time, the console shows no panic, no
   `trap` and no `BAD TRAP`, and the shell answers `echo` within 10 s.
5. The CM programs end: `cmattach` exits with a failure status, and its
   output names a failed or disconnected machine rather than hanging; the
   console may show the driver's report that the CM is powered off or
   disconnected [ARC611 `sys/cm.c`].
6. `ls` shows the marker file; `sync; sync; halt` reaches the firmware
   prompt; `quit` at the monitor ends QEMU with status 0.
7. In `stop`: the result file reads `end stop` and `clock-end clean`, and
   the launcher exits 1; the recording ends with END STOP and replays. In
   `detach`: QEMU's standard error has one detach line naming end of file;
   the result file reads `end machine-lost` and `clock-end unclean`; the
   recording ends without END, and replay reports it truncated after its
   last complete record, with no divergence before; the session's next
   run prints the unclean-end notice and boots with `fsck` reporting every
   file system clean.

If step 4 or 5 fails, the disconnected image's values are the place to
look; `design-febi.md` owns them, and they can change without a protocol
change.

**Scenarios that time the CM against the guest's clock**, such as a
check of the CM clock speed that programs print on attaching, start
after the guest's first clock resynchronization and its adjustment, or
run on an image that sets SunOS's `_dosynctodr` to 0. Under the
launcher's `-rtc ...,clock=vm` the time-of-day chip keeps virtual time,
and SunOS 4.1.4's first resynchronization after boot runs the kernel
clock 10% fast to catch up with it, so a calibration in that window
reads 6.50 MHz for a 7 MHz count. Counted from the start of the
kernel, the adjustment ends by 40 s at worst: the first pass at 30 s,
then up to 10 s for an error just under 1 s (research survey §54; that
the first pass is the only adjustment is an inference).

### 11.5 cm2-qemu tests

The upstream changes carry QEMU qtests built on `vme-testdev`: the decode
of every row of section 6.2's tables, including the A16 and A24
boundaries; 4-byte accesses refused in the 16-bit spaces; overlapping and
reserved-modifier windows refused at realize (qtests that need a refusal
spawn their own QEMU); timeouts completing one
period after the start; `advance` called on every slave before every
cycle and every reset; the acknowledge daisy chain in slot order with two
test slaves; wired-OR levels; bus reset in slot order; VFSR and VFAR
capture, ME, clearing on write, and the level-15 source; a VFSR read
waiting for the write buffer; the vector registers' address-bit-0 rule;
qtest's own accesses making cycles, as section 6.2's qtest rule says;
`vme-time-limit`, which steps the clock to the bus's time limit, after
which an access ends at once in a bus error that calls no test slave and
a bus reset reaches none (section 6.1, *Time limit*); and `device_add`
and `device_del` on the VME bus refused, because the bus has no hot-plug
handler.

The hold tests need a running CPU, so they boot OpenBIOS and run Forth
loops against a `vme-testdev` with a completion delay:

- `hold-gap`: each gap is the delay plus the loop's instruction time,
  exactly;
- `hold-cont`: 1,000 `stop` and `cont` pairs at random host times during
  a loop of delayed reads, run with `-icount sleep=on` so that a hold
  takes host time and most stops land inside one. The bus timer caps a
  hold at 204,800 ns, so research survey §12's two-second hold cannot
  occur and many short holds take its place. No gap between reads is
  shorter than the loop's instruction time, measured on a slave without
  delay: a CPU released early would start its next read before the
  completion. That no cycle starts while the VM is stopped needs no check:
  the virtual clock, and with it every hold timer, stands still, and QEMU
  has paused the CPU;
- `hold-fault`: a read of an absent address; the trap handler's first
  instruction runs one timer period after the read starts;
- `vme-order`: a delayed write, then a read stamped at the write's
  completion;
- `hold-reset`: `system_reset` during a hold;
- `resume-callers`, a check of the source tree rather than of a run: it
  lists the callers of `cpu_resume()` and `resume_all_vcpus()`, every
  assignment to a CPU's `stop` or `stopped` field, and every call of
  `runstate_set()`, and fails if any list differs from the one recorded
  for the pinned release (section 6.3), so a resume written out by hand
  fails it as a new caller would, and so does a new way into the
  `running` state. Holds and the PAUSE rely on the first two lists, and
  the paired snapshot's check on the third (`design-snapshot.md` §6.3,
  fact 3).

`vme-master` checks invariant I13 on the same machine, with a test server
that logs every frame. DMA by the SCSI and Ethernet controllers through
an IOMMU mapping of the window, a page-table walk whose table lies in
the window, and the monitor's `x`, `xp` and `pmemsave` over the window
each end without a frame, and QEMU keeps running. Each master sees the
bus error in its own way: DMA reads deliver zeros; the walk ends in a
translation error at level 2, SFSR FT = 4 and L = 2, the SRMMU's fault
for a bus error while it reads a page table, at the level of the table
it was reading [S4MARCH §4.4.1, §4.4.3, §4.4.5]; `x` and `xp` print
"Cannot access memory" (QEMU `monitor/hmp-cmds.c:642-643, 647-649`); and
`pmemsave` writes zeros. The guest's own loads and stores through a
mapping of the window make their frames.

`vme-master-fetch` checks the guest's fetches: the guest jumps to an
instruction in the window. With a test server that completes the fetch at
its stamp, the instruction runs, one frame per execution. With one that
completes it later, the fetch frames repeat at that address and the guest
stays at the instruction, while QEMU keeps running and no instruction runs
before a completion (section 6.3; decision M10, section 17.2).

`vme-master-bypass` checks the bypass ASIs on the same machine: a store
and a load through ASI 0x2F reach the interface's control register at PA
0xF_DF01_0000, which reads back what was written, with VFSR clear; a
load and a store through ASI 0x2D in the window make one frame each; and
the interface refuses nothing.

`sparc-fault-status` checks the synchronous fault registers (section 15,
change 2) against a `vme-testdev` that answers one address with a bus
error. A load that no slave answers sets SFSR's TO bit and one that the
slave answers with a bus error sets BE, each with SFAR holding the
load's virtual address; a translation fault leaves the whole virtual
address in SFAR, not its page; and loads through the bypass ASI 0x2D set
TO and BE the same way, with SFAR holding the address operand, PA<31:0>
(section 6.2).

vme-remote's upstream qtest, `tests/qtest/vme-remote-test.c` in commit 7,
runs the SS-600MP machine under the qtest accelerator against a server
of its own, which runs on a thread of the test and serves a socket
character device on a UNIX socket path, as QEMU's vhost-user test runs
its back end (QEMU `tests/qtest/vhost-user-test.c`); the server must
answer while the test's main thread waits for QEMU. It covers HELLO and
its refusals, status 1 and status 2 for each field; reads, writes and
IACKs from qtest's accesses to the window; yields from `clock_step`,
each one quantum after the last reply and none PAUSABLE (section 6.4,
*Yields*); DISCONNECT and the disconnected image; DETACH on an invalid
reply; the end of the time range, where with `quantum-ns` 2^60 a
`clock_step` to 2^62 brings the yields at 2^60, 2^61 and 3 x 2^60, after
which the device closes the connection without a frame (section 6.4,
*One send function*), and a window access, which now starts at the
limit, reaches no slave: the bus ends it in a bus error (section 6.1,
*Time limit*), so qtest reads 0; and BYE when QEMU
exits, which a clock stepped to 2^62 after a DISCONNECT leaves out
(section 6.4, *BYE*). It needs no CPU, no firmware and nothing of cm2.
The tests below need a running CPU or QEMU's monitor, or test what only
cm2's use needs, and use a small test server in cm2-qemu's test tree:

- `remote-refusal`: refusal at realize with `-smp 2`, without `-icount`,
  with `-icount shift=auto` (where `sleep` is on by default), with
  `-icount shift=auto,sleep=off`, which QEMU itself lets through
  (section 6.4, *Startup*), with `-icount shift=4,sleep=on`, with a
  character device that is not a socket, with a socket server that no
  client has connected to (`server=on,wait=off`), with a `base` that is
  not a multiple of 4 and with a `quantum-ns` above 2^60, each naming
  its reason and sending no frame. QEMU refuses a shift above 10 itself
  (QEMU `accel/tcg/icount-common.c:439-442`), so no command line reaches
  the device's bound of 1,024 ns, and the test does not try;
- `remote-hello-rules`: a HELLO_REPLY that breaks one of the
  specification's rules (the header, an unknown status, a `field` that
  names no HELLO field or is nonzero with status 0 or 1, a nonzero byte
  after `field` in a refusal, a minor above the device's, levels with
  bit 7, too many posting windows or image entries, a credit above
  65,535, posting under minor 0, a posting window outside the session's
  window or empty, a nonzero unused entry) fails realize with a message
  naming the rule, and QEMU exits after HELLO alone;
- `remote-hello-version`: HELLO's version string is `QEMU VERSION
  (cm2-qemu REVISION)`, REVISION being the one the installation's
  `REVISION` file records, and it equals what `-version` prints after
  `QEMU emulator version ` (section 7.4); the server checks in every run
  that the field is printable ASCII padded with NUL bytes
  (`vme-remote.rst` *HELLO*);
- `remote-hello-icount`: for each shift N from 0 to 10, QEMU started
  with `-icount shift=N,sleep=off` sends `instruction_ns` 2^N in HELLO,
  and that value is the rate of the clock that stamps its frames: in a
  Forth loop of reads in the window, the gap from each completion to the
  next read's stamp is the same whole number of instructions at every
  shift, that number times `instruction_ns`. A vme-remote whose value
  drifts from QEMU's instruction counting fails here, not as a refused
  session or a wrong clock (sections 5.2, 6.6);
- `remote-disconnect`: a DISCONNECT reply; later reads return the image's
  values, narrower reads the right bytes, writes complete, IACKs pass, and
  nothing but BYE is sent;
- `remote-invalid`: an invalid reply (bad magic, wrong sequence number,
  PAUSE on a reply to an ACCESS or to a yield without PAUSABLE); the
  device sends DETACH with the reason and serves the image;
- `remote-reply-rules`: a REPLY that breaks one of the specification's
  field rules (an unknown flag, PASS on a read, levels with bit 7 or with
  DISCONNECT, a credit above 65,535 or under minor 0, a nonzero reserved
  byte, a wrong length or type, read data wider than the access) detaches
  the device with reason 1, and the window then reads the image;
- `remote-deadline`: a completion past the stamp plus the bus timeout
  detaches with reason 3;
- `remote-eof`: the server closes inside a frame; between frames, where
  the main loop's hang-up watch closes the socket first and the close
  event ends the exchange at once; and during a run of posted writes, so
  that a write fails inside the device's own call. Each way the exchange
  ends without a frame, and QEMU goes on until `quit`, so a close event
  that called back into the character device, which would deadlock QEMU,
  fails the test. A listening socket character device that accepts a
  second client sends it no frame, and the window reads the image. A
  client with `reconnect-ms` never reaches an exchange: it connects only
  once the main loop runs, after realize has sent HELLO, so realize
  fails, which `remote-refusal` checks;
- `remote-advance`: with the bus kept busy by a `vme-testdev` cycle past
  the yield's time, a forwarded access is preceded by the yield, stamped
  at its time and without PAUSABLE;
- `remote-bye`: `quit`, SIGTERM and a guest power-off each send BYE with
  the clock, after `qemu_cleanup()` has removed QEMU's character
  devices, which the device's reference survives (section 6.4); with a
  server that stops reading and a socket filled by posted writes, `quit`
  still ends QEMU with status 0 and BYE is dropped;
- `remote-bye-bound`: 40 rounds at shift 10, each quitting after 1 to
  300 yields, a number drawn at random; every BYE lies within the bounds
  of `vme-remote.rst` *BYE*, and the test reports how many rounds' BYE
  was capped at the next yield's time, most of them (host measurements
  §14), so a device that sent its raw clock would fail it;
- `remote-pause`: a PAUSE on a reply to a pausable yield; no frame until
  `cont`, with a guest timer due soon after the yield, whose firing before
  the stop lands the test allows but does not require (the main loop
  dispatches the bottom half before it warps the clock, so the stop
  usually comes first, `util/main-loop.c:291-292, 603`); then the yields
  that fell due, each exactly one quantum after the last reply; a
  `system_reset` during the pause, whose RESET arrives at once, after
  the yields due by then, while the VM stays stopped; a `system_reset`
  sent while the server delays its PAUSE reply, which QEMU handles after
  the stop, so that the VM stays stopped and its RESET likewise arrives
  at once; and `quit` during the pause, which sends BYE;
- `remote-pause-hold`: with a 50 us quantum, a read of an absent address
  holds the CPU for the bus timeout, the yields that fall inside the hold
  arrive without PAUSABLE, and a PAUSE on the first yield after the hold
  stops the VM before the guest's next instruction;
- `remote-pause-reset`: the order of section 6.4 in which a reset
  overtakes a PAUSE, made with a second, test-only HMP monitor. With a
  quantum of a few instructions, each round (1) types `device_add
  nosuch` on monitor A and `system_reset` on monitor B, without their
  newlines, and waits for both echoes; (2) has the server hold its reply
  to a PAUSABLE yield; (3) sends A and B one more byte each that does
  not end the line, a space, because HMP reads one byte per pass of the
  main loop, and waits 10 to 20 ms, so that QEMU's main thread leaves
  its poll and waits for the BQL; (4) writes a newline to A and to B;
  and (5) has the server answer the held yield without PAUSE and PAUSE
  the first PAUSABLE yield after a random host delay of up to 0.5 ms.
  The main loop then reads both newlines in one pass: the failing
  `device_add` drains RCU (`system/qdev-monitor.c:1018-1029`), which
  releases the BQL, and `system_reset` requests a reset. When the PAUSE
  arrives during that wait, the reset ends the PAUSE: the due yields and
  the RESET follow at once, and the VM keeps running. A round in which
  the PAUSE lands outside the wait ends instead with the VM stopped, its
  RESET sent at once all the same. The test runs 200 rounds and fails if
  no round ends the first way, or if a guest access ever comes between a
  PAUSE reply and those frames;
- `remote-pause-stop`: the launcher's `stop` against the PAUSE's own
  (`design-snapshot.md` §6.3, *Why the attempt stops the VM itself*).
  (1) The server holds its PAUSE reply while the harness sends QMP `stop`,
  and the `stop`'s reply arrives only after the server has sent the PAUSE
  reply. (2) With `x-hold-pause-stop` on, the harness takes a PAUSE,
  sends `stop` and then `cont`, and only then sets the property off, so
  the bottom half runs after the attempt: the VM keeps running,
  `query-status` says `running`, and the server receives the yields that
  fell due, each one quantum after the last reply, and then the yields
  of a running guest. (3) The same with the property set off before
  `stop`: the bottom half stops the VM, and `stop` and `cont` leave it
  running;
- `remote-resume`: a QEMU started with `-S` and `-incoming defer` sends
  no frame, HELLO included, neither for its start-up reset nor for a
  `system_reset` sent before `migrate-incoming`; after
  `migrate-incoming` of a file that a QEMU with vme-remote migrated to
  during a PAUSE, and `cont`, it sends HELLO with RESUME and `start_ns`
  the PAUSE's time, and its first frames after HELLO_REPLY are the
  yields that fell due, each stamped at its own time. A file migrated
  without a PAUSE, and a `system_reset` between the load and `cont`,
  each make the device close the connection at `cont` without HELLO; a
  server that refuses RESUME makes it close after HELLO; in each the
  window then reads 0. A QEMU started without `-incoming` sends HELLO at
  realize and its start-up reset's RESET right after it;
- `remote-posting`: posting within windows and credit, under minor 1; a
  write outside the windows, a narrow write in a posting window and a
  write once the credit is spent go synchronously, and under minor 0
  nothing is posted;
- `remote-reset-levels`: levels the server requests in HELLO_REPLY and in
  the reply to the RESET at the start, and in the reply to the RESET
  after `system_reset`, are pending at the interrupt controller once the
  reset is over;
- `remote-loadvm`: `loadvm` of a snapshot taken while the device was
  attached and asserted a level, typed in a running and in a stopped VM:
  the server reads end of file with no frame after the load began, no
  RESET included; no level is pending at the interrupt controller once
  the restored VM has started; the window reads the image; and `quit`
  sends no BYE. A snapshot taken after a DISCONNECT, and a `loadvm` that
  fails after its reset, leave the same, and QEMU never aborts;
- `remote-time-limit`: QMP's `xen-save-devices-state`, more accesses, a
  stop and `xen-load-devices-state` turn the clock back under the
  exchange, and the next access closes the connection without a frame,
  with no bus abort, and the window then reads the image. The test skips
  on QEMU 11.1.2, which aborts in `yank_unregister_instance()` after
  `xen-load-devices-state` on this machine (cm2-qemu harness, measured);
- `remote-reply-delay`: a Forth workload that the firmware runs from its
  NVRAM,
  so that the run takes no console input, makes accesses in the window,
  idles through several yields and ends with a marker access. It runs
  twice against a server whose replies are a function of the frames alone:
  with prompt replies, and with replies to some accesses and some yields
  delayed by up to two seconds of host time while the harness sends
  `info status` to the monitor every 10 ms. The server's frame logs, stamps
  included, and the console transcripts, each up to the marker, are
  identical (invariant I12);
- `remote-monitor-ops`: on the same workload, `stop`, `system_reset`,
  `savevm` and `quit`, each issued while the server delays a reply to an
  access and, in a second run, a reply to a yield, take effect only after
  the reply, with no deadlock. After `stop` and `cont` the frame log and
  the transcript equal those of the undisturbed run; the reset's RESET
  follows the delayed reply; `savevm`'s `pre_save` hook finds the link
  free, and a `loadvm` of that snapshot closes the connection in its
  reset, without a frame (section 6.4, *Snapshots and loads*); after
  `quit`, BYE follows the reply;
- `rtc-migrate` (change 9): a qtest sets the M48T08's time through its
  registers and stops and restarts its clock, migrates to a file and
  loads the file into a second QEMU started with `-S` and `-incoming
  defer`, and reads the same time and the same stopped state there,
  under `clock=vm` and `clock=host`; with no time written, the migration
  carries no subsection.

**The firmware configurations.** The patched firmware's own tests: on
SS-600MP the `vme` node has the properties of section 7.5 and `disk` names
target 3 with an exchange disk at target 1; on SS-10 there is no `vme`
node; no absent SCSI target gets a node. Scenario `boot` and the
firmware-level tests of section 11.3 run under both configurations, with
one cm2-qemu installation each (section 7.4), so each configuration keeps
its coverage (decision M8, section 17.2).

### 11.6 Fuzzing, properties and differential tests

- `fuzz_felink` splits each input into two byte streams and feeds them
  to a small machine as QEMU's side of a session and as the control
  program's requests, interleaved at points the input chooses; the
  property is design §2.4's: only replies, reports, protocol errors and
  modeled stops, under AddressSanitizer and UndefinedBehaviorSanitizer.
- `fuzz_recording` covers the recording reader, the configuration text
  its header carries included, and `design-snapshot.md` §11.6 adds
  `fuzz_snapshot` for machine snapshots.
- `fuzz_config` drives the configuration parser through both forms: the
  input as a file, and the input cut at its NUL bytes into settings for
  `cm2_config_parse_settings()`. Beyond design §2.4's property, a
  configuration that parses renders a canonical text that parses back
  to an equal configuration with the same text (invariant I15).
- The launcher's parsers (the launcher configuration, the manifest, the
  session file, the qcow2 header, a paired snapshot's header,
  `cm2-emu`'s reports, the output of `cm2-emu config`, the viewer's URL
  line and QMP messages) have Ruby property tests over
  random inputs and over valid ones with bytes flipped, cut or appended:
  each parser accepts what its writer produces, and refuses everything
  else with a diagnostic, never an exception, within its size limit.
- The exchange-disk reader has property tests over random archives
  (random headers, `..` components, links, huge sizes, duplicate paths, a
  missing end block, a rewritten label): it never writes outside its
  temporary directory and never creates anything but regular files and
  directories. Fixed cases cover both header forms of section 5.6,
  including archives built in the pre-POSIX layout research survey §12
  measured, and the host writer's output read back by the reader. They are
  Ruby tests, not a fuzz target, because the reader is outside cm2
  (decision M9, section 17.2; design §2.4).
- The builder's readers of section 6.9 have Ruby tests over synthetic
  inputs, because the real archives are the user's media:
  - an archive one byte longer or shorter than its recorded size is
    refused before it is hashed;
  - a zip member whose inflated output would pass its expected size, or
    ends short of it, is refused;
  - a SIMH image of data records, tape marks and failed-read pairs splits
    to the expected bytes, with a zero block in each failed read's place;
  - an unpaired 0x0000FFFF word, a record length other than 512, an image
    that ends inside the tape file and an append past the expected length
    are each refused;
  - a tar walk stops with a diagnostic at a header that does not
    checksum, at a header or data extent that would cross the end of the
    file, at a lone zero block, at an unknown type, at a name field with
    no NUL, and at each malformed numeric field (no digit, a digit after
    the padding, no padding, a byte that is not an octal digit, a space or
    a NUL); it moves past a link header by 512 bytes whatever its size
    field says;
  - a listed member that is missing, present twice, of the wrong type or
    mode, sized differently from the recipe or with the wrong hash is
    refused, the failed check named; a header whose name lacks the
    leading `./` or is spelled any other way does not count as the
    member.

  A further test reads the user's ARC61 when the media directory
  `CM2_MEDIA_DIR` names holds it, and is skipped with a message
  otherwise. It checks each tape file's hash, that the walk reaches the
  archive's end, and the hash of every member in the recipe.
- Differential tests: posted versus synchronous writes on recorded streams
  (design §12.1), and at the machine level the posting pair of
  `design-sequencer.md` §11.4, which begins a stream with posting on over
  a fresh machine's funnel, since the native API posts nothing; snapshot
  restore versus an uninterrupted run
  (`design-snapshot.md`); and cm2-qemu's `remote-reply-delay`, one
  workload with prompt and delayed replies (section 11.5, invariant I12).

### 11.7 Sanitizers

`cm2-emu`'s front-end layers, the codec, the session with its
control channel, the funnel and recordings, are among those for which
`make check-asan` is mandatory (`CLAUDE.md`), and their arithmetic on
stamps and windows is covered by `make check-ubsan`. The felink loop is
single-threaded; ThreadSanitizer applies only where background tracing
shares state. The launcher and the tools are Ruby, which rules out the
memory errors the sanitizers look for; their property tests stand where
the fuzz targets stand for C (section 11.6).

## 12. Performance

### 12.1 Cost model

A synchronous access costs, in host time, the guest's MMIO exit, one round
trip over the socket pair, cm2's codec, session and funnel work, the
machine's advance to the stamp and the completion, and a buffered
recording write. A hold costs a pause and a resume of the CPU, not the
held time: in run B the 16 holds added no host time measurable at that
run's resolution of about 0.03 s (research survey §12). A yield costs the
same as an access without the register access. Posted writes (the
protocol's minor 1) save the round trip and the reply. Keeping the BQL
through a frame adds nothing to the frame's own cost.

**The character device's share.** Each reply's read makes the socket
blocking and then non-blocking again, four `fcntl` calls (QEMU
`chardev/char-socket.c:528-552`). Section 12.2's round trip already
includes them: it was measured on the socket-channel build, whose device
wrote and read a socket character device with `qemu_chr_fe_write_all()`
and `qemu_chr_fe_read_all()` (research survey §10; research-methods §6;
commit a69cf87 of the archived patch-set repository, cm2-qemu-patches, patch
0001). A run of posted writes that fills the
socket's send buffer, 8,192 bytes on the primary host (host measurements
§10), or 204 frames, waits for room in steps of 100 us of host time
(section 6.4). A step costs host time only when cm2 drains the 204
frames in less than 100 us, faster than about 0.5 us a frame
(*estimate*, from the buffer's size), and `fe-forth-loop` measures it
(section 12.4).

**What the guest's speed follows.** The guest may not run past the time
cm2 has reached, or it could miss an interrupt the machine raises, so the
guest runs no faster than cm2 simulates the CM-2. When cm2 models a heavy
CM workload more slowly than the real machine ran it, every synchronous
access and every yield waits for cm2's advance, and the guest slows to
match. This is a property of an exact timeline (design §11.2), not a
defect, and no locking scheme changes it; a faster machine model does.

**What the instruction time costs.** The instruction time t decides how
much modeled time a stretch of guest code spans, and so how much machine
time `cm2-emu` must compute while the guest runs it. Where the guest
computes and the CM idles, as in SunOS's boot, an image build's
installation, a program's start-up and the Lisp cold boot's host code,
I guest instructions span I × t of modeled time, and the machine's
advance through them costs C host seconds a modeled second, C being the
model's cost while its sequencers idle. With q, QEMU's host time per
guest instruction, F frames and RTT a round trip, such a stretch takes
about

```text
host time = I × (q + t × C) + F × RTT
```

At 64 ns the machine's part, I × t × C, is four times what it is at
16 ns, the rate of the research runs, and q does not change. Where the
guest waits instead, for a timer, a disk or the CM, the span is the
timer's, the disk's or the CM's at any t, so the machine's part does not
change, and QEMU runs a quarter as many instructions in it if the guest
spins. Yields come once a quantum of modeled time, as often per modeled
second at any t, and four times as often per guest instruction at 64 ns
as at 16 ns.

**What QEMU's responsiveness follows.** QEMU's main loop, which serves the
console, the monitor and signals, needs the BQL. The CPU's thread releases
the BQL while it executes guest code and while it idles (QEMU
`accel/tcg/tcg-accel-ops-rr.c:115, 282-290`) and keeps it through every
frame (section 6.4), so the main loop runs between frames, and a command
that arrives during a frame waits for the rest of it. A frame's host time
is a round trip plus cm2's work on the frame, and that work is dominated
by advancing the machine through the frame's modeled span, at most one
quantum plus one bus timeout (invariant I1). With S the machine model's
slowdown, the ratio of cm2's host time to the modeled time it simulates,
the longest wait is about

```text
W_max = (Q + T_bus) × S + RTT
```

With Q = 1 ms and T_bus = 204.8 us, the 100 ms budget of section 12.3
holds for S up to about 80 (estimate, section 12.2). A frame is long only
when the machine is busy through its span. A guest that waits for the CM
while the CM computes sends a yield every quantum, and each takes about
Q × S; a guest that accesses the FEBI back to back makes a frame every
few microseconds of modeled time (run B: 213 instructions from one
completion to the next stamp, 3,408 ns at that run's 16 ns and
13,632 ns at 64 ns, section 6.6), so its frames last about a round trip
each, whatever the machine does. In that second case the main loop must
also win the BQL from the CPU's thread, which takes it again a few
microseconds after each frame. On macOS QEMU's main loop runs on a thread
of its own (QEMU `system/main.c:79-91`), and how promptly it wins the
lock depends on the host's mutex hand-off, which has not been measured.

A command's wait can be several frames long. QEMU's monitor reads one byte
per pass of the main loop (QEMU `monitor/monitor.c:599-604`;
`chardev/char-socket.c:144-152, 494-501`), and so does the console's serial
port, which also waits until the guest has read the byte before
(`hw/char/escc.c:724-737`). While frames come back to back, as yields do
when the guest idles through heavy CM work, the main loop makes about one
pass between two frames, so a command of n bytes can wait up to n frames. A
person typing sends one byte at a time and sees each echoed within a frame;
a program that writes a whole command waits for all of its bytes. The gate
(section 12.3) measures whole commands, so it counts this effect, as well as
both cases above.

### 12.2 Numbers

| Quantity | Value | Kind | Source |
|---|---|---|---|
| synchronous round trip, C peer, no instruction counting | median 5 to 9 us | measured | research survey §10 |
| the same with a Ruby peer that logs every access | 16.5 to 17.2 us | measured | research survey §11 |
| accesses in one cold boot, after the guest's boot | 966,426, of which 459,952 fall in the download loop and 460,068 in the verification loop; about 32,000 of the total, inside the loops and outside them, are the driver's background accesses | measured | research survey §11 |
| forwarding cost of one cold boot at 5 to 9 us | 4.8 to 8.7 s | estimate: count times round trip | — |
| HSTAT reads after the start | about 8,050 in 0.14 s, so 40 to 72 ms forwarded | estimate from a measured count | research survey §11 |
| driver background traffic | each unit's CSR read about 100 times a second; every 1.28 s, each unit's latched bits written and Nexus status read | measured | research survey §11 |
| background plus yields, Q = 1 ms, one unit | about 1,100 frames per virtual second: 5.5 to 9.9 ms of host time, under 1% at real-time speed | estimate | — |
| the same with four units | about 1,400 frames: 7 to 12.6 ms, 0.7 to 1.3% | estimate | — |
| writes in one cold boot's download and verification | 393,216: five per address to download, one per address to verify | estimate from the documented order (manual §10.3) | — |
| recording size | 64 bytes per synchronous access; about 62 MB per cold boot | estimate | — |
| hashing an image at launch | 0.1 to 0.35 s for 0.3 to 1 GB | estimate from a measured rate: Ruby's SHA-256 at about 2,800 MiB/s, either implementation, on the primary host | host measurements §10 |
| SunOS installation | about 5 min of host time, without instruction counting | measured | research survey §12 |
| posted frames the felink pair holds before a write must wait | 204 of 40 bytes | derived from a measured size, 8,192 bytes | host measurements §10 |
| modeled span of one frame | at most Q + T_bus: 1.2048 ms at Q = 1 ms | derived from invariant I1 | sections 5.2, 6.6 |
| QEMU's longest wait for one frame | (Q + T_bus) × S + RTT | estimate: cost model | section 12.1 |
| slowdown S that the 100 ms budget allows at Q = 1 ms | about 80 | estimate: (100 ms − RTT) / 1.2048 ms ≈ 83, rounded down | — |
| slowdown S of the machine model on a heavy workload | not known; real-time speed is a target, not a promise (design §13) | unmeasured | the gate, section 12.3 |
| C, the machine's cost while its sequencers idle after a cold boot, the blinking routine's address scans stepped and the rest skipped | 0.73, 1.23 and 2.33 us a stepped slot, at 1.45 to 1.64 million stepped slots a modeled second: 1.15, 1.79 and 3.46 host s a modeled s, on 8,192 processors (one sequencer), 32,768 (a gang of two) and 65,536 (a gang of four) | measured, one replay each of the cold-boot tests' halts, primary host at load averages 200 to 300, Apple LLVM 21.0.0 (clang-2100.3.34.2), `-O2 -g` | host measurements §18 |
| C for a machine that no cold boot has started, its sequencers halted | at most about 2.5 ms of host time a modeled second: no core runs a slot, so time passes as halted time | estimate: no more than the budget for skipping an idle modeled second | `design-timing.md` §12; `design-sequencer.md` §6.1 |
| the machine's host time per guest instruction where the CM idles after a cold boot, t × C | 18.4, 28.6 and 55.4 ns at 16 ns; 73.6, 114.6 and 221 ns at 64 ns, on the same three machines | estimate: t times the measured C | section 12.1 |
| yields per guest instruction | one per 62,500 at 16 ns and one per 15,625 at 64 ns: at 5 to 9 us a round trip, 0.08 to 0.14 ns and 0.32 to 0.58 ns of host time a guest instruction | estimate | section 12.1 |
| q, QEMU's host time per guest instruction under instruction counting | not known | unmeasured | `fe-coldboot`, section 12.4 |

**The instruction time in practice.** The machine's part of section
12.1's model is large only once a cold boot has started the blinking
routine, whose scans are stepped. A stretch of a billion guest
instructions after `cmattach` then costs the machine about 18 s of host
time at 16 ns and 74 s at 64 ns on one sequencer, and 55 s and 221 s on
a gang of four; before any cold boot it costs under a second at either
rate (estimates from the rows above). So the 64 ns rate makes the
guest's own work after attach, Lisp's host code and a program's set-up
among it, up to four times as slow in host time where the machine
dominates, and leaves the CM's own work, and the guest's waits for it,
as they are. The quantity to cut is C, the host cost of a stepped slot.

**Posting.** The contract lets only input-FIFO writes be posted (design
§10.2), and cold boot's download writes the control-store registers, so
posting does not shorten cold boot. Posting every write whose reply the
guest cannot observe would save 2.0 to 3.5 s of the forwarding cost per
cold boot (estimate: 393,216 writes at 5 to 9 us), at the price of a
contract change in design §10.2 and `design-febi.md`. The protocol's
posting windows can express it without a version change; decision Q2
(section 17.2) keeps posting to input-FIFO writes until `fe-coldboot` has
measured the forwarding cost.

### 12.3 Budgets

- cm2's work per frame, excluding the machine's own advance: at most 1 us
  on the primary host.
- Background traffic and yields: at most 2% of host time while the guest
  runs at real-time speed.
- QEMU's responsiveness: the console and the monitor answer within 100 ms
  of host time (*labelled choice:* what a person perceives as immediate).
  QEMU waits for each frame (section 6.4), so this budget bounds the host
  time of every frame, and through it the machine model's slowdown
  (section 12.1). Because a command of n bytes can wait up to n frames
  (section 12.1), the per-frame bound is the budget for one keystroke,
  and the gate measures whole commands as well. One wait is exempt:
  when the user asks for a paired snapshot, `cm2-emu` writes its half
  before it sends the reply that carries PAUSE (`design-snapshot.md`
  §6.3), and QEMU waits for that reply holding the BQL, so the console
  and the monitor wait for the write, 0.34 to 1.3 s for the smallest
  configuration (estimate, `design-snapshot.md` §12). It happens once per
  run, when the user asked for it, and the guest notices nothing: its
  clock does not move while QEMU waits.

**Plan gate FR, the responsiveness gate.** Decision Q6 (section 17.2)
stands while this measured criterion holds:

1. `cm2-bench fe-frame-time` measures QEMU's wait for each frame on two
   workloads, the cold boot and `fe-paris-heavy` (section 12.4), on the
   largest machine configuration the release supports, with the packed
   engine, and reports the 99th percentile and the maximum.
2. `cm2-bench fe-monitor-latency` measures the monitor's answer time to a
   whole command, end to end, on the same two workloads: during the cold
   boot's download loop, where the CPU's thread takes the BQL again a few
   microseconds after each frame, and during `fe-paris-heavy`, where the
   guest idles through long yields. It reports the same two statistics.
3. The gate fails if the 99th percentile or the maximum of either breaks
   the 100 ms budget. Option B (section 16.3) is then built, and this
   document changes as that section says.

The gate is measured again whenever the cost model, an engine or the
quantum changes, because each changes S or a frame's span.

### 12.4 Benchmarks

`cm2-bench` reports each with host, compiler, flags, workload and
baseline:

- `fe-loopback`: a synthetic QEMU side writes ACCESS frames into a session
  over a socket pair, with a machine that answers at once; host time per
  frame on cm2's side. Confirms the 1 us budget.
- `fe-forth-loop`: cm2 with cm2-qemu, an OpenBIOS Forth loop of 10,000
  FEBI reads; host time per access end to end, compared with research
  survey §10's round trip. A second loop makes 10,000 input-FIFO writes
  with posting on, so that the socket's send buffer fills; its host time
  per write, against the same loop with posting off, shows what the
  character device's 100 us steps cost (section 12.1).
- `fe-coldboot`: with the user's media, a cold boot through
  `coldboot-paris`; total host time and accesses. It also times one
  guest compute loop, the same before the cold boot and after it, and
  reads each loop's modeled span from the recording's stamps: before the
  cold boot the machine's part is negligible, so host time over modeled
  span gives q / t, and the excess after it gives C, which
  `cm2-bench -g N fe-idle-blink` measures from the machine's side; the
  two values of C must agree within the runs' spread, or section 12.1's
  model is wrong.
- `fe-frame-time`: with the user's media, on the cold boot and on
  `fe-paris-heavy`, which runs `cmverify` from the guest (manual §18): its
  routing tests at VP ratios up to 256, its indirect-addressing test and
  its level-1 router verifier, a sustained CM workload that Paris drives.
  `cm2-bench` times each frame on cm2's side, from the arrival of its
  header to the write of its reply, and adds `fe-forth-loop`'s median
  round trip, which gives QEMU's wait; the clock it reads is the
  benchmark's own and never reaches the machine (design §11.1). It
  reports the distribution, its 99th percentile and
  maximum, and the type and modeled span of the longest frame.
- `fe-monitor-latency`: during the cold boot's download loop and during
  `fe-paris-heavy`, a client writes `info status` and its newline to the
  monitor socket, 12 bytes in one write and longer than `quit`, the one
  command the harness sends; it records the host time from the write to
  the end of the answer, and writes again 10 ms after each answer. It
  reports the distribution, its 99th percentile and maximum.

## 13. Portability

| Concern | macOS | Linux |
|---|---|---|
| the launcher's children: exactly the mapped descriptors, a process group, the environment | `Process.spawn` with `close_others: true`, an explicit map, `pgroup: true` and `unsetenv_others: true` (measured, host measurements §10) | the same calls; Ruby implements them there with `fork` and `exec` (unmeasured) |
| the launcher's children's signal state | an empty mask, also when the launcher itself started with SIGTERM blocked, and default dispositions for the signals the launcher handles, and for SIGPIPE (measured, host measurements §10); SIGCHLD reset before spawning, because an ignored one passes to children | dispositions by `execve`'s rule that caught signals revert to the default; the mask is the spawning thread's, since `execve` keeps the mask, and so is empty only if Ruby empties what it inherits, as it does on the primary host (unmeasured) |
| the launcher and SIGPIPE | a write to a channel whose reader has gone raises `Errno::EPIPE` (measured, host measurements §10); the control module takes `Errno::ECONNRESET` and every other `SystemCallError` the same way, as the channel's end | the same (unmeasured) |
| a socket pair that nobody reads | takes 8,192 bytes before a write blocks (measured, host measurements §10), so a driver of `cm2-emu serve` reads the control channel until end of file (section 7.1) | larger buffers by default (unmeasured); the rule is the same |
| the launcher's durable flushes | `IO#fcntl(51)`, `F_FULLFSYNC`, on files and directories, because `fsync` stops at the drive (measured, host measurements §10); `IO#fsync` on a file system that does not support it (section 5.5) | `IO#fsync` |
| Unix socket path limit (the console's and the monitor's sockets) | 104 bytes | 108 bytes |
| the session lock | `File#flock`, whose lock belongs to the open file and so to every process that inherits the descriptor | the same |
| private directories | `Dir.mktmpdir` (`mkdtemp`) | the same |
| no SIGPIPE in `cm2-emu` when a peer closes felink, the control channel or the panel channel | `SO_NOSIGPIPE` on the socket | `MSG_NOSIGNAL` on each send |
| the check that an inherited descriptor is a stream socket | `fstat` and `getsockopt` with `SO_TYPE` | the same (POSIX) |
| building QEMU | cm2-qemu's scripts with Homebrew tools, and Homebrew's libslirp | the same scripts with distribution tools and libslirp |
| the X server for the guest network (section 6.14) | XQuartz, set up as the user-facing documentation says, and for *Lisp's graphics XQuartz's Xephyr at depth 8 (research survey §66 ran on XQuartz, §69 on both) | X.Org, set up the same way (unexercised); the launcher's part is the same on both |
| Ruby | Homebrew Ruby with its `openssl` extension: the host facts above were measured on Ruby 4.0.7 (host measurements §10), and the project's floor, Ruby 3.2 (design §2.1), is not measured | the distribution's Ruby, 3.2 or later, with `openssl` (unmeasured) |

In `cm2-emu` these sit behind `src/platform/` (sockets); `cm2-emu` spawns
no process. In the launcher, the one call that differs between hosts, the
durable flush, and the socket path limit sit in one module of its library
(`tools/frontend/lib/cm2fe/host.rb`); the rest is portable Ruby.
Instruction counting and holds behave the same on every host. QEMU ignores
SIGPIPE itself (QEMU `os-posix.c`, `os_setup_early_signal_handling`), so
`cm2-emu` closing its end makes QEMU's next write fail with an error, or
lets the character device's hang-up watch close the socket first, and
vme-remote treats either as a lost channel (section 6.4). The patched
firmware's toolchain is OpenBIOS's builder container (section 6.13), which
docker runs natively on x86-64 Linux.

## 14. Dependencies

No library is added to `cm2-emu`, and the protocol's specification adds no
tool: cm2 holds no copy of it (section 5.2), and QEMU's documentation
build renders it in cm2-qemu, where N5's checks run. The front end's
dependencies are the rows below, which design §2.2's tables carry: QEMU
with the libslirp it links, the two firmware configurations and Ruby's
`openssl` extension among the dependencies, and the patched firmware's
build tools among the development tools.

| Dependency | Purpose | License | How it is used |
|---|---|---|---|
| QEMU, patched | the full-system front end: `qemu-system-sparc` with the VME bus, the 600MP interface and `vme-remote`; `qemu-img` for overlays and sealing images | GPL-2.0 | built in cm2-qemu; separate processes |
| libslirp | QEMU's user-mode network, the guest network of `-N` (section 6.14) | BSD-3-Clause, with files under MIT [LIBSLIRP] | linked into cm2-qemu's QEMU, whose build requires it (`--enable-slirp`) so that no installation lacks the network; Homebrew's or the distribution's package, 4.9.5 on the primary host; cm2 never links it |
| OpenBIOS, as bundled in the pinned QEMU release | firmware for the SS-600MP model in the backup configuration; the launcher's NVRAM script adds the `vme` node and the `disk` alias (section 6.13) | GPL-2.0 | unmodified; cm2-qemu installs the release's binary; runs inside QEMU (decision M8) |
| OpenBIOS, patched | firmware for the SS-600MP model in the primary configuration, with the `vme` node and the SCSI probe fix, adopted through the launcher's table of known firmware (section 6.13) | GPL-2.0 | patched and built in cm2-qemu, which records the source revision and patches of each binary; runs inside QEMU (decision M8) |
| Ruby's `openssl` extension, with the OpenSSL library it links | HMAC-SHA-256 under the per-user key, and the comparison of tags in constant time (section 5.4) | the extension BSD-2-Clause or Ruby License; OpenSSL Apache-2.0 | part of Ruby's standard library, loaded by the launcher's key module; nothing is vendored or built, and no gem is installed |
| a sparc64 cross compiler (GCC and binutils), fcode-utils, xsltproc | building the patched firmware | GPL-3.0-or-later, GPL-3.0-or-later, GPL-2.0, MIT | development tools in cm2-qemu, inside OpenBIOS's builder container, pinned by digest and run with docker (Apache-2.0) and colima (MIT) (section 6.13; decision M17); users never need them |

The Ruby tools use only Ruby's standard library (sockets, `Process`,
`Digest::SHA256`, `SecureRandom` for the key's bytes, `JSON` for QMP,
`openssl` for the key's tags), so
they add no gem. The `openssl` extension pays for itself with the
comparison: `OpenSSL.fixed_length_secure_compare` is documented as
constant-time [RUBY-OPENSSL], while a comparison written in Ruby would
rest its timing on the interpreter. An HMAC in `cm2-emu`, reached
through a subcommand, would put the key into the machine, which design
D30 keeps out of it (section 16.2).

The patched firmware is built with GCC, not clang, because OpenBIOS's
build looks for a GCC cross compiler by target prefix and passes it GCC's
flags for sparc32 [QEMU, `roms/openbios/config/scripts/switch-arch`].

## 15. Upstreaming

The QEMU side is three layers (decision Q3, section 17.2), all written
for upstream QEMU and offered there in the order below. The VME bus and
the 600MP interface go first, as one series; vme-remote follows as an
RFC once they are merged, since before then upstream has no VME bus for
it to sit on. cm2-qemu is a fork of QEMU's git repository: its branch
`cm2` is QEMU's `master` with every change as a commit on top, rebased
onto `master` and never merged, so the commits stay ready to send. It
carries them whatever upstream decides, so nothing in cm2 waits for
upstream.

| # | Change | Project | Needs | Why it stands on its own |
|---|---|---|---|---|
| 1 | MXCC stream registers report ready | QEMU, `target/sparc` | — | SunOS 4.1.4's sun4m kernel spins forever without it on SuperSPARC machines (research survey §10) |
| 2 | synchronous fault reporting: SFSR's TO (bit 11) for a timeout and BE (bit 10) for a bus error, and SFAR holding the faulting virtual address, also on translation faults, or the 32-bit address operand, PA<31:0>, of an MMU-bypass access | QEMU, `target/sparc` | — | the Sun-4M specification's fault registers [S4MARCH §4.4.1, §4.4.2]; QEMU stores the physical address on bus errors (`sparc_cpu_do_transaction_failed` in `target/sparc/ldst_helper.c`) and the page address on translation faults (`target/sparc/mmu_helper.c`) |
| 3 | MMU-bypass ASI accesses are the CPU's own: they carry its clear attributes, and the translation block ends after an instruction with an ASI from 0x21 to 0x2F | QEMU, `target/sparc` | — | the architecture [S4MARCH §3.2.1]; SunOS 4.1.4 programs the 600MP's VME interface through ASI 0x2F (section 6.2) |
| 4 | a time the guest writes to its RTC is measured against the clock the RTC reads, and the `RTC_CHANGE` event's offset becomes relative to the RTC clock under `clock=vm` and `clock=rt` | QEMU, `system/rtc.c` | — | with `clock=vm`, a guest that writes back the time it read moves its clock by the drift between virtual and host time (`qemu_timedate_diff`), section 6.7 |
| 5 | `hw/vme`: bus, slave class, `vme-testdev`, qtests | QEMU | — | a reusable bus, merged together with its first user (6) |
| 6 | `sun4m-vme`, the SS-600MP wiring, the interrupt controller's `vme-levels` property and the fw_cfg item | QEMU | 5 | SunOS 4.1.4 cannot boot on the SS-600MP model without it (research survey §10) |
| 7 | `vme-remote`, with its qtest, its device page and the protocol's specification | QEMU, as an RFC, `hw/vme` | 5, 6 | a VME slave modeled in another program: any VME board model outside QEMU, in a simulator or a co-simulation, attaches to QEMU's VME bus through it; it knows nothing about the FEBI, and its protocol is specified and tested without cm2 |
| 8 | the sun4m IOMMU translates an IOPTE to a 36-bit physical address | QEMU, `hw/sparc` | — | the IOPTE's page number is PA<35:12>; QEMU shifts it in 32-bit arithmetic (`iommu_translate_pa` in `hw/sparc/sun4m_iommu.c`), so a mapping above 4 GiB, VME space included, lands in the low 4 GiB |
| 9 | the M48T59 family's migration carries the offset of a time the guest wrote and the time at which the guest stopped the clock, in a subsection sent when either is nonzero | QEMU, `hw/rtc` | — | `vmstate_m48t59` saves the lock, the address and the NVRAM only (QEMU `hw/rtc/m48t59.c:525-535`), so a guest that set its clock reads another time after any migration (`design-snapshot.md` §6.5) |

Every change is written for upstream QEMU. Branch `cm2` carries them
in this order, as commits 1 to 9, followed by one commit that adds
the fork's own `cm2/` directory (the build script, the guest-level tests
and a README); changes 8 and 9 are
independent of the others and can be offered with 1 to 4, and change 7
waits for 5 and 6 to merge. The fixes for two of QEMU's
instruction-counting checks that section 6.4 found are not part of the
nine: they are branches of their own, `upstream/icount-shift-auto-checks`
and `upstream/icount-validate-migration`, one commit each on `master`,
that the project owner sends upstream separately, the shift's with the check of a loaded instruction
count and bias (decisions M18, M19, section 17.2).

**What change 7 holds.** It adds, beside `hw/vme/vme-remote.c` and its
build and Kconfig entries:

- `docs/interop/vme-remote.rst`, the protocol's specification, the one
  normative text (section 5.2), GPL-2.0-or-later with the SPDX
  line that QEMU's `docs/interop/vfio-user.rst` carries, listed in
  `docs/interop/index.rst` as every interop document is;
- `docs/system/devices/vme-remote.rst`, the device's page: its
  properties, the `-chardev socket` and `-device` options that connect
  it, the clock and CPU it needs, and BYE at exit (section 6.4); it is
  QEMU's own text, not a copy, and restates no frame;
- `tests/qtest/vme-remote-test.c`, the qtest of section 11.5, whose
  server runs in the test;
- a `MAINTAINERS` entry for the device and its two documents, with
  Stanislav Sedov as maintainer (decision M18, section 17.2).

The device names nothing of cm2, its version string included (section
6.4, *Version string*), so the commit is the same in cm2-qemu and in the
RFC.

The patched firmware (section 6.13) has its own sequence, which nothing
above depends on:

| # | Change | Project | Needs | Why it stands on its own |
|---|---|---|---|---|
| W1 | the SCSI probe fails a command on the selection-timeout disconnect | OpenBIOS | — | removes phantom SCSI nodes and restores the `disk` alias on every sparc32 machine (research survey §12) |
| W2 | the 600MP's `vme` node, keyed on the fw_cfg item | OpenBIOS | 6 | the node the real PROM has, present only with the hardware |
| W3 | an updated `openbios-sparc32` in QEMU's `pc-bios/` | QEMU | W1, W2 | done by the firmware's maintainers |

The order puts the independent fixes first: they are small and reviewable,
and they give the maintainers context. A bus is not mergeable without a
user, so 5 and 6 go as one series. vme-remote is a second user of the
bus, but one whose slave lives outside QEMU, so it goes after the series
that gives the bus an in-tree user, as an RFC that asks first whether
QEMU wants such a device. The firmware node follows QEMU's
acceptance of the fw_cfg item it keys on.

Acceptance arguments:

- The sun4m machine and the sparc32 firmware binary QEMU ships have one
  maintainer, Mark Cave-Ayland (QEMU `MAINTAINERS`, "Sun4m"), who also
  maintains the SPARC CPUs with Artyom Tarasenko ("SPARC TCG CPUs"). A
  Sun-3 machine proposed on qemu-devel sends its MMU's VME page types to
  fixed physical regions, with no bus model [SUN3]; a Sun-3 machine is a
  plausible second user of `hw/vme`.
- In-tree slaves leave the completion equal to the start, so without a
  timing slave the bus behaves as a plain bus, and the CPU hold lives in
  the 600MP interface. If upstream declines time in the bus interface,
  cm2-qemu carries the timing as its own commit on top of what upstream
  accepts; changes 1 to 4 are unaffected.
- vme-remote fills a gap: QEMU attaches a device model that lives in
  another process only over PCI. vfio-user, its out-of-process device
  protocol, serves PCI devices only, and its client needs VFIO's PCI
  support on Linux [VFIO-USER]; multi-process QEMU serves PCI and PCIe
  [QEMU-MP]; and Remote Port, the one generic co-simulation protocol
  proposed, is not in QEMU 11.1.2 (below). vme-remote is small, keeps one
  connection and no thread of its own, migrates two facts besides its
  levels, since a load ends its exchange (section 6.4, *Snapshots and
  loads*), and comes with a specification and a qtest that plays its
  server, so a reviewer can check it without cm2.
- Upstream may decline it: it serves programs outside QEMU, and no
  in-tree code speaks its server's side. Declining costs nothing beyond
  what cm2-qemu does meanwhile, carrying commit 7 on every rebase, and
  changes neither the protocol nor cm2 (section 17.1).
- The device's most unusual piece for review is the reference it keeps
  to its character device so that BYE can go out at exit (section 6.4).
  If review rejects it, BYE moves, and section 16.2 weighs where to.
- A migration that no PAUSE prepared ends the exchange at the
  destination, which then serves the disconnected image (section 6.4,
  *Snapshots and loads*). If review asks for a migration blocker
  instead, the device's `pre_save` hook, which already refuses a save
  while the link is busy, refuses one while the exchange is attached and
  no PAUSE is pending; a `savevm` for debugging then needs the exchange
  ended first (decision M22).
- A device that waits for another process with the BQL held has
  precedent in QEMU. The TPM emulator backend makes a synchronous request
  and reply on a socket character device from a vCPU's MMIO access
  (section 6.4). The vfio-user client sends each region access to its
  server and waits for the reply on its own mutex and condition variable
  while the vCPU keeps the BQL (QEMU `hw/vfio-user/device.c:378-402`;
  `hw/vfio-user/proxy.c:703-744`), with a reply timeout of 5 s by default
  (`hw/vfio-user/pci.c:427`), and an I/O thread reads its socket
  (`hw/vfio-user/proxy.c:935-939`). vme-remote waits the same way with
  less mechanism: the waiting thread reads the reply itself, so it needs
  no I/O thread, no condition variable and no second lock, and it has no
  host-time timeout, which would make the stream depend on host time
  (requirement N1); the caller's timeout and SIGKILL take its place
  (section 6.4). The multi-process proxy is no precedent for releasing
  the BQL: it releases it around its channel I/O in every thread but an
  I/O thread or a coroutine, the main loop included, and its vCPU path
  does so while holding its own mutex, taken with the BQL held, so it
  takes the two locks in both orders (`hw/remote/mpqemu-link.c:34-83,
  95-120, 189-213`). QEMU does give up the BQL on a CPU's thread in a few
  places: around the PAPR random-number hypercall's wait for its entropy
  backend (`hw/ppc/spapr_rng.c:82-88`), in exclusive CPU work
  (`cpu-common.c:364-376`) and in the migration throttle's sleep, which a
  stop request ends (`migration/cpu-throttle.c:48-74`); the fallback of
  section 16.3 is of that kind.
- A generic co-simulation protocol, Remote Port, has been proposed for
  QEMU [RP-SERIES] and is not in QEMU 11.1.2; whether it merges is not
  known. If QEMU gains it with a timed mode that honours completion
  times, `vme-remote` can become a Remote Port adaptor, which changes
  cm2's session code and not the rest of this design (section 16);
  without one, the RFC's case is the lockstep exchange that Remote Port
  lacks.
- cm2-qemu's rebase onto QEMU's `master` drops each commit that `master`
  contains, and its README lists the commits and which are upstream.

## 16. Alternatives considered

### 16.1 Forwarding layers

| Prior art | What it is | Why it is not used |
|---|---|---|
| Remote Port [RP; RP-SERIES] | a co-simulation protocol between QEMU and SystemC: bus accesses with time stamps, attributes and master IDs, interrupt and synchronization packets | loosely timed: the reference memory master ignores the response's time stamp, reads are its synchronization points and blocking synchronization is disabled in the reference code; the peer sends interrupts whenever it likes, so delivery is not tied to delivery points (design §11.2); no address modifiers or acknowledge cycles; a peer error exits QEMU; it is not in QEMU 11.1.2, and the proposed series is 3,756 lines [RP-SERIES]. A VME adaptor would be needed anyway. |
| vfio-user [VFIO-USER] | device emulation in another process over a socket | PCI only; QEMU's client requires VFIO's PCI support on Linux |
| multi-process QEMU [QEMU-MP] | QEMU device models in a separate QEMU process | PCI and PCIe with KVM; the remote side is QEMU code again |
| SimBricks [SIMBRICKS] | coupling of simulators with synchronized time, in a QEMU fork | PCI only and a fork. Its synchronous mode, which halts the vCPU until a completion and replays the instruction, is the closest prior art for holds; compute-then-hold is simpler because cm2 answers at once with the completion time. |
| avatar2 and avatar-qemu [AVATAR2] | memory forwarding from QEMU to an analysis framework | POSIX message queues, absent on macOS; no time |
| QBox and libqemu [QBOX] | QEMU as a library inside SystemC | C++, and links QEMU into the simulator, which design §10.3 forbids |
| OpenTitan's devproxy [DEVPROXY] | MMIO interception over a socket in a QEMU fork | fork-specific; no time |
| ivshmem and ivshmem-flat | shared memory with doorbell interrupts | no transactions; a protocol would still be needed on top |

### 16.2 Design alternatives

| Alternative | Why it lost |
|---|---|
| the launcher in C, as a command of the emulator's program | the machine's program would know QEMU's options, OpenBIOS, qcow2, SunOS's files, the guest clock and QMP, so every change of front end would change it, and a native front end or a test harness would have to bypass it. Process control, signals, file layout and line-oriented text are what Ruby states briefly and without memory errors; in C they cost a platform layer for waiting without reaping, a signal wakeup and escalation, and fuzz targets for parsers of files only the launcher reads (design D30; decision M12) |
| `cm2-emu` speaking QMP and pairing snapshots itself | the machine would know QEMU, and QMP's JSON would need a C parser and a fuzz target of its own; the pairing needs only that the machine's report reach the launcher before QEMU can stop, which the control channel's order gives (section 5.9; `design-snapshot.md` §6.3) |
| signals as the only control: SIGTERM to end, SIGUSR1 to pause | a signal carries no answer, so the snapshot's digest and time, whether QEMU moved and the run's end would need files or a second channel anyway; a signal has no order with respect to felink, which the pairing needs; and the machine's loop would need a self-pipe to see one |
| named sockets in the run directory in place of inherited socket pairs | names that any process of the user could connect to, and an accept step with failure modes of its own; a socket pair exists before either child runs, each child's end is a descriptor it inherits, and end of file follows exactly from its owner's exit |
| the per-user key and its tags in `cm2-emu`, behind subcommands | the key would enter a program that never verifies a tag; with the key module in the launcher alone the tag still has one definition (design D30) |
| the front end's settings as keys of the cm2 configuration | the machine's configuration would describe QEMU, and its hash, and so every recording and snapshot, would change with a front-end choice, against design D30 (decision M13) |
| the front end's settings as constants of the launcher, beside a cm2 configuration file | two inputs per run, and front-end values that a user cannot vary without editing the launcher; one launcher configuration in the cm2 configuration's syntax describes a run in one file and adds no format (decision M13) |
| a `frontend.bus-timer-ns` key | a key with one right value for each machine, which a user could only get wrong; the launcher's table of machines derives the period from `frontend.machine`, and HELLO's check against `-E` still refuses a QEMU whose model differs (section 5.7; decision M13) |
| a run's choices (the budget, the fast paths, the strict switch, pacing, the outputs, the panel's port) and the host's tool paths as keys of the launcher configuration | a file that describes a machine would change with every run's choices and every host's layout, and two runs of one machine would need two files; flags and environment variables state them where the run is started (section 5.7; decision M13) |
| the launcher writing a cm2 configuration file for `cm2-emu` from its `machine.` keys | a file in the run directory that `cm2-emu` must read back and that nothing else needs; `-s` flags carry the same settings with no file, and the project owner asked for flags (decision M13) |
| `-s` flags that override or add to the keys of a `-c` file | a precedence rule, and diagnostics that name two sources; exclusive forms keep one source per run and the parser's rules unchanged (section 5.7) |
| the launcher reading the machine's keys itself | a second parser of the cm2 configuration, which would drift from the machine's; the launcher checks only that a `machine.` key is a name and reads the settings as `cm2-emu config` prints them (section 5.7) |
| recordings and machine snapshots that carry only the configuration's hash | replay and a restore would need the user to give the configuration again, and a recording could not be replayed without the file it ran with; the canonical text costs 1,024 bytes a recording and is read by the same parser (section 5.3; `design-snapshot.md` §5.4) |
| `cm2-emu` spawning the front-panel viewer | process control, a port, a token and a readiness wait in the emulator, against design D30, while the launcher already spawns, watches and reaps its children in one loop (decision M14; `design-panel.md` §15.11, and §15.12 for the launcher binding the port) |
| HELLO requiring instruction counting | a native client that counts no instructions could not connect, though the quantum, the window and the bus timer bound its stream without a rate (decision M15) |
| the machine writing its half of a paired snapshot after the reply that carries PAUSE | QEMU would not wait for the write, but `paused` could then reach the launcher after a RESUME that QEMU made after the reply, which would find no attempt and so could not discard it (`design-snapshot.md` §6.3, *The drain rule*); writing first costs a wait of about a second, once per run, when the user asks (section 12.3) |
| a FEBI-specific device in QEMU | two definitions of the FEBI, against design §9.1 |
| one memory region per address modifier, without a bus interface (MAME keeps 64 spaces by modifier [MAME-VME]) | no channel for completion times, bus error versus timeout, or acknowledge cycles; the hold would need side channels |
| completion times carried outside replies | time order would rest on a list of synchronization points |
| an asynchronous cm2-to-QEMU interrupt message | breaks deterministic delivery (design §11.2), needs reentrant reads in QEMU's main loop and races with replies; levels in replies plus yields deliver with a bounded delay and no race |
| a shared-memory ring for posted writes | a second channel whose order with the socket must be rebuilt from ring positions; in-band posted frames are ordered by construction and cost one write each |
| blocking in the vCPU until host time catches up | costs host time equal to modeled time; a hold lets the idle clock jump |
| releasing the BQL while waiting for cm2, in every context that sends a frame | the send function would give back a lock its caller took, deep in call chains it does not own: TCG's I/O access, timer callbacks, the main thread's reset and VM start, a stop in progress. Each context then needs its own rule (a wait timer, a work-item rule, a condition variable, cases for a halted CPU and for replay), and I12 rests on that list being complete. Keeping the lock makes a frame indivisible, so the stream, snapshots and BYE are consistent by construction, at a cost bounded per frame that the gate measures (section 12.3). Option B (section 16.3) releases it only while the vCPU itself waits, if the gate fails |
| a host-time timeout per reply, as the vfio-user client has | the stream would depend on host time, against N1: a slow host would detach where a fast one does not; the caller's timeout and SIGKILL bound a `cm2-emu` that stops answering (section 6.4) |
| vme-remote taking a raw inherited descriptor, named by an `fd` property, as the multi-process proxy takes its own (QEMU `hw/remote/proxy.c`) | the device would own the descriptor: its close-on-exec and blocking modes, and a BYE written on a socket made non-blocking first, because on macOS `MSG_DONTWAIT` still blocks on a blocking socket whose buffer is full; and a user could connect it only through an inherited descriptor. A socket character device is how QEMU's devices and backends reach another process (the TPM emulator, vhost-user), takes a descriptor, a UNIX path or a TCP address with one option, and can log every byte QEMU writes (`logfile=`). Its one other owner, the hang-up watch, only closes the socket, which the device's event handler takes as end of file (section 6.4) |
| a `SocketAddress` property, as the vfio-user client has (QEMU `hw/vfio-user/pci.c`) | the device would connect and own its socket, so BYE at exit would need no reference and a full buffer no 100 us steps, but it would carry its own connection code and errors for one byte stream, and offer fewer ways to connect than `-chardev`; vfio-user needs its own socket for descriptor passing and its reader thread, which vme-remote has no use for. It stays the fallback if review rejects the character device's reference (section 15) |
| BYE from a shutdown notifier, which needs no reference to the character device | QEMU runs shutdown notifiers when its main loop takes the shutdown request, before `qemu_cleanup()` stops the CPUs, and with `-action shutdown=pause` does not exit at all (QEMU `system/runstate.c:856-860, 897-911`), so the guest could run on, and its clock pass BYE's, after BYE; exits that bypass `qemu_cleanup()` would send none. The exit notifier runs after the CPUs have stopped, on every exit through `exit()` (section 6.4) |
| no BYE at all | every run would end with its clock unclean, and a session's next run would start one allowance ahead, a day later in guest time (section 6.7) |
| one HELLO_REPLY status per kind of mismatch: the window, its modifiers and the quantum; the instruction time; the bus timer | a list that grows with every parameter and holds cm2's checks, not a generic server's; one status with the refused field's offset names any field, the flags included, and needs no code for a field a later version adds |
| cm2 keeps a byte-identical copy of the specification, and a test compares the copy with cm2-qemu's | a GPL file in cm2's tree, and two copies to keep equal, with a test and a change of each repository for every protocol edit; one text in cm2-qemu, which the code and documents cite, needs neither (section 5.2) |
| the specification generated from this document's Markdown, or cut from a section of it | a converter to write and keep exact, for a text that changes rarely; one reStructuredText file in cm2-qemu needs neither, and this document cites the file instead of holding a second copy |
| keeping the exchange across a load inside QEMU: migrating the exchange's facts, checking them in a post-load table, and checking them against QEMU's clock and bus at the VM's start, before each frame and at exit | its correctness would rest on lists that nothing shows complete: the table's rows, the places the check runs, and the ways a load leaves the facts at odds with the clock (a load that fails part way, a stream without the device's state, the load's own reset, another rate). Ending the exchange in a load's reset leaves a load nothing to reach, and a restore that goes on says so in a HELLO the server checks (section 6.4, *Snapshots and loads*; decision M20) |
| an exchange identity in HELLO, such as a random session tag or a hash of both saved halves, that proves a restored client pairs with the server's half | more protocol for what the launcher's key already vouches for in cm2, and for what RESUME and `start_ns` already catch by mistake, a fresh client meeting a resuming server or the reverse; a server that needs more keeps it in its own saved state (`vme-remote.rst` *Resuming*) |
| withholding a bus reset during a PAUSE in a stopped VM, so that a `system_reset` typed during an attempt costs no pair | a second withheld frame, whose time would travel with the PAUSE, for an attempt that the user can simply repeat; with a reset ending the PAUSE like any other frame, the attempt's check refuses the pair (section 6.4, *How the PAUSE ends*; decision M21) |
| a `begin` request by which the launcher starts a restored stream once QEMU's half has loaded | a phase of the session in which every frame would be refused, and a request whose one job would be to say that the load is done; QEMU's resuming HELLO says it when it matters, at the VM's first start, and the session begins the stream there (section 6.5) |
| refusing listening or reconnecting socket character devices at realize | a listening socket (`server=on`) is a usual way to let a slave program connect and would be refused with them, and the device would have to read the backend's own state, which the frontend interface does not offer; the first close event ends the exchange for good, so a later connection never receives a frame (section 6.4, *The connection*) |
| sending each yield from a CPU work item | a work item is needed only to release the BQL safely; with the lock kept, the timer's callback sends at the same point in guest time with no queue (section 6.4). Option B sends yields that way (section 16.3) |
| refusing DVMA into VME space in the IOMMU model, as the architecture specifies [S4MARCH §10.4] | covers DMA only, not the MMU's walks, the monitor or a debugger; the interface's attribute predicate covers every master in one place (section 6.2). It would still be a sound fix to offer upstream |
| turning a held fetch from the window into a bus error | QEMU gives a memory region no way to tell a fetch from a load (QEMU `include/exec/memattrs.h`), so the interface cannot refuse one; it would take a patch to TCG's core, where the fetch reaches the region (`accel/tcg/cputlb.c`, the code loads with `MMU_INST_FETCH`), to maintain on every rebase for a case no known software reaches; the stall is a documented limitation instead (decision M10, section 17.2) |
| holding every write until its completion | departs in time, which is machine state (design §1.2), from the documented write buffer [VMEIG pp. 8, 46]; modeling the buffer costs two rules over `busy_until` (decision Q1, section 17.2) |
| a bus-agnostic forwarding layer | no second user; the VME specifics are the hard part |
| the image builder in C inside cm2 | console automation in C is long and fragile, and the builder decides nothing about trust that C must own |
| installing on the SS-5 model with Sun's PROM | needs a Sun PROM image; the 600MP installs under OpenBIOS (research survey §12) |
| the patched firmware as the only configuration | needs a SPARC cross toolchain that the primary host's package manager lacks (research survey §12) and a firmware build before anything boots; the NVRAM script is measured and enough, so the bundled firmware with the script stays supported as the backup configuration, and the launcher tells the two apart by the firmware's entry in its table of known firmware with no other change (decision M8, section 17.2) |
| building the firmware's cross toolchain from source, binutils 2.47 and GCC 16.2.0 from pinned tarballs, by a script in cm2-qemu | controls every version, but the toolchain has never been built on macOS, and cm2-qemu would maintain the build; the builder container is the environment OpenBIOS's own CI builds sparc32 in (decision M17) |
| crosstool-ng from Homebrew | builds the same kind of toolchain, from a configuration that cm2-qemu would maintain, and is GPL-2.0-only; the builder container needs no configuration of ours (decision M17) |
| answering every cycle with a bus timeout after a stop or a detach, as an empty slot would | the driver's idle timer reads each unit's CSR with a plain load, so a timeout there is a kernel data fault, and the 600MP cannot take VME timeouts safely (manual §3.4; RN611 p. 13); the disconnected image keeps the board present (section 6.4) |
| one constant read value after a detach, set as a vme-remote property | one value cannot make every register read as a disconnected FEBI does, and a property on the command line would move FEBI knowledge into the launcher; the image comes from the FEBI model when the session starts |
| bounding each frame by the microcycle budget instead of by protocol bounds | a budget sized for a day-long session bounds no single frame; exact bounds turn a bug into a protocol error at the first bad frame, and they bound QEMU's wait for each frame (section 12.1) |
| the transfer CD | needs a host ISO tool (macOS's `hdiutil`, as research survey §11 used) and works one way; the exchange disk carries both directions in one format |
| only a model of the CM-2's framebuffer (manual §11.3), on which the graphical programs draw when one is configured | an I/O board, its microcode path and a display on the host to design and source; the guest network reaches an X server with launcher arguments and three guest files, and the framebuffer is a design of its own, `design-framebuffer.md` (decision M23) |
| a host network for the guest: QEMU's `vmnet` backends on macOS, a tap device on Linux | needs privileges or an entitlement, differs by host, and gives the guest an address on the user's network, reachable from it; the user-mode network needs neither and accepts no TCP connection |
| the launcher typing the network's settings and `DISPLAY` into the guest at each boot | a hook in an image that boots like an original front end (section 6.9), and typing the launcher would have to time against the guest; rc.boot configures the interface from three files on every boot, and the user names the display where the program starts |
| the instruction time in the cost model: a member of each version's profile, printed by `cm2-emu config` and checked against HELLO | one fact in two places, the machine entry that sets QEMU's shift and the profile, kept equal by a cross-check test and a refusal at HELLO; the machine computes nothing from the rate, so the version is no reliable label for it, as research survey §63's runs at 32 and 64 ns recorded under version 1 show; and a frozen version would pin a property of the front end (`design-timing.md` §15; decision M24) |
| a `cm2-emu serve` flag naming the instruction time, as `-E` names the bus timer | the bus timer is part of the stream's rules, so the machine must know it to check HELLO; the instruction time decides nothing the machine computes, so HELLO bringing it is enough, and a flag would be a second copy for the launcher to keep equal to the vector's |
| leaving QEMU's CPU to its default | the vector would not state the whole machine, and a QEMU whose default changed would run another CPU under the same identity but for the binary's hash; naming the measured default costs one option (section 5.7) |

### 16.3 Fallback: forwarding without the BQL (option B)

If plan gate FR fails (section 12.3), vme-remote releases the BQL while
the guest CPU itself waits for cm2, in the CPU's own accesses and in the
yields sent while it runs, and keeps it everywhere else. Nothing outside
cm2-qemu changes: the protocol, cm2 and the tests' expectations stay as they
are.

- **TCG honours lockless I/O.** TCG takes the BQL around every I/O access
  (QEMU `accel/tcg/cputlb.c:1980, 1999, 2494, 2512`), while the memory
  core's other access path skips it for a region marked lockless
  (`system/physmem.c:3188-3201`, `prepare_mmio_access`), which the HPET
  and the ACPI PM timer rely on under KVM (`hw/timer/hpet.c:710`;
  `hw/acpi/core.c:553`). A cm2-qemu commit makes TCG's path do the same.
  It is generic and could be offered upstream.
- **Lockless VME regions.** sun4m-vme marks its four VME space regions
  lockless (`memory_region_enable_lockless_io`, which also turns off the
  device's reentrancy guard, `system/memory.c:2469-2482`). Its other
  registers stay ordinary regions. So only the vCPU's own accesses arrive
  without the BQL, its instruction fetches from the window among them,
  which TCG makes through the same path while it translates (section
  6.2): DMA, timers, work items, the monitor and qtest call with it held.
- **One mark decides.** The send function releases the BQL for its write
  and read only for a frame marked as allowed to wait unlocked, and never
  under record and replay, where the main design's ordering argument then
  applies unchanged (section 6.4). Two places set the mark, below. Frames
  serialize on the link: a sender that finds it busy waits on a condition
  variable under the BQL until the owner frees it.
- **The vCPU's access.** The VME regions' MMIO handler is the one place
  that learns whether the BQL was held on entry. It takes the BQL at
  once, so the decode, the bus and the hold run under it as in the main
  design, and it marks the cycle (a flag in `VMEAccess`, part of
  cm2-qemu's commits) when it arrived without it. It refuses, with a bus
  error and a logged message, an unlocked access during which the CPU may
  not read the virtual clock (`!can_do_io`), which TCG's translation of
  I/O accesses already rules out (`accel/tcg/cputlb.c:1283-1285`). A
  fetch passes that test, because QEMU translates between blocks, where
  the clock may be read; it waits unlocked like a load, and a hold then
  makes QEMU fetch it again, as in the main design (section 6.3).
- **Yields from a work item.** A timer callback must not release the BQL:
  a VM stop on the main thread would then disable the clock and wait for
  the callback, which waits for the BQL (section 6.4). The yield timer's
  callback therefore queues a CPU work item (`async_run_on_cpu()`), which
  runs before the guest's next instruction and sends the yield. It marks
  the yield only while the CPU is neither stopped nor asked to stop:
  `pause_all_vcpus()` takes a stopped CPU as paused
  (`system/cpus.c:632-670`) and would run a snapshot or a reset beside the
  frame, so a yield sent while the CPU is held or stopping waits with the
  BQL, as in the main design. PAUSABLE means what it means in the main
  design: it is set on a yield the work item sends while the CPU runs.
- **The wait timer.** While a marked frame waits, QEMU's main loop may
  warp an idle guest's clock to its next timer, but never past a timer
  that is due (QEMU `accel/tcg/icount-common.c:334-345`,
  `icount_start_warp_timer`). Before releasing the BQL the send function
  therefore arms a virtual-clock timer due at the current time, and
  deletes it after taking the BQL back, so the clock stays still through
  the wait. Only marked frames arm it.
- **The attempt's `stop`.** A paired snapshot's QMP `stop` can then
  start while a marked yield waits. `vm_stop()` waits in
  `pause_all_vcpus()` for the CPU, which applies the reply, a PAUSE
  included, before it stops (QEMU `system/cpus.c:644-671`), so the
  `stop` returns only after the PAUSE reply has been applied, which is
  what the attempt's argument needs (`design-snapshot.md` §6.3, *Why the
  attempt stops the VM itself*, step 1).
- **Tests.** `remote-reply-delay` then compares prompt and delayed
  replies with the lock released, `remote-monitor-ops` checks that `info`
  commands answer during a delayed reply while `stop`, `savevm` and
  `quit` still wait for it, and the gate is measured again.

The cost is part of the mechanism the main design does without: the
link's condition variable, the work-item rule and the wait timer. It is
confined to the vCPU's own access to a lockless region and to a work item
that sends a yield, the kinds of context in which QEMU itself works
without the BQL (section 15).

## 17. Risks and open questions

### 17.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| the disconnected image does not keep SunOS alive: the driver's powered-off path does not apply as inferred | medium | after a stop or a detach the guest panics, losing unsynced writes | scenarios `stop` and `detach` before anything relies on it; the image's values belong to `design-febi.md` and change without a protocol change |
| plan gate FR fails: on a heavy workload one frame takes longer than the monitor's budget, or a command's bytes, one per frame, do (section 12.1) | medium | the console and the monitor freeze for more than 100 ms at a time during heavy CM work | option B (section 16.3), designed in full; `design-timing.md` can also shorten the quantum, which shortens every frame at the cost of more yields (sections 12.1, 12.2) |
| `hw/vme` is not accepted upstream | medium | cm2-qemu rebases its commits onto QEMU's `master` | small changes, qtests, changes 1 to 4 independent; decision Q3 accepts the cost |
| upstream declines vme-remote, or asks for another transport | medium | cm2-qemu carries commit 7 on every rebase, as it does until the RFC is answered; another transport changes the device and one line of the launcher's vector, not the protocol or cm2 | the RFC asks before the device is polished; the device is small, generic and specified, with a qtest; the protocol needs only a byte stream (section 15) |
| review rejects the device's reference to its character device | low | BYE needs another path | the `SocketAddress` alternative owns its socket (section 16.2); a run without BYE ends with its clock unclean, which is safe (section 6.7) |
| a user types `loadvm` in QEMU's monitor during a run | low | the exchange ends: the FEBI is disconnected for the rest of the run, which ends `lost` | the behavior the design states (section 6.4, *Snapshots and loads*; decision M20), test `remote-loadvm`; a run that goes on from a saved state is `cm2-launcher restore`'s |
| QEMU does not validate the snapshot streams it loads, so a crafted one can abort QEMU or make its devices misbehave before vme-remote acts: for example, QEMU loads a `timer/icount/warp_timer` subsection into a QEMU running `sleep=off`, whose warp timer does not exist, and trips an assertion (QEMU `system/cpu-timers.c:143-147, 163-173`; `accel/tcg/icount-common.c:452-456`; `migration/vmstate.c:342-345, 798-850`); a crafted icount shift, instruction count or clock bias overflows QEMU's own clock arithmetic (`accel/tcg/icount-common.c:123-127, 156-159`); and a clock or a bus busy-until time far past the migrated last reply, below the bus's time limit, makes a resumed vme-remote send one valid yield per quantum up to it | low | QEMU aborts, or stalls, on a crafted snapshot | `cm2-launcher restore` loads only key-vouched halves (`design-snapshot.md` invariant SN7); a `loadvm` through the monitor is the user's own action, and it ends the exchange before it loads (section 6.4); the shift's range check and a check of the loaded count and bias belong in QEMU's loader, in one fix written for the project owner to send upstream (decisions M18, M19; `TODO.md`); hardening QEMU's loaders is otherwise QEMU's. The bus cannot refuse a far busy-until time by a range relative to the clock, since none holds in every run: a `system_reset` that cuts a hold short leaves the busy-until time ahead of the clock, and each later cycle that a reset cuts short pushes it further (section 6.3, *Reset during a hold*); it refuses only times at its absolute limit (section 6.1) |
| the character device's 100 us steps on a full send buffer slow bursts of posted writes | low | posting saves less host time than its round trips would cost | `fe-forth-loop`'s posted loop measures it (section 12.4); a larger send buffer on QEMU's end of the pair, which the launcher can set before the spawn, or the `SocketAddress` alternative (section 16.2) removes the steps |
| a QEMU release changes `cpu_pause()` or `cpu_resume()`, the places that resume a CPU (section 6.3), instruction counting, the order of state-change handlers and CPU resumption, how the monitor reads its input, where TCG takes the BQL, whether a QMP command runs only with the BQL, or when `inmigrate` begins and ends | low | holds, the PAUSE, the kept lock or a paired restore break | tests `resume-callers`, `hold-cont`, `remote-pause`, `remote-pause-hold`, `remote-pause-reset`, `remote-pause-stop`, `remote-resume`, `remote-reply-delay` and `remote-monitor-ops` on every rebase; cm2-qemu pins a release |
| a QEMU release adds a timer or a thread that changes guest-visible state from the main loop or without the BQL, in the launcher's configuration | low | guest-visible behavior depends on cm2's reply time (invariant I12) | test `remote-reply-delay` on every rebase |
| a fault during a hold misbehaves | low | wrong trap timing | test `hold-fault` |
| the PAUSE misbehaves (unmeasured) | low | paired snapshots fail to pair | tests `remote-pause`, `remote-pause-hold`, `remote-pause-reset` and `remote-pause-stop`; `design-snapshot.md` discards a pair when QEMU sent a frame, or resumed its guest, after the PAUSE reply and before the launcher read QEMU's half, so a misbehaving PAUSE costs a pair and never makes a wrong one (section 6.4), and the attempt's own `stop` and `cont` leave the VM running as long as the bottom half acts only while the PAUSE is pending and every start of the VM ends it |
| the launcher pairs two halves that do not describe one instant, through a mistake in the drain rule or the control channel's order | low | a paired snapshot that restores into a different run | the order of section 5.9 is one rule in each program; the launcher's tests run the attempt against fakes that delay each side (section 11.2; `design-snapshot.md` §11.4), and the snapshot-continue harnesses compare a restored run with an uninterrupted one (`design-snapshot.md` §11.3) |
| a launcher that dies leaves QEMU running and holding the session | low | the session stays locked until the user ends that QEMU | the next run's refusal names the session and the possible QEMU (section 9.1); the guest's disk stays consistent |
| Ruby is missing, or older than 3.2, on a host | low | the launcher and the tools do not start | `make check-ruby` checks the version; `cm2-emu` and the native API need no Ruby |
| `suninstall` writes the time-of-day chip | medium | without cm2-qemu's clock change, an image's clock runs ahead of its lineage | change 4 of section 15; scenario `clock` checks the guest's date after the build |
| the builder container does not run on the primary host, whose x86-64 emulation is an inference (section 6.13) | medium | the primary firmware configuration cannot be built there | the first build in the container settles it; the backup configuration needs no toolchain, boots the same guests and has tests of its own (section 6.13); the container runs on any x86-64 host with docker (decision M17) |
| a host name longer than the guest's tools take | low | the installation, or an attach, fails for that name | the guest scenarios run with `cmfe`; a scenario with a 63-character name settles it (section 5.7) |
| SunOS installation under instruction counting is slow | medium | build time | measure; nothing else changes |
| at 64 ns the guest's own work after a cold boot spans four times the modeled time it did at 16 ns, so where the machine's idle cost dominates it takes up to four times the host time (section 12.2) | certain | Lisp's host code, a program's set-up and the halt after attach run slower in host time, and a host-time bound set from runs at 16 ns does not hold | every host-time bound of the guest scenarios is set from runs at the entry's rate; C, the host cost of a stepped slot, is the lever, and `fe-coldboot` and `cm2-bench -g N fe-idle-blink` measure it (section 12.4) |
| the guest behaves differently at 64 ns than at 16 ns, the rate of every research run of SunOS and the Thinking Machines software except those of research survey §63 | low | a scenario that passed at 16 ns fails, or a program takes another path | the guest scenarios run at 64 ns; research survey §63 ran SunOS 4.1.4, Lucid Lisp, *Lisp and the cold boot at 64 ns on 8,192 and 65,536 processors with the right results |
| 64 ns misjudges the front ends TMC's software ran on | medium | a program that races the front end against the CM, as the Lisp cold boot does, takes another path than on the real machine | the rate rests on a secondary source's rating, whose basis it does not state, and QEMU's CPU is a later module than a 4/330's running a sun4m kernel, so the guest's instruction count for the same work need not be a 4/330's (an inference); the Lisp cold boot keeps about 6,800 ticks of margin at 64 ns; a measured instruction rate of a Sun-4/330 or 4/370 on SunOS or Lucid code would settle it, and a change is one entry of the table of machines (section 5.7) |
| a QEMU release drops or renames `TI-SuperSparc-II` | low | QEMU refuses to start | `qemu.err` names the model (section 9.1); a rebase of cm2-qemu runs the guest scenarios, and the entry names another model only after the guest scenarios pass with it |
| what the Lisp bands and Thinking Machines' diagnostics take from the CM configuration file is not established (manual §16.6) | low | a guest that runs them finds a key it needs missing or wrong | the generator's golden files follow manual §16.6, which names the keys the C programs do not read; research item 1 (section 17.3) |
| the runtime hard-codes paths beyond research survey §11's working set | medium | programs fail in the image | scenario `coldboot` finds them |
| the guest outlives the observed exchange by more than the clock's allowance, and QEMU then ends without BYE | low | its clock goes backwards once | documented; an allowance of one day |
| large exchange disks read slowly through `/dev/rsd1a` | low | build time | measure |
| Thinking Machines' X clients fail against a modern X server: their `libX11.a` takes no numeric display name, or the CMSR programs and *Lisp's graphics need a visual for their color maps, such as 8-bit PseudoColor, that the server does not offer | certain for *Lisp's graphics on a 24-bit TrueColor screen, such as XQuartz's | for most ranges of image values *Lisp's graphics end in a `floor!!` error instead of drawing | the image's name `host` for 10.0.2.2 makes a numeric display name unneeded (section 6.14), and the numeric name `10.0.2.2:0` worked in research survey §66's runs; the CMSR programs draw on XQuartz's 24-bit screen (§66), and *Lisp's graphics draw on an 8-bit PseudoColor screen, which XQuartz's Xephyr gives as the user-facing documentation says (research survey §68, finding 8, and §69) |
| the X server steps that the user-facing documentation gives are wrong for XQuartz: its TCP listening or its access rule | low | users cannot connect the guest to XQuartz | scenario `x11` against XQuartz on the primary host (section 11.4) |

### 17.2 Decisions

The project owner decided Q1 to M24, and the design follows them. Each
records the choice and its reasons.

**Q1. The write buffer.** cm2-qemu models the 600MP's one-deep write
buffer: a write is accepted at its start and the guest runs on, while the
next cycle, a VFSR read and the write's asynchronous error wait for its
completion (section 6.2). Design §10.2 says accordingly that the front end
makes no later access and reaches no delivery point before a completion,
and lets the guest run on only where the modeled hardware does. It is the
documented behavior [VMEIG pp. 8, 46; S4MARCH §5.6.3], time is machine
state (design §1.2), it costs two rules over the bus's `busy_until`, and
SunOS's asynchronous-error path runs as on the hardware. Holding the CPU
until every write completes, with synchronous write errors, would be
simpler to state and departs from the hardware in both timing and error
reporting.

**Q2. Posting.** Only input-FIFO writes are posted, as design §10.2 says,
under the protocol's minor 1. Posting every write whose reply the guest
cannot observe would save an estimated 2.0 to 3.5 s per cold boot (section
12.2) at the price of a contract change in design §10.2 and
`design-febi.md`, and it needs no change to the frame format. The question
is revisited when `cm2-bench fe-coldboot` has measured the forwarding cost
of a cold boot, estimated at 4.8 to 8.7 s (section 12.2).

**Q3. Layering of the QEMU side, and upstream.** Three layers, a generic
VME bus, the 600MP interface and the forwarding slave, all written for
upstream QEMU. The bus and the interface are offered first, in section
15's order; vme-remote is offered as an RFC once they are merged, and
cm2-qemu carries it as commit 7 until upstream takes it, or for good if
upstream declines. The layers give each rule one home: the bus owns time
order, the bus timer and the daisy chain; the interface owns the decode,
holds, the write buffer and the fault registers; vme-remote owns
forwarding. The test slave tests the first two without cm2, and
vme-remote's qtest tests it without cm2.

vme-remote knows nothing about the FEBI, so it serves anyone who wants
to attach a VME board modeled outside QEMU to QEMU's VME bus. Making it
fit for upstream costs only what makes it generic: a socket character
device for its connection, one refusal status that names the field, a
version string from QEMU's own version, and a specification that names
nothing of cm2, which cm2 keeps and QEMU's copy equals (sections 5.2,
6.4). None of it changes cm2's behavior. Upstream may still decline: a
device whose servers all live outside QEMU is a harder case than a
device model. QEMU's out-of-process device protocols are vfio-user, for
PCI devices [VFIO-USER], and vhost-user, for virtio back ends (QEMU
`docs/interop/vhost-user.rst`), and neither carries a bus cycle with its
timing; Xilinx's Remote Port, the one generic co-simulation protocol
proposed for QEMU, lives in Xilinx's fork [RP] and is not in QEMU
11.1.2 [RP-SERIES]. Declining costs what cm2-qemu does meanwhile,
carrying commit 7 on every rebase (section 15). A free-running mode, for
servers that model no time, has room in HELLO's flags and is built only
when someone asks for it (section 8.1).

Upstream review costs time and may ask for changes, but cm2 waits for
none of it (section 15). Keeping vme-remote out of upstream would save
its review and keep a generic device from anyone else who could use it;
one device with forwarding built into the interface would save the slave
interface but mix forwarding with the hold and fault logic, and every
test would then need a server.

**Q4. The FEBI window's address modifiers.** The window answers 0x3D only,
the supervisor-data A24 modifier that the driver's mappings produce and
the only one observed (research survey §10). A user process reaches the
FEBI through the same supervisor space, because the 600MP's space, not the
CPU's mode, selects the modifier (section 6.2), and a cycle with another
modifier times out, as on a board that does not decode it.
`design-febi.md` owns the placement.

**Q5. The root password.** Empty, as the measured installation sets it
(research-methods §6.1). Nothing opens a connection into the guest:
the optional guest network forwards no port into it, and the datagrams
that can reach a guest UDP port after it has sent one reach no login
service (section 6.14). Its console is a socket in a private directory
or the user's own terminal, so a password would protect nothing that
another user could reach. A fixed password that the console scripts
type, or a random one per image stored in the image directory, would add
a secret to handle and protect nothing more.

**Q6. QEMU waits for cm2 with the BQL held.** vme-remote keeps the BQL
from each frame's stamp to its reply's application, in every context that
sends a frame, and never releases it; the yield timer's callback sends
the yields (section 6.4). The reasons:

- *Correct by construction.* A frame is indivisible for the rest of QEMU,
  so the order of the stream, the consistency of snapshots, the safety of
  BYE and the ordering under record and replay each follow from the BQL
  alone, and invariant I12 needs no list of what may run during a wait.
  Releasing the lock would give back a lock that TCG, a timer callback or
  the main thread took, deep in call chains vme-remote does not own, and
  correctness would rest on a list of contexts, each with a rule of its
  own (section 16.2).
- *A bounded, measured cost.* A frame spans at most one quantum plus one
  bus timeout of modeled time (invariant I1), so the console and the
  monitor wait at most that span times the machine model's slowdown; at
  Q = 1 ms the 100 ms budget allows a slowdown of about 80 (estimate,
  section 12.1). Plan gate FR (section 12.3) is the measured criterion;
  if it fails, option B (section 16.3) is built.
- *Precedent.* QEMU's vfio-user client waits for its server with the BQL
  held (section 15).

Q6 also gives the PAUSABLE flag its rule. Not every yield can pause: one
that `advance` sends arrives inside an instruction, and one sent while
the CPU is held or the VM is stopping cannot stop the guest at that point
(section 6.4). cm2 must know which before it decides, because its reply,
PAUSE included, is part of the recorded stream (invariant I5) and cannot
be taken back, and QEMU refuses a PAUSE it cannot honour by ending the
exchange (DETACH reason 4). With the lock kept, the rule is short: the
flag marks a yield that the timer's callback sends while the CPU runs.

**M7. Trust in image manifests.** A manifest carries a tag, an HMAC under
the per-user key that also authenticates paired snapshots (design §2.4),
with a label of its own (section 5.4). `cm2-launcher image-seal` writes
it, and the launcher boots only tagged images; an image from elsewhere needs
`cm2-launcher image-seal -a`, which says that its contents are unchecked
(section 5.4). An image reaches QEMU's qcow2 parser, which is no more
hardened than its snapshot loader, and design §2.4 refuses QEMU snapshots
from elsewhere for that reason; the tag also makes `guest-clock-end` and
the guest-configuration hash claims that only this user's launcher can
have written. The
cost is that the key must exist before an image is built and that sharing
an image takes an explicit step. Untagged manifests, checked only against
the image and the guest configuration, would boot any consistent image.

**M8. Firmware.** The front end supports two firmware configurations
(section 6.13). The primary is the patched OpenBIOS, which has the 600MP's
`vme` node and a fixed SCSI probe, as the real PROM's device tree does,
and runs with no script. The backup is QEMU's bundled OpenBIOS with the
NVRAM script, supported with tests of its own; it is measured, needs no
cross toolchain, and boots the same guests. The research tools keep their
own use of the script. The launcher tells the two apart by the
firmware's entry in its table of known firmware and passes the script
exactly when the
firmware lacks the node (invariant I11), so supporting both costs one
more test configuration. `plan.md` says which configuration each stage
uses.

**M9. The exchange-disk reader's language.** Ruby, in the front-end tools'
library, standard library only, with property tests (section 10.2). The
reader writes files for the user and holds no machine state, so it falls
outside the rule that code parsing input for the machine is C (section
3.4; design §2.4). Ruby rules out memory errors, which leaves logic
errors in paths, links and limits, and the rules of section 10.2 and the
property tests address those equally in either language. A C reader
would add a fuzz target and a C program for work that touches no machine
state.

**M10. A fetch from the FEBI window.** A guest that executes from the
window stalls at that instruction whenever its fetch is held, that is,
whenever the fetch's cycle completes later than the clock: each attempt
is one bus cycle and one hold, QEMU takes interrupts between attempts,
and the clock advances, so only that instruction is stuck (section 6.3).
This is a documented limitation, covered by test `vme-master-fetch`.
The reasons: no known software executes from the FEBI's
registers, which the driver maps to read and write them (manual §10), and
the stall needs no QEMU patch beyond the interface itself. The rejected
alternative, turning a held fetch into a bus error, would take a patch to
TCG's core, maintained on every rebase (section 16.2). The hardware runs
such an instruction once its fetch completes (*inference*, section 6.3),
so either behavior differs from it only for a guest that executes from
the window.

**M11. The base release's programs.** The image installs the CMSS 6.1
programs that ARC611's tree does not replace and that tape 1 holds intact,
41 of them, then ARC611's tree over them (section 6.9).
- TMC's installation order puts the patch on after the release (TB92
  p. 1; II611 p. 3). *Inference:* a 6.1.1 site kept these programs.
- Among them is `cm-config-lookup`, which the base system configuration's
  script header and `cmman` run (manual §16.6).
- So are user commands such as `cmcoldboot`, `cmdetach`, `cmfinger`,
  `cmps` and `cmusers`. Installing ARC611's tree alone would leave a guest
  without them.

The cost is a third archive of 283 MiB and a small reader for its tape
image. The reader puts a block of zeros in each lost record's place, so
the tar archive inside walks like an undamaged one (research survey §41),
and the recipe pins the result's hash and each member's.

**M12. The machine knows nothing about its front end.** `cm2-emu`
serves felink on a descriptor it inherits and keeps a control channel
with the program that started it, and it knows nothing about QEMU,
SunOS, images, sessions, the guest clock, QMP, the per-user key or the
front-panel viewer's process (design D30). The `cm2-launcher`, in Ruby,
runs the full-system front end: it builds QEMU's vector, checks images
and sessions, keeps the guest clock, holds the key, speaks QMP and pairs
snapshots, generates the guest's configuration files, starts the viewer
and writes the result file (section 3.4). A real CM-2 served whatever
front end spoke to its FEBI; so does `cm2-emu`, whether QEMU, a native
host program or a test harness drives it, and what one front end needs
changes without touching the machine. The cost is a second program, a
control channel of eight kinds of report and three requests (section 5.9), and a wait of about a second while the machine writes its half of
a paired snapshot the user asked for (section 12.3). A launcher in C,
inside the emulator's program, would make the machine's program change
with every front end (section 16.2). The project owner named the
emulator's program `cm2-emu`: it says what the program is, the machine
emulated as a device, and the user's command stays `cm2-launcher`. The
launcher's design is part of this document, which owns the full-system
front end.

**M13. One launcher configuration, passed as flags.** The project owner
asked to "have all settings in launcher config" and that the launcher
"passes as cmd line arguments to cm2emu", and, of `cm2-emu`'s file form,
to "keep -c in cm2_emu as well for convenience", while the "launcher
should pass flags via command line arguments". So one file, the launcher
configuration, describes a run: its `machine.` keys hold the cm2
configuration's settings and its `frontend.` keys QEMU's machine, the
guest's memory, its host name and the time-report interval (section
5.7). The launcher hands each `machine.` setting to `cm2-emu` as
`-s KEY=VALUE` and builds QEMU's vector from the `frontend.` keys; it
writes no configuration file for either child. The file uses the cm2
configuration's syntax, so it adds no format, and the machine's parser
stays the one judge of the machine's settings. The configuration hash,
and so the machine's identity in `ready`, recordings and snapshots,
covers the CM-2's settings alone and does not depend on the form that
gave them (invariant I15). The front end's settings are recorded on the
launcher's side: the identity records the machine and the memory, the
guest-configuration hash the host name, and a paired snapshot the
identity (section 5.7). The owner also settled the file's scope and its
keys' values. The file holds only what the machine and the front end
are; a run's choices and the host's tool paths stay flags and
environment variables. The bus timer's period is no key: the launcher
derives it from `frontend.machine` through its table of machines, since
QEMU's model builds it in. The host name takes RFC 952's characters and
RFC 1123's length, narrowed to one lowercase label that begins with a
letter, and the machine and the memory only the values a measurement
supports (section 5.7). Keys of the cm2 configuration for the front end
would make the machine's configuration describe QEMU, constants of the
launcher would leave a user no way to vary them, and a key for the bus
timer would let a user give a period that contradicts the machine
`frontend.machine` names (section 16.2).

**M14. The launcher starts the front-panel viewer.** With `-P`, the
launcher spawns the viewer, `cm2-emu` writes the lights to one more
inherited descriptor, and the viewer draws its token and reports its
URL to the launcher, which prints it, writes `panel.url` and fills the
result's `panel` line from the viewer's exit (section 6.8;
`design-panel.md` §6.9). The launcher already spawns, watches and reaps
its children in one loop, so the viewer is one more child of a loop
that exists, and `cm2-emu` keeps no process control, port, token or
readiness wait (design D30). The cost is a viewer that a native front
end must start itself if it wants a panel; the frames on the descriptor
are all it needs (`design-panel.md` §5.4). `cm2-emu` spawning the
viewer would put orchestration back into the emulator (section 16.2).

**M15. HELLO's instruction time is optional.** HELLO's `instruction_ns`
is the front end's time per guest instruction when it counts
instructions, and 0 when it does not (`vme-remote.rst` *HELLO*). The
machine accepts any value and records it in the stream and the
recording's header; it checks the window, its address modifiers, the
quantum and the bus timer, which bound every access and yield of the
stream without a rate (sections 5.2, 5.3, 6.5, 6.6). So a native client,
a host program that drives the FEBI without emulating a CPU, connects
without inventing an instruction rate, while QEMU under TCG, which runs
only with `-icount`, always sends 2^N, and its recordings say so; QEMU
under the qtest accelerator counts no instructions and sends 0, as a
native client does (section 6.4). Requiring instruction counting would
refuse such a client for a value the machine does not compute with
(section 16.2). Only a resuming HELLO is held to a rate, the saved
stream's, so that a resumed recording names the rate its front end
runs at (section 6.6).

**M16. The letters `-s` and `-1`.** The project owner kept
`-s KEY=VALUE` as `cm2-emu`'s flag for one setting of the cm2
configuration, and chose `cm2-launcher run -1` for a single-user boot. `-s` is
therefore the one letter with two meanings in the tree: a setting in
`cm2-emu`, and a symbol file in the native tools `cm2-dis` and
`cm2-bench` (section 7.3). No command takes both, so no command line
reads two ways, and every other letter keeps the one meaning the style
guide asks for (`docs/style.md`, "Keep each letter's project-wide
meaning"). Another letter for a setting would keep `-s` to one meaning,
at the cost of a less familiar flag for the form the launcher uses on
every run. `-1` makes the firmware boot SunOS single-user, as
`boot ... -s` does at its prompt (section 6.13, *Booting*), so a user
reaches a single-user shell without stopping at the firmware prompt; it
is `cm2-launcher run`'s alone, and a restore, which boots nothing, has no `-1`
(section 7.1).

**M17. The patched firmware's toolchain.** cm2-qemu builds the patched
OpenBIOS in OpenBIOS's own builder container,
`ghcr.io/openbios/openbios-builder:master`, pinned by digest (section
6.13). It is the environment in which OpenBIOS's CI builds sparc32
(`roms/openbios/.github/workflows/main.yml`), so the firmware builds as
upstream's does; it needs only docker and colima, which the primary host
has from Homebrew (research survey §12); and the digest fixes its
contents. On Apple Silicon it runs under x86-64 emulation (*inference*,
section 6.13), which a firmware build tolerates, and users never build
firmware. A source build of binutils and GCC would control every version
but has never been built on macOS, and crosstool-ng would build the same
toolchain from a configuration that cm2-qemu would maintain (section
16.2).

**M18. vme-remote's upstream terms.** The project owner decided four
things about offering vme-remote upstream:

- *The maintainer.* Stanislav Sedov is the maintainer in the
  `MAINTAINERS` entry for the device and its two documents (section
  15).
- *The specification's license.* `docs/interop/vme-remote.rst` is
  GPL-2.0-or-later, the license QEMU gives every file that names no
  other (QEMU `LICENSE`), and carries the copyright line
  "Copyright (c) 2026, Stanislav Sedov", in the form of cm2's
  `LICENSE`. QEMU carries the text as its own documentation, with no
  license of its own to argue for. It is not in cm2's tree: cm2's
  code implements the protocol and does not derive from the text, and
  nothing in cm2 is generated from it (design §2.1, §10.3).
- *QEMU's instruction-counting checks.* The fixes for the two gaps that
  this design found in QEMU, the option check that lets `shift=auto`
  through with `sleep=off` or `align=on` and the shift a snapshot loads
  unchecked (section 6.4), are standalone patches that the project owner
  sends upstream separately, kept on their own branches of cm2-qemu,
  outside its nine numbered commits (section 15).
- *The specification's role.* `docs/interop/vme-remote.rst` is the
  protocol's normative text, which the list of document roles in
  `CLAUDE.md` records.

**M19. QEMU checks a loaded instruction count and bias.** The
standalone patch that refuses a loaded icount shift out of range
(decision M18) also checks the `timer/icount` section's instruction
count and clock bias, which QEMU loads unchecked (QEMU
`system/cpu-timers.c:202-217`) and a crafted pair of which overflows
`icount_to_ns()` or the sum that `icount_get_locked()` forms
(`accel/tcg/icount-common.c:123-127, 156-159`; section 10.6). A
post-load hook on `timer/icount`, which runs after the section's shift
subsection has loaded (QEMU `migration/vmstate.c:388-393`), refuses a
negative count, a count that overflows when shifted, and a bias whose
sum with the shifted count overflows. The gap is the same loader's and
of the same kind as the shift's, so one patch makes one review; a patch
of its own would cost a second review, and leaving the pair to QEMU
would leave the overflow in every QEMU. Neither cm2 nor vme-remote
depends on it: the bus and vme-remote keep their own arithmetic in
range whatever the clock reads (sections 6.1, 6.4), and the patch stays
outside cm2-qemu's series (section 15).

**M20. A snapshot loaded into a running QEMU ends the exchange.** A
`loadvm` typed in QEMU's monitor during a run, like any snapshot load
inside QEMU, ends the exchange in the load's reset, so the FEBI stays
disconnected for the rest of the run and the run ends `lost` (section
6.4, *Snapshots and loads*; section 9.1). The machine does not go back
with QEMU's state, so after such a load the guest no longer matches the
FEBI it talks to, and keeping the exchange would take the mechanism
that section 16.2 sets out and rejects. A run that goes on from a saved
state is `cm2-launcher restore`'s, which loads both halves of a pair that the
per-user key vouches for.

**M21. A machine reset during a snapshot attempt costs the attempt.** A
`system_reset` typed while the launcher takes a paired snapshot ends
the device's PAUSE, since the device sends the bus reset to the server
at once; the attempt's `check` finds that frame, the launcher reports
the snapshot not taken, and the user asks for it again (section 6.4,
*How the PAUSE ends*; `design-snapshot.md` §6.3). The PAUSE withholds
yields alone: withholding the reset as well would keep the pair at the
cost of a second withheld frame, whose time travels with the PAUSE,
for an attempt that one more request repeats (section 16.2).

**M22. No migration blocker.** vme-remote registers no migration
blocker. QEMU saves its state while the exchange is attached and no
PAUSE is pending, as a `savevm` for debugging or a plain migration
does, and a QEMU that loads that state closes the device's connection
and serves its image with no exchange (section 6.4, *Snapshots and
loads*). Every load of such a state has a defined end that harms
neither side; a paired snapshot never meets the case, since its
migration follows a PAUSE; and a blocker would refuse a `savevm` until
the exchange had ended. If upstream review asks for a blocker, the
device's `pre_save` hook refuses such a save instead (section 15).

**M23. An optional guest network, for X.** The launcher offers QEMU's
user-mode network on the guest's on-board Ethernet, so that Thinking
Machines' graphical programs draw on an X server on the user's host. A
few launcher arguments cover C*'s CMSR programs and *Lisp's graphics
demos with no device model; a model of the CM-2's framebuffer (manual
§11.3) is a separate design, `design-framebuffer.md`. The project owner
decided four points:

1. **The reach is accepted.** The guest reaches everything on the
   host's loopback interface, the front-panel viewer behind its token
   and other local services among them, and the Internet, with the
   host's local network, if someone adds a route inside SunOS. The
   project's hygiene posture accepts it for an option that is off by
   default (design §10.3; section 10.6), and `restrict=on` with a
   forwarding rule, which would narrow it, is not used.
2. **No paired snapshot of a network run.** `-O` with `-N` is refused,
   and `cm2-launcher restore -N` attaches the network to any paired snapshot.
3. **The network's files in every image.** Every image carries
   `/etc/hostname.le0` and its `/etc/hosts`, so one image serves runs
   with and without the network.
4. **A flag alone.** `-N` selects the network for one run, and no key
   of the launcher configuration does.

The rest is section 6.14's design.

**M24. The front end's speed is its machine's.** The project owner
decided that the full-system front end runs at 64 ns per guest
instruction, close to a Sun-4/330, a front end that TMC's Paris 6.1
timings name, and that the rate is the front end's own: a field of the
launcher's entry for the front-end machine, beside its QEMU model, its
CPU, which the vector passes with `-cpu`, and its bus timer. The
launcher passes it to QEMU as the `-icount` shift, QEMU reports it in
HELLO, and `cm2-emu` writes it into each recording's header, as it
writes the bus timeout; the cost model holds no rate (section 5.7;
design D31; `design-timing.md` §6.8). So a research run at another rate
records what it ran at, and no cost-model version changes with the
front end. The price is one header field, in recording format version
3 (section 8.1). At 16 ns, the rate of the research runs, TMC's Lisp
cold boot resets the sequencer before ROUTER-INIT-CODE ends, the
router's tables stay half written and the first send never returns; at
64 ns the routine ends first with about 6,800 to 7,300 ticks to spare
(research survey §63). No source gives the emulated 600MP's instruction
rate on this code, so the rate is that of the front ends TMC's own
timings name. The cost is host time: where the guest computes and the
CM idles after a cold boot, the same guest work spans four times the
modeled time, and the machine's host time for it grows fourfold
(section 12.1).

### 17.3 Open questions

No question waits on the project owner. **Research items** that no user
decision settles:

1. **What the Lisp side takes from the CM configuration file.** Manual
   §16.6 gives both configuration files' formats as the 6.1.04 C
   programs read them, what `cm-update-config` checks and what a missing
   key does (research survey §35); the generator's golden files are
   written from it (section 6.9). Open: what the Lisp bands and
   Thinking Machines' diagnostics take from the file, among them the
   keys the C programs never read (manual §22 question 29). It matters
   only for guests that run them. No public copy of the *CM System
   Administrator's Guide*, version 6.1, which describes the file, is
   known (research survey §37). The leads are tape 2's Lisp sources
   (evidence map check 25), static analysis of `cm-config-lookup` and a
   string search of the base tape's other runtime programs (research
   survey §37, finding 11; manual §22 question 29).
2. The runtime's paths beyond research survey §11's working set, apart
   from the configuration readers' own, which manual §16.6 gives;
   scenario `coldboot` finds them.
3. The 600MP's implementation number and the pulse of the control
   register's R bit (section 6.2).
4. Whether `suninstall`'s "accept the current time" writes the
   time-of-day chip (section 6.7).
5. Whether SunOS 4.1.4 treats an unclaimed acknowledge as spurious, as
   NetBSD does (section 6.2).
6. Whether SunOS 4.1.4 boots with the real PROM's `reg` sizes in the NVRAM
   script's node, 0xc and 0xe instead of the research script's 0x10
   (section 7.5).

## 18. References

- [AVATAR2] avatar2, `avatartwo/avatar2` commit 56a90cfe, and avatar-qemu,
  `avatartwo/avatar-qemu` commit 55352b5b2f790d8cae6e17271df577d839ed2c23,
  GitHub; remote memory forwarding over POSIX message queues.
- [BSD43] 4.3BSD, `usr/src/sys/h/param.h`, SCCS revision 7.1 (Berkeley)
  6/4/86: `MAXHOSTNAMELEN` is 64. Read 2026-10-26 at
  <https://www.tuhs.org/cgi-bin/utree.pl?file=4.3BSD/usr/src/sys/h/param.h>.
- [CM2-QEMU] cm2-qemu, the fork of QEMU's git repository of section 15
  (branch `master`), and the archived patch-set repository that preceded it,
  cm2-qemu-patches, whose commit hashes cited here are commits of that
  repository. The patch set for QEMU 11.1.2, read 2026-10-23: patch 3
  (`target/sparc/translate.c`, `target/sparc/ldst_helper.c`,
  `sparc_bypass_attrs`), patch 5 (`hw/vme/vme.c`,
  `vme_bus_check_completion`), patch 6 (`hw/sparc/sun4m_vme.c`,
  `sun4m_vme_hold`; `hw/sparc/sun4m.c`), patch 7 (`hw/vme/vme-remote.c`),
  its `build.sh`, and the test harness in `tests/`, which are commits 3, 5,
  6 and 7 of the fork and its `cm2/` directory; and, read 2026-10-26,
  commit a69cf87, the socket-channel build, patch 0001 (`qemu_chr_fe_write_all()` and `qemu_chr_fe_read_all()` on the
  interface's `febi` socket character device); and, read 2026-10-26,
  commit 4553d6952179c3f1bf5e1af8b46c2368fe699410 (patch 7: HELLO
  carries the instruction time, BYE is capped at the next yield; test
  `remote-bye-bound`); and, read 2026-10-28, commit 9aad5e52bb4b (patch
  9: `LDFSR` and `STFSR` on sparc32), whose nine patches name neither
  the LANCE nor its DMA channel; and, read 2026-10-29, commit 3afbc5e
  (`build.sh` configures QEMU with `--enable-slirp`), whose installation
  `cm2-qemu-install/3afbc5e0534b` on the primary host lists `user`
  among `-netdev help`'s backends and links Homebrew's
  `libslirp.0.dylib` (`otool -L`).
- [DEVPROXY] lowRISC, QEMU fork for OpenTitan, `lowRISC/qemu` commit
  d7655281a649abb339f5267f0b9e05329b3cee6d, `docs/opentitan/devproxy.md`.
- [LIBSLIRP] libslirp, the user-mode network library QEMU links. The
  primary host links Homebrew's 4.9.5, whose `COPYRIGHT`, `LICENSE`
  (BSD-3-Clause) and SPDX bill of materials were read on the primary
  host, 2026-10-28. The source cited is that release, tag `v4.9.5`,
  commit 390848f47391f412451b2d259d8527fabb51e5e3 of the mirror
  `github.com/qemu/libslirp` (the freedesktop.org repository refused
  automated reads), read 2026-10-29: `src/socket.c`
  (`sotranslate_out4`: a connection to the host address goes to the
  host's loopback address unless host loopback is disabled;
  `sorecvfrom`, which passes a datagram on with its sender's address;
  `sosendto`), `src/udp.c` (`udp_input`, which finds a guest's UDP
  socket by the guest's address and port alone), `src/socket.h`
  (`SO_EXPIRE`, 240,000 ms), `src/state.c` (`slirp_state_save`: only
  the sockets of `guestfwd` rules are saved; MIT), `src/ip6_icmp.c`
  (`icmp6_post_init` and `ra_timer_handler`, which arm the router
  advertisement timer at a random interval, `NDP_Interval`) and
  `src/ip6_icmp.h` (`NDP_MaxRtrAdvInterval`, 600,000 ms, and
  `NDP_MinRtrAdvInterval`, a third of it).
- [MAME-VME] MAME, `mamedev/mame` commit
  d2375214e240e5a4103216d8627c6b64a845e1fb, `src/devices/bus/vme/vme.h`
  (BSD-3-Clause, Joakim Larsson Edström).
- [NETBSD-VME] NetBSD, `sys/arch/sparc/dev/vme_machdep.c` rev. 1.78
  (2024-05-13), `vmeattach_iommu` and `vmeintr4m`; `sys/dev/vme/vmereg.h`
  rev. 1.8 (as cited in research survey §10).
- [QBOX] Qualcomm, `quic/qbox` commit
  0a66507c5d8af7a0cd997a2517364a6b678e529e, and libqemu,
  `qualcomm/qemu` commit 6ef1d0ee35929a157e8027db8d246412ee0df95c.
- [QEMU] QEMU 11.1.2 release tarball, unpatched (its SHA-256 was in the
  `build.sh` of cm2-qemu-patches), read 2026-10: `LICENSE` (points 1 and 2),
  `accel/tcg/cpu-exec.c` (`cpu_exec`, `cpu_exec_loop`, `cpu_tb_exec`,
  `helper_lookup_tb_ptr`), `accel/tcg/cputlb.c` (`io_prepare`,
  `do_ld_mmio_beN`, `do_st_mmio_leN`, `cpu_ldl_code_mmu`),
  `accel/tcg/icount-common.c` (`icount_get_raw_locked`,
  `icount_get_locked`, `icount_to_ns`, `icount_round`,
  `icount_start_warp_timer`, `icount_configure`, `MAX_ICOUNT_SHIFT`),
  `accel/tcg/tcg-accel-ops-icount.c` (`icount_handle_deadline`,
  `icount_process_data`), `accel/tcg/tcg-accel-ops-rr.c`
  (`rr_cpu_thread_fn`, `rr_wait_io_event`, `rr_force_rcu`),
  `accel/tcg/tcg-all.c`, `accel/tcg/translate-all.c` (`tb_gen_code`),
  `accel/tcg/translator.c` (`gen_tb_start`, `translator_ldl_end`),
  `accel/tcg/watchpoint.c`, `backends/tpm/tpm_emulator.c`
  (`tpm_emulator_ctrlcmd`, `tpm_emulator_inst_finalize`), `block.c`
  (`path_has_protocol`, `bdrv_img_create`), `block/qcow2.c`
  (`qcow2_do_open`), `block/qed.c`, `block/throttle-groups.c`,
  `chardev/char.c` (`char_finalize`, `qemu_chr_be_can_write`,
  `qemu_chr_write_buffer`, `qemu_chr_write`, `qemu_chr_new_from_opts`,
  `qmp_chardev_change`, `qmp_chardev_remove`, `qemu_chr_cleanup`),
  `chardev/char-fe.c` (`qemu_chr_fe_write`, `qemu_chr_fe_write_all`,
  `qemu_chr_fe_read_all`, `qemu_chr_fe_disconnect`), `chardev/char-fd.c`
  (`fd_chr_read`, `fd_chr_read_poll`), `chardev/char-mux.c`
  (`mux_chr_accept_input`, `mux_chr_can_read`), `chardev/char-socket.c`
  (`tcp_chr_read_poll`, `tcp_chr_read`, `update_ioc_handlers`,
  `tcp_chr_hup`, `tcp_chr_recv`, `tcp_chr_sync_read`,
  `tcp_chr_disconnect`, `tcp_chr_disconnect_locked`,
  `char_socket_class_init`), `cpu-common.c` (`process_queued_cpu_work`),
  `docs/about/deprecated.rst` ("`-mon` option (since 11.1)"),
  `docs/conf.py` (`source_suffix`), `docs/devel/reset.rst` ("Multi-phase
  mechanism"), `docs/interop/index.rst`, `docs/interop/qcow2.rst`,
  `docs/interop/vhost-user.rst`, `docs/interop/vfio-user.rst`,
  `docs/meson.build`, `gdbstub/system.c`, `hw/acpi/core.c`,
  `hw/char/escc.c` (`serial_can_receive`), `hw/core/cpu-common.c`
  (`cpu_common_realizefn`, `parse_cpu_option`), `hw/core/cpu-system.c`
  (`cpu_translate_for_debug`), `hw/core/qdev-hotplug.c`,
  `hw/dma/sparc32_dma.c`, `hw/intc/slavio_intctl.c`, `hw/nvram/fw_cfg.c`
  (`fw_cfg_mem_realize`), `hw/ppc/spapr_rng.c`,
  `hw/remote/mpqemu-link.c` (`mpqemu_msg_send`, `mpqemu_read`,
  `mpqemu_msg_send_and_await_reply`), `hw/remote/proxy.c`,
  `hw/rtc/m48t59.c`, `hw/sparc/sun4m.c` (the SS-600MP's machine
  definition, its default CPU, `CFG_ADDR`), `hw/sparc/sun4m_iommu.c`,
  `hw/timer/hpet.c`, `hw/tpm/tpm_tis_common.c` (`tpm_tis_mmio_read`),
  `hw/vfio-user/device.c` (`vfio_user_device_io_region_read`),
  `hw/vfio-user/pci.c`, `hw/vfio-user/proxy.c` (`vfio_user_send_wait`),
  `include/exec/memattrs.h`, `include/migration/vmstate.h`
  (`VMSTATE_WITH_TMP`), `meson_options.txt` (`pkgversion`),
  `migration/cpu-throttle.c` (`cpu_throttle_thread`), `migration/colo.c`
  (`colo_incoming_process_checkpoint`), `migration/migration-hmp-cmds.c`
  (`hmp_loadvm`), `migration/migration.c`
  (`process_incoming_migration_bh`, `process_incoming_migration_co`),
  `migration/savevm.c` (`save_snapshot`, `load_snapshot`,
  `snapshot_load_job_bh`, `qmp_xen_load_devices_state`,
  `savevm_state_handler_insert`, `qemu_loadvm_section_start_full`,
  `qemu_loadvm_state_main`), `migration/vmstate.c`
  (`vmstate_load_state`, `vmstate_subsection_load`),
  `monitor/hmp-cmds.c` (`memory_dump`), `monitor/hmp.c`
  (`monitor_hmp_complete`), `monitor/monitor.c` (`monitor_can_read`),
  `monitor/qmp-cmds.c` (`qmp_stop`, `qmp_cont`), `os-posix.c`
  (`os_setup_early_signal_handling`), `qapi/block-core.json`
  (`BlockdevOptionsGenericCOWFormat`), `qapi/qmp-dispatch.c`
  (`do_qmp_dispatch_bh`), `qemu-img.c` (`img_create`),
  `scripts/checkpatch.pl`, `scripts/meson-buildoptions.sh`
  (`--with-pkgversion`), `scripts/qemu-version.sh`, `system/cpus.c`
  (`cpu_is_stopped`, `cpu_pause`, `cpu_resume`, `do_vm_stop`,
  `pause_all_vcpus`, `qemu_in_main_thread`, `qmp_pmemsave`,
  `resume_all_vcpus`, `vm_prepare_start`, `vm_stop`),
  `system/cpu-timers.c` (`icount_shift_state_needed`,
  `icount_vmstate_shift`, `warp_timer_state_needed`,
  `icount_vmstate_warp_timer`), `system/main.c`, `system/memory.c`
  (`memory_region_enable_lockless_io`), `system/physmem.c`
  (`prepare_mmio_access`), `system/qdev-monitor.c` (`qmp_device_add`,
  `hmp_device_add`), `system/qtest.c` (`qtest_process_command`, its
  `clock_step`), `system/rtc.c` (`qemu_timedate_diff`,
  `configure_rtc_base_datetime`), `system/runstate.c`
  (`main_loop_should_exit`, `qemu_cleanup`, `qemu_main_loop`,
  `qemu_system_reset`, `qemu_system_shutdown`, `qemu_init_subsystems`,
  `qemu_vmstop_requested`, `qemu_run_exit_notifiers`,
  `qemu_system_wakeup_request`, the table of run-state transitions),
  `system/vl.c` (`chardev_init_func`, the call of `cpu_timers_init`
  before `qemu_create_machine`, `monitor_parse`,
  `qemu_machine_creation_done`, `qmp_x_exit_preconfig`, the parsing of
  `-incoming`), `target/sparc/cpu.c` (the CPU models, the SuperSPARC
  ones with and without an MXCC), `target/sparc/ldst_helper.c`
  (`helper_ld_asi`, `helper_st_asi`), `target/sparc/mmu_helper.c`
  (`sparc_cpu_tlb_fill`), `target/sparc/translate.c` (`resolve_asi`),
  `tests/qtest/vhost-user-test.c`, `util/aio-posix.c`, `util/async.c`
  (`aio_ctx_check`), `util/datadir.c` (`qemu_find_file`),
  `util/keyval.c`, `util/main-loop.c` (`main_loop_wait`),
  `util/qemu-option.c`, `util/qemu-sockets.c` (`socket_get_fd`),
  `util/qemu-timer.c` (`qemu_clock_enable`, `qemu_clock_run_all_timers`,
  `qemu_clock_use_for_deadline`, `qemu_clock_advance_virtual_time`),
  `util/rcu.c` (`drain_call_rcu`, `synchronize_rcu`,
  `wait_for_readers`), `util/throttle.c`, `MAINTAINERS`;
  `pc-bios/openbios-sparc32`; OpenBIOS 1.1 as bundled in it,
  `roms/openbios/drivers/esp.c`, `roms/openbios/libc`,
  `roms/openbios/Makefile.target`,
  `roms/openbios/config/scripts/switch-arch`,
  `roms/openbios/docker/Dockerfile.builder`,
  `roms/openbios/.github/workflows/main.yml`; and, read 2026-10-28 for
  the guest network (section 6.14): `hw/sparc/sun4m.c`
  (`sparc32_dma_init`, the SS-600MP's `le_base`), `net/net.c`
  (`qemu_macaddr_default_if_unset`, `qemu_find_nic_info`,
  `net_param_nic`), `net/slirp.c` (`slirp_guestfwd`, the timers, the
  savevm registration; no use of `disable_host_loopback`),
  `migration/savevm.c` (the refusal of an unknown section;
  `qemu_loadvm_state`), `system/vl.c` (`default_net`, which
  `-nodefaults` clears, `:1362-1366`) and `qemu-options.hx` (`-netdev
  user`: `net`, `host`, `dns`, `restrict`, `hostfwd`, `guestfwd`).
- [QEMU-MP] QEMU 11.1.2, `docs/system/multi-process.rst` and its Kconfig
  dependencies.
- [RFC952] K. Harrenstien, M. Stahl and E. Feinler, *DoD Internet Host
  Table Specification*, RFC 952, October 1985; ASSUMPTIONS, item 1:
  names of at most 24 characters from letters, digits, minus and period,
  the first a letter and the last neither minus nor period, with case
  ignored. Read 2026-10-26 at <https://www.rfc-editor.org/rfc/rfc952>.
- [RFC1123] R. Braden, ed., *Requirements for Internet Hosts --
  Application and Support*, RFC 1123, October 1989; §2.1: a host name
  may begin with a digit, and hosts must handle names of up to 63
  characters and should handle up to 255. Read 2026-10-26 at
  <https://www.rfc-editor.org/rfc/rfc1123>.
- [RP] Xilinx, Remote Port: QEMU fork `Xilinx/qemu` commit
  488775712d92e26f0bae2af8993a2f073371004b and `Xilinx/libsystemctlm-soc`
  commit 788e8b24b5d658780a55e97511082b1540fe92ab; protocol version 4.3.
- [RP-SERIES] Ruslan Ruslichenko, "hw/core: Introduce Remote Port
  Co-simulation Protocol", qemu-devel, v1 of 2026-02-05 (29 patches) and
  v2 of 2026-09-15 (20 patches; patchew
  20260915160044.345788-1-ruslichenko.r@gmail.com).
- [RUBY-OPENSSL] Ruby's `openssl` extension 4.0.2, as shipped with
  Homebrew Ruby 4.0.7: the reference documentation of
  `OpenSSL.fixed_length_secure_compare`, read with `ri` on the primary
  host, 2026-10-26; the project's documentation is at
  <https://ruby.github.io/openssl/>.
- [RUBY-EXEC] Ruby 4.0.7, the reference documentation of `Kernel#exec`,
  whose argument forms `Process.spawn` shares, section "Argument
  exe_path": the two-element array form invokes the executable directly
  and uses no shell. Read with `ri` on the primary host, 2026-10-26;
  also at <https://docs.ruby-lang.org/en/master/Kernel.html>.
- [S4MARCH] Sun Microsystems, *Sun-4M System Architecture*, spec.
  950-1373-01, rev. 50, 19 July 1991; §3.2.1, §4.4.1, §4.4.2, §4.4.3,
  §4.4.5, §5.6, §5.7.3.1, §6.3, §7.1, §9.5, §10.4. Kept in
  `historical/sun4m-arch/` (research survey §9).
- [S4MPG] Hal L. Stern, *sun4m Architecture Porting Guide*, rev. 2.0,
  10 August 1992; §1.1 (research survey §9).
- [SIMBRICKS] SimBricks, `simbricks/qemu` commit
  8aee6fd805615fb836677162a5c49dd72bdf5504, `hw/misc/simbricks_pci.c`.
- [SUN3] 54weasels, "[PATCH 5/7] hw/m68k: Overhaul Sun-3 MMU and Boot PROM
  mapping", qemu-devel, 2026-05-03 (Message-ID
  20260503015756.99176-6-54weasels@gmail.com), `hw/m68k/sun3mmu.c`: page
  types `SUN3_PGTYPE_VME_D16` and `SUN3_PGTYPE_VME_D32`. Read at
  <https://marc.info/?l=qemu-devel&m=177778801518088>.
- [SUNOS414-CD] The SunOS 4.1.4 (Solaris 1.1.2) CD, the Internet
  Archive dump that the image builder takes (section 6.9; SHA-256
  `559c8455...`), kept in `historical/sunos-4.1.4-cd-ia/`, read as data
  2026-10-28: the prototype root `EXPORT/EXEC/PROTO_ROOT_SUNOS_4_1_4`, a
  tar archive (SHA-256 `882435ab63fa38bd4c58926c0588d82327cba7dac7a598a56e455af4c33e55a3`),
  members `etc/rc.boot` (SCCS 1.44 90/11/02; `netmask +` for each
  interface a `hostname.IF` file names), `etc/rc.local` (`ifconfig -a
  netmask + broadcast +` at a multi-user start; `in.routed`),
  `etc/rc.single`, `etc/hosts` and `etc/netmasks` (Sun's sample
  entries); the manual pages `EXPORT/SHARE/SUNOS_4_1_4/MANUAL`, a tar
  archive (SHA-256
  `b3aa321ec72df2262f1f14046c4cacac8c025b10d4608c0181198a9666a10600`),
  read 2026-10-29, members `share/man/man5/netmasks.5` (1.11 90/02/15:
  a network number and its mask in dot notation, such as `128.32.0.0
  255.255.255.0`) and `share/man/man8/ifconfig.8c` (1.36 91/10/14:
  `netmask +` looks the network number up in `/etc/netmasks` when NIS
  is not running); and the OpenWindows user archive
  `EXPORT/EXEC/SUN4_SUNOS_4_1_4/OPENWINDOWS_USERS` (SHA-256
  `9bc66cc0890a85dea953772f54ae96c47f657e77062e7204ea4f8479a0b01afe`),
  whose listing holds `./openwin/bin/xdpyinfo`.
- [VFIO-USER] QEMU 11.1.2, `hw/vfio-user/` and its Kconfig (VFIO_USER
  depends on VFIO_PCI, which depends on LINUX and PCI).
- [VMEC1] VMEbus International Trade Association, *VMEbus Specification*,
  revision C.1, October 1985; §2.2.2 (Table 2-3, rule 2.3), §2.2.4.4,
  §2.3.3, chapter 4 (rules 4.4, 4.5). Read from
  <https://www.bndhep.net/Electronics/Data/VME32.pdf>.
- [VMEIG] Sun Microsystems, *SPARCsystem 600MP VMEbus Implementation
  Guide*, part 800-6738-11, rev. A, August 1992; pp. 4-5, 8, 13-15, 26,
  31-33, 46-48. Read from
  <https://archive.org/download/SPARCDocs/VME_800-6738-11-new.pdf>.
- "`vme-remote.rst`" is cm2-qemu's `docs/interop/vme-remote.rst`, the
  vme-remote protocol's specification, cited by section title (section
  5.2).
- Manual tags ARC61, ARC611, ARC612 and RN611 are defined in
  [cm2-manual.md](cm2-manual.md); "research survey §n" is
  [research-survey.md](research-survey.md), "research-methods §n" is
  [research-methods.md](research-methods.md), and "design §n" is
  [design.md](design.md).
